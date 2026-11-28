/*
 * Vst3ClientHost.cpp - the host side of out-of-process VST3 hosting (stage 1)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "Vst3ClientHost.h"

#include "Vst3ClientHostSegments.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <new>
#include <thread>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QThread>

#include "OutOfProcessHosting.h"
#include "SharedMemory.h"
#include "lmmsconfig.h"

namespace lmms::vst3
{

namespace
{

//! How long a client gets to load its plug-in and prepare before it is given up on.
constexpr int StartTimeoutMs = 15000;

//! The link's geometry is limited so a malformed project or a hostile module
//! cannot ask for an absurd segment. Both bounds are far past anything the
//! engine asks for (a period is at most a few thousand frames).
constexpr std::uint32_t MaxLinkChannels = 64;
constexpr std::uint32_t MaxLinkFrames = 32768;
constexpr std::uint32_t MaxLinkParameters = 4096;

//! Unique enough for one process and one start: the pid separates processes,
//! the counter separates instances within this one.
std::atomic<std::uint32_t> s_segmentCounter{0};

auto nextKey(const char* what) -> QString
{
	return QStringLiteral("zene-vst3-%1-%2-%3")
		.arg(QString::fromLatin1(what))
		.arg(QCoreApplication::applicationPid())
		.arg(++s_segmentCounter);
}

//! Clears every output plane a caller supplied. Audio thread: a loop, no allocation.
void clearOutputs(float* const* outputs, int outChannels, int frames)
{
	if (outputs == nullptr) { return; }
	for (int channel = 0; channel < outChannels; ++channel)
	{
		if (outputs[channel] != nullptr) { std::memset(outputs[channel], 0, sizeof(float) * frames); }
	}
}

} // namespace

ClientHost::ClientHost()
{
	// The process is a member: its signals reach this object through the two
	// connections below, which need no QObject base (the receiver is the
	// QProcess itself, and the connection dies with it).
	QObject::connect(&m_process, &QProcess::finished,
		[this](int exitCode, QProcess::ExitStatus exitStatus) { onFinished(exitCode, exitStatus); });
	QObject::connect(&m_process, &QProcess::errorOccurred,
		[this](QProcess::ProcessError error) { onError(error); });
}

ClientHost::~ClientHost()
{
	stop();
}

auto ClientHost::executablePath() -> QString
{
	QString name = QString::fromLatin1(ClientExecutableToken);
#ifdef LMMS_BUILD_WIN32
	name += QStringLiteral(".exe");
#endif

	// 1. An explicit path wins: tests and CI use it, and it is how an operator
	//    points a build at a client it installed somewhere else.
	const QByteArray overridePath = qgetenv("ZENE_VST3_CLIENT");
	if (!overridePath.isEmpty())
	{
		const QFileInfo info{QString::fromLocal8Bit(overridePath)};
		if (info.exists() && info.isFile()) { return info.absoluteFilePath(); }
	}

	// 2. Where the plug-in modules live - the client is installed beside them.
	const QFileInfo installed{QDir(QStringLiteral("plugins:")), name};
	if (installed.exists() && installed.isFile()) { return installed.absoluteFilePath(); }

	// 3. Beside the executable (a build tree, and the macOS bundle layout).
	const QFileInfo beside{QCoreApplication::applicationDirPath() + QLatin1Char('/') + name};
	if (beside.exists() && beside.isFile()) { return beside.absoluteFilePath(); }

	return {};
}

auto ClientHost::geometryProblem(int framesPerPeriod, int inChannels, int outChannels) -> QString
{
	if (framesPerPeriod <= 0 || framesPerPeriod > static_cast<int>(MaxLinkFrames))
	{
		return QStringLiteral("a block of %1 frames is outside the client link's bound of %2")
			.arg(framesPerPeriod).arg(MaxLinkFrames);
	}
	if (inChannels < 0 || inChannels > static_cast<int>(MaxLinkChannels)
		|| outChannels <= 0 || outChannels > static_cast<int>(MaxLinkChannels))
	{
		return QStringLiteral("channel counts %1 in / %2 out are outside the client link's bound of %3")
			.arg(inChannels).arg(outChannels).arg(MaxLinkChannels);
	}
	return {};
}

auto ClientHost::startProblem(const QString& modulePath, int framesPerPeriod, int inChannels,
	int outChannels, std::size_t parameterCount) -> QString
{
	if (modulePath.isEmpty()) { return QStringLiteral("the instance has no module path"); }
	if (const QString geometry = geometryProblem(framesPerPeriod, inChannels, outChannels);
		!geometry.isEmpty())
	{
		return geometry;
	}
	if (parameterCount > MaxLinkParameters)
	{
		return QStringLiteral("%1 parameters are outside the client link's bound of %2")
			.arg(parameterCount).arg(MaxLinkParameters);
	}
	return {};
}

auto ClientHost::openSegments(const link::Shared& geometry,
	const std::vector<std::uint32_t>& parameterIds, const QByteArray& componentState,
	const QByteArray& controllerState, QString* error) -> bool
{
	auto segments = std::make_unique<Segments>();
	segments->linkKey = nextKey("link");
	segments->initKey = nextKey("init");

	try
	{
		segments->link.create(segments->linkKey.toStdString(), link::blockBytes(geometry));
		segments->init.create(segments->initKey.toStdString(),
			link::initBytes(geometry.paramCount, static_cast<std::size_t>(componentState.size()),
				static_cast<std::size_t>(controllerState.size())));
	}
	catch (const std::exception& exception)
	{
		*error = QStringLiteral("the client link's shared memory could not be created: %1")
			.arg(QString::fromLocal8Bit(exception.what()));
		return false;
	}

	segments->base = segments->link.get();
	// A Shared cannot be copied (its counters are atomics), so it is
	// default-constructed in place and the geometry is written field by field.
	segments->shared = new (segments->base) link::Shared();
	segments->shared->sampleRate = geometry.sampleRate;
	segments->shared->framesPerPeriod = geometry.framesPerPeriod;
	segments->shared->inChannels = geometry.inChannels;
	segments->shared->outChannels = geometry.outChannels;
	segments->shared->paramCount = geometry.paramCount;

	unsigned char* const initBase = segments->init.get();
	auto* initHeader = new (initBase) link::InitHeader();
	initHeader->paramCount = geometry.paramCount;
	initHeader->componentStateBytes = static_cast<std::uint32_t>(componentState.size());
	initHeader->controllerStateBytes = static_cast<std::uint32_t>(controllerState.size());
	std::memcpy(link::initIds(initBase), parameterIds.data(),
		parameterIds.size() * sizeof(std::uint32_t));
	if (!componentState.isEmpty())
	{
		std::memcpy(link::initComponentState(initBase), componentState.constData(),
			static_cast<std::size_t>(componentState.size()));
	}
	if (!controllerState.isEmpty())
	{
		std::memcpy(link::initControllerState(initBase), controllerState.constData(),
			static_cast<std::size_t>(controllerState.size()));
	}

	m_segments = std::move(segments);
	return true;
}

auto ClientHost::clientArguments(const QString& modulePath, const QString& classId,
	std::uint32_t sampleRate, int framesPerPeriod, int inChannels, int outChannels,
	const QString& linkKey, const QString& initKey) -> QStringList
{
	return {
		QStringLiteral("--link=%1").arg(linkKey),
		QStringLiteral("--init=%1").arg(initKey),
		QStringLiteral("--module=%1").arg(modulePath),
		QStringLiteral("--class=%1").arg(classId),
		QStringLiteral("--rate=%1").arg(sampleRate),
		QStringLiteral("--block=%1").arg(framesPerPeriod),
		QStringLiteral("--in=%1").arg(inChannels),
		QStringLiteral("--out=%1").arg(outChannels),
	};
}

auto ClientHost::startFailureReason(Segments& segments) -> QString
{
	const QString reported = QString::fromLocal8Bit(segments.shared->error);
	if (!reported.isEmpty()) { return reported; }
	return m_process.state() == QProcess::NotRunning
		? QStringLiteral("the client exited before it could host the plug-in (exit code %1)")
			.arg(m_process.exitCode())
		: QStringLiteral("the client did not finish preparing the plug-in within %1 ms")
			.arg(StartTimeoutMs);
}

auto ClientHost::waitUntilRunning(Segments& segments, QString* why) -> bool
{
	QElapsedTimer elapsed;
	elapsed.start();
	while (elapsed.elapsed() < StartTimeoutMs)
	{
		const auto status = static_cast<link::Status>(
			segments.shared->status.load(std::memory_order_acquire));
		if (status == link::Status::Running) { return true; }
		if (status == link::Status::Failed) { break; }
		if (m_process.state() == QProcess::NotRunning) { break; }
		QThread::msleep(2);
	}

	// Not running: the caller gets the client's own reason when it wrote one, and
	// the process is put down before anything else is tried.
	*why = startFailureReason(segments);
	m_process.terminate();
	m_process.waitForFinished(1000);
	if (m_process.state() != QProcess::NotRunning) { m_process.kill(); }
	return false;
}

auto ClientHost::start(const QString& modulePath, const QString& classId, std::uint32_t sampleRate,
	int framesPerPeriod, int inChannels, int outChannels,
	const std::vector<std::uint32_t>& parameterIds,
	const QByteArray& componentState, const QByteArray& controllerState,
	const QString& instanceLabel, QString* error) -> bool
{
	auto fail = [this, error](const QString& why) {
		m_state = State::Failed;
		m_lastError = why;
		if (error != nullptr) { *error = why; }
		return false;
	};

	stop();
	m_lastError.clear();
	m_instanceLabel = instanceLabel;

	if (const QString problem = startProblem(modulePath, framesPerPeriod, inChannels, outChannels,
			parameterIds.size()); !problem.isEmpty())
	{
		return fail(problem);
	}

	const QString clientPath = executablePath();
	if (clientPath.isEmpty())
	{
		return fail(QStringLiteral("no `%1` executable was found (set ZENE_VST3_CLIENT to its path, or "
			"install it beside the plug-in modules)").arg(QString::fromLatin1(ClientExecutableToken)));
	}

	link::Shared geometry;
	geometry.sampleRate = sampleRate;
	geometry.framesPerPeriod = static_cast<std::uint32_t>(framesPerPeriod);
	geometry.inChannels = static_cast<std::uint32_t>(inChannels);
	geometry.outChannels = static_cast<std::uint32_t>(outChannels);
	geometry.paramCount = static_cast<std::uint32_t>(parameterIds.size());

	QString reported;
	if (!openSegments(geometry, parameterIds, componentState, controllerState, &reported))
	{
		return fail(reported);
	}

	m_stopRequested = false;
	m_process.setProgram(clientPath);
	m_process.setArguments(clientArguments(modulePath, classId, sampleRate, framesPerPeriod, inChannels,
		outChannels, m_segments->linkKey, m_segments->initKey));
	m_process.start();
	if (!m_process.waitForStarted(5000))
	{
		return fail(QStringLiteral("`%1` could not be started: %2")
			.arg(clientPath, m_process.errorString()));
	}

	QString why;
	if (!waitUntilRunning(*m_segments, &why)) { return fail(why); }

	m_published.store(0, std::memory_order_relaxed);
	m_delivered.store(0, std::memory_order_relaxed);
	m_outputEventsPending = false;
	m_overruns.store(0, std::memory_order_relaxed);
	m_segments->shared->outputEventsDropped.store(0, std::memory_order_relaxed);
	m_state = State::Running;
	// Publication for the audio thread: the segments, the geometry and the state
	// are all in place before this store, and the audio thread's acquire load of
	// the same flag is what makes them visible there.
	m_running.store(true, std::memory_order_release);

	oop::HostTracker::instance().noteStarted(clientToken(), m_process.processId(), m_instanceLabel);
	// An export waits for this client between periods instead of rendering the
	// silence of a period it has not answered yet (waitUntilCaughtUp()).
	if (!m_inRenderBarrier)
	{
		offlinerender::add(this);
		m_inRenderBarrier = true;
	}
	return true;
}

void ClientHost::stop()
{
	// Out of the export barrier first: it waits for an exporter that is waiting
	// on this object right now.
	if (m_inRenderBarrier)
	{
		offlinerender::remove(this);
		m_inRenderBarrier = false;
	}
	// Withdraw the audio thread's right to read the segments first, then wait.
	m_running.store(false, std::memory_order_release);
	const bool wasRunning = m_process.state() != QProcess::NotRunning;
	if (wasRunning)
	{
		if (m_segments != nullptr && m_segments->shared != nullptr)
		{
			m_segments->shared->quit.store(1, std::memory_order_release);
		}
		m_stopRequested = true;
		m_process.waitForFinished(1000);
		if (m_process.state() != QProcess::NotRunning)
		{
			m_process.terminate();
			m_process.waitForFinished(1000);
		}
		if (m_process.state() != QProcess::NotRunning)
		{
			m_process.kill();
			m_process.waitForFinished(1000);
		}
		if (wasRunning && m_state == State::Running)
		{
			oop::HostTracker::instance().noteShutdown(clientToken(), m_process.exitCode());
		}
	}
	releaseSegments();
	if (m_state == State::Running) { m_state = State::Stopped; }
}

void ClientHost::releaseSegments()
{
	m_segments.reset();
}

auto ClientHost::processId() const -> qint64
{
	return m_state == State::Running ? m_process.processId() : 0;
}

/*! The slot request `published + 1` is published into is the one the client
 *  finished two publications ago, so it is free once the client has finished
 *  `published - 1` (or nothing has been published yet). While it is not free
 *  this call publishes NOTHING and does not advance the sequence: that is what
 *  lets a client that fell behind catch up instead of staying behind forever. */
auto ClientHost::slotFree(std::uint32_t published, std::uint32_t ready) -> bool
{
	return published == 0 || ready + 1 >= published;
}

auto ClientHost::undeliveredPeriod(std::uint32_t delivered, std::uint32_t ready) -> bool
{
	return ready != 0 && ready != delivered;
}

void ClientHost::noteOverrun()
{
	const auto overruns = m_overruns.fetch_add(1, std::memory_order_relaxed) + 1;
	m_segments->shared->overruns.store(overruns, std::memory_order_relaxed);
}

auto ClientHost::deliverNewest(std::uint32_t ready, float* const* outputs, int outChannels, int frames) -> bool
{
	const std::uint32_t delivered = m_delivered.load(std::memory_order_relaxed);
	if (!undeliveredPeriod(delivered, ready)) { return false; }
	link::Shared& shared = *m_segments->shared;
	copyOutputs(outputs, outChannels, frames, link::slotFloatsAt(m_segments->base, shared, ready % 2),
		shared, static_cast<int>(shared.framesPerPeriod));
	m_delivered.store(ready, std::memory_order_relaxed);
	m_outputEventsPending = true;
	return true;
}

auto ClientHost::publishNext(std::uint32_t ready, const float* const* inputs, int inChannels,
	int outChannels, int frames, const float* parameters, int parameterCount,
	const link::MidiEvent* events, int eventCount, double tempo, bool playing) -> bool
{
	const std::uint32_t published = m_published.load(std::memory_order_relaxed);
	if (!slotFree(published, ready)) { noteOverrun(); return false; }
	link::Shared& shared = *m_segments->shared;
	const std::uint32_t next = published + 1;
	const std::uint32_t index = next % 2;
	publishInputs(link::slotAt(m_segments->base, index), link::slotFloatsAt(m_segments->base, shared, index),
		shared, inputs, inChannels, outChannels, frames, parameters, parameterCount, events, eventCount,
		tempo, playing);
	shared.request.store(next, std::memory_order_release);
	m_published.store(next, std::memory_order_relaxed);
	return true;
}

auto ClientHost::takeOutputEvents(link::MidiEvent* out, int capacity) -> int
{
	if (!m_outputEventsPending || out == nullptr || capacity <= 0) { return 0; }
	m_outputEventsPending = false;
	if (!m_running.load(std::memory_order_acquire) || m_segments == nullptr) { return 0; }
	const link::Slot* const slot = link::slotAt(m_segments->base,
		m_delivered.load(std::memory_order_relaxed) % 2);
	const int count = std::min(capacity, static_cast<int>(slot->outputEventCount));
	for (int i = 0; i < count; ++i) { out[i] = slot->outputEvents[i]; }
	return count;
}

/*! One input plane: the caller's frames, then silence up to the prepared length.
 *  Audio thread: two memcpy/memset calls, nothing else. */
void copyInputPlane(float* plane, const float* source, int liveFrames, int preparedFrames)
{
	if (source != nullptr) { std::memcpy(plane, source, sizeof(float) * liveFrames); }
	else { std::memset(plane, 0, sizeof(float) * liveFrames); }
	std::memset(plane + liveFrames, 0, sizeof(float) * (preparedFrames - liveFrames));
}

void ClientHost::publishInputs(link::Slot* slot, float* floats, const link::Shared& shared,
	const float* const* inputs, int inChannels, int outChannels, int frames, const float* parameters,
	int parameterCount, const link::MidiEvent* events, int eventCount, double tempo, bool playing)
{
	// The client is prepared for a fixed geometry (the engine's period) and a
	// caller may hand the effect a SHORTER block - an offline render, or a host
	// that renders less than a period. The block the client processes is always
	// the prepared length: the caller's frames go first, the rest is silence,
	// and only the caller's frames are copied back out. A LONGER block cannot be
	// served by this client (its plug-in was set up for the prepared length), so
	// it is refused by process() and the caller re-starts the client at the new
	// size.
	const auto preparedFrames = static_cast<int>(shared.framesPerPeriod);
	const auto liveFrames = std::min(frames, preparedFrames);

	slot->frames = static_cast<std::uint32_t>(preparedFrames);
	slot->inChannels = static_cast<std::uint32_t>(inChannels);
	slot->outChannels = static_cast<std::uint32_t>(outChannels);
	slot->playing = playing ? 1u : 0u;
	slot->tempo = tempo;

	for (int channel = 0; channel < inChannels; ++channel)
	{
		const float* const source = inputs != nullptr ? inputs[channel] : nullptr;
		copyInputPlane(link::inputPlane(floats, shared, static_cast<std::uint32_t>(channel)),
			source, liveFrames, preparedFrames);
	}

	const int params = std::min(parameterCount, static_cast<int>(shared.paramCount));
	slot->paramCount = static_cast<std::uint32_t>(params);
	if (params > 0 && parameters != nullptr)
	{
		std::memcpy(link::parametersOf(floats, shared), parameters, sizeof(float) * params);
	}

	const int midiCount = std::min(eventCount, static_cast<int>(link::kMaxMidiEventsPerSlot));
	slot->eventCount = static_cast<std::uint32_t>(midiCount);
	for (int i = 0; i < midiCount; ++i) { slot->events[i] = events[i]; }
}

void ClientHost::copyOutputs(float* const* outputs, int outChannels, int frames, float* floats,
	const link::Shared& shared, int preparedFrames)
{
	const int liveFrames = std::min(frames, preparedFrames);
	for (int channel = 0; channel < outChannels; ++channel)
	{
		if (outputs == nullptr || outputs[channel] == nullptr) { continue; }
		std::memcpy(outputs[channel], link::outputPlane(floats, shared,
			static_cast<std::uint32_t>(channel)), sizeof(float) * liveFrames);
	}
}

auto ClientHost::process(const float* const* inputs, float* const* outputs, int inChannels, int outChannels,
	int frames, const float* parameters, int parameterCount, const link::MidiEvent* events,
	int eventCount, double tempo, bool playing) -> bool
{
	// The acquire load publishes everything start() wrote before its release store.
	if (!m_running.load(std::memory_order_acquire) || m_segments == nullptr)
	{
		clearOutputs(outputs, outChannels, frames);
		return false;
	}

	link::Shared& shared = *m_segments->shared;
	if (geometryMismatch(inChannels, outChannels, frames))
	{
		// A buffer-size or channel-count change: this period cannot be handed to a
		// client that was prepared for the old geometry. Silence, not stale audio;
		// the GUI thread re-starts the client (geometryMismatch()).
		clearOutputs(outputs, outChannels, frames);
		return false;
	}

	// One acquire load of `ready` decides this call: which finished period is
	// delivered, and whether the slot the next request needs is free. Delivering
	// first is what makes publishing safe - the slot the next request is written
	// into is the one this delivery has just emptied. A period that cannot be
	// published is not counted anywhere (see Vst3ClientLink.h), so a client that
	// missed a deadline finds the same request waiting and catches up by itself.
	const std::uint32_t ready = shared.ready.load(std::memory_order_acquire);
	m_outputEventsPending = false;
	const bool delivered = deliverNewest(ready, outputs, outChannels, frames);
	publishNext(ready, inputs, inChannels, outChannels, frames, parameters, parameterCount, events,
		eventCount, tempo, playing);

	// The first period has nothing behind it, and a late client has not finished
	// one: the pipeline's warm-up and its holes are silence.
	if (!delivered) { clearOutputs(outputs, outChannels, frames); }
	return delivered;
}


auto ClientHost::latencyFrames() const -> int
{
	if (!m_running.load(std::memory_order_acquire) || m_segments == nullptr) { return 0; }
	const auto& shared = *m_segments->shared;
	return static_cast<int>(shared.latency.load(std::memory_order_relaxed))
		+ static_cast<int>(shared.framesPerPeriod);
}

auto ClientHost::geometryMismatch(int inChannels, int outChannels, int frames) const -> bool
{
	if (!m_running.load(std::memory_order_acquire) || m_segments == nullptr) { return false; }
	const auto& shared = *m_segments->shared;
	return shared.inChannels != static_cast<std::uint32_t>(inChannels)
		|| shared.outChannels != static_cast<std::uint32_t>(outChannels)
		|| shared.framesPerPeriod < static_cast<std::uint32_t>(frames);
}

auto ClientHost::overruns() const -> std::uint32_t
{
	return m_overruns.load(std::memory_order_relaxed);
}

auto ClientHost::clientParameters(std::vector<float>* values) const -> bool
{
	if (values == nullptr) { return false; }
	values->clear();
	if (!m_running.load(std::memory_order_acquire) || m_segments == nullptr) { return false; }
	const auto& shared = *m_segments->shared;
	if (shared.paramsKnown.load(std::memory_order_acquire) == 0) { return false; }
	// Period 0 is the values the client published right after it applied the
	// state, before it processed anything: what a restart restored is readable
	// without rendering a block first.
	const std::uint32_t done = shared.ready.load(std::memory_order_acquire);
	const float* parameters = link::parametersOf(
		link::slotFloatsAt(m_segments->base, shared, done % 2), shared);
	values->resize(shared.paramCount);
	std::memcpy(values->data(), parameters, sizeof(float) * shared.paramCount);
	return true;
}

void ClientHost::onFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
	const bool deliberate = m_stopRequested;
	m_stopRequested = false;
	// The client is gone: the audio thread must stop reading its slots, whether
	// the exit was asked for or not.
	m_running.store(false, std::memory_order_release);
	if (deliberate)
	{
		m_state = State::Stopped;
		return;
	}

	m_state = State::Exited;
	oop::HostTracker::instance().noteExited(clientToken(), exitCode,
		exitStatus == QProcess::CrashExit, m_instanceLabel);
	if (m_lastError.isEmpty())
	{
		m_lastError = exitStatus == QProcess::CrashExit
			? QStringLiteral("the client process crashed")
			: QStringLiteral("the client process exited with code %1").arg(exitCode);
	}
}

void ClientHost::onError(QProcess::ProcessError error)
{
	if (error == QProcess::FailedToStart)
	{
		m_state = State::Failed;
		m_lastError = m_process.errorString();
	}
}

} // namespace lmms::vst3
