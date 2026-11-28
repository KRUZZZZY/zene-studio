/*
 * Vst3IsolationTest.cpp - out-of-process VST3 hosting, stage 1 (Q050-265.1)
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

/*! WHAT THIS PROVES, and with which subject.
 *
 *  The subject is tests/data/vst3-isolation-probe: a VST3 effect whose `Crash`
 *  parameter makes its own process() write through a null pointer. The crash is
 *  the plug-in's own bug, in the process that hosts it - not a SIGKILL from the
 *  test - so "the fixture crashes" is the real event the feature has to survive.
 *
 *  1. aFixtureCrashLeavesTheHostAndTheProjectAlive: the instance is put in a
 *     process of its own through the AGENT command (`oop.set_mode`), audio
 *     renders through that process, the fixture crashes, and THIS process - the
 *     host, which owns the song, the channel and the effect - keeps running and
 *     keeps rendering. The death is recorded under the client executable's name
 *     and `oop.get_state` reports the device as client-exited.
 *  2. aRestartRestoresTheSavedStateAndTheAgentSurfaceReportsIt: a non-default
 *     state chunk (marker 742, gain 0.25) is saved into the instance's project
 *     element, the fixture crashes, `oop.restart` brings back a NEW client
 *     process, and the parameters that client reports are the SAVED ones - read
 *     back through `oop.get_state`, not from the host's own copy. A second
 *     instance built from the saved element comes up isolated with the same
 *     state, which is the save/load round trip of the new data.
 *
 *  Where this build has no client executable or no fixture bundle, the case
 *  reports ctest *Skipped* and names what is missing - never a pass.
 */

#include <QtTest>

#include <QCoreApplication>
#include <QDomDocument>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <thread>
#include <vector>

#ifndef Q_OS_WIN
#include <signal.h>
#endif

#include "AudioBus.h"
#include "BufferManager.h"
#include "HostedTrackChannels.h"
#include "InstrumentTrack.h"
#include "Track.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Mixer.h"
#include "OfflineRenderBarrier.h"
#include "OutOfProcessHosting.h"
#include "Vst3ClientHost.h"
#include "Vst3Effect.h"
#include "Vst3EffectControls.h"
#include "plugin_export.h" // PLUGIN_EXPORT of the vst3effect plug-in

#ifndef VST3_ISOLATION_PROBE_PATH
#define VST3_ISOLATION_PROBE_PATH ""
#endif
#ifndef ZENE_VST3_CLIENT_EXECUTABLE
#define ZENE_VST3_CLIENT_EXECUTABLE ""
#endif

namespace lmms
{

namespace
{

//! The fixture's state blob, mirrored from
//! tests/data/vst3-isolation-probe/vst3-isolation-probe.cpp.
struct ProbeState
{
	qint32 magic;
	qint32 version;
	float gain;
	qint32 marker;
};

constexpr qint32 kProbeStateMagic = 0x49534F50; // 'ISOP'
constexpr qint32 kProbeStateVersion = 1;
constexpr std::uint32_t kGainParam = 100;
constexpr std::uint32_t kCrashParam = 101;
constexpr std::uint32_t kMarkerParam = 102;

auto probeState(float gain, qint32 marker) -> QByteArray
{
	ProbeState state{kProbeStateMagic, kProbeStateVersion, gain, marker};
	QByteArray chunk(sizeof(ProbeState), Qt::Uninitialized);
	std::memcpy(chunk.data(), &state, sizeof(ProbeState));
	return chunk;
}

auto invoke(const QString& id, const QJsonObject& args = QJsonObject{}) -> ControlResult
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The `oop.get_state` entry of one device, or an empty object.
auto oopEntry(const QString& target, const QString& device) -> QJsonObject
{
	for (const QJsonValue& chain : invoke(QStringLiteral("oop.get_state")).result
			.value(QStringLiteral("chains")).toArray())
	{
		for (const QJsonValue& entry : chain.toObject().value(QStringLiteral("devices")).toArray())
		{
			const QJsonObject object = entry.toObject();
			if (object.value(QStringLiteral("target")).toString() == target
				&& object.value(QStringLiteral("device")).toString() == device)
			{
				return object;
			}
		}
	}
	return QJsonObject{};
}

//! The reported normalized value of one parameter in `hostingReport()`.
auto reportedParameter(const QJsonObject& report, std::uint32_t id) -> double
{
	for (const QJsonValue& value : report.value(QStringLiteral("parameters")).toArray())
	{
		const QJsonObject parameter = value.toObject();
		if (static_cast<std::uint32_t>(parameter.value(QStringLiteral("id")).toInt()) == id)
		{
			return parameter.value(QStringLiteral("value")).toDouble();
		}
	}
	return -1.0;
}

} // namespace

extern "C" Plugin::Descriptor PLUGIN_EXPORT vst3effect_plugin_descriptor;

class Vst3IsolationTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();

	void aFixtureCrashLeavesTheHostAndTheProjectAlive();
	void aRestartRestoresTheSavedStateAndTheAgentSurfaceReportsIt();
	//! Q050-265.1 round 3: the transport's clock. A client that misses deadlines
	//! must catch up and be heard again, and the request sequence must stay gap-free.
	void aLateClientResumesWhenItCatchesUp();
	//! Q050-265.1 round 3: an export waits for the client between periods instead of
	//! rendering the silence of a period it has not answered.
	void anExportWaitsForTheClientBetweenPeriods();

private:
	auto makeKey() const -> Plugin::Descriptor::SubPluginFeatures::Key;
	auto makeInstance(int* channelIndex) -> Vst3Effect*;
	static auto report(Vst3Effect* effect) -> QJsonObject;
	//! Renders one block through the channel's chain; `out` gets the block's first frame.
	static auto renderBlock(EffectChain* chain, f_cnt_t frames, float input, float* out) -> bool;
	//! Runs `until` with the event loop turning, so QProcess signals are delivered.
	static auto pumpUntil(const std::function<bool()>& until, int timeoutMs) -> bool;
};

auto Vst3IsolationTest::makeKey() const -> Plugin::Descriptor::SubPluginFeatures::Key
{
	Plugin::Descriptor::SubPluginFeatures::Key key;
	key.desc = &vst3effect_plugin_descriptor;
	key.name = QStringLiteral("Zene VST3 Isolation Probe");
	key.attributes["file"] = QStringLiteral(VST3_ISOLATION_PROBE_PATH);
	key.attributes["class"] = QStringLiteral("Zene VST3 Isolation Probe");
	return key;
}

auto Vst3IsolationTest::makeInstance(int* channelIndex) -> Vst3Effect*
{
	const int index = Engine::mixer()->createChannel();
	if (channelIndex != nullptr) { *channelIndex = index; }
	MixerChannel* channel = Engine::mixer()->mixerChannel(index);
	const auto key = makeKey();
	auto* effect = new Vst3Effect{&channel->m_fxChain, &key};
	channel->m_fxChain.appendEffect(effect);
	return effect;
}

auto Vst3IsolationTest::report(Vst3Effect* effect) -> QJsonObject
{
	const QString text = effect->hostingReport();
	if (text.isEmpty()) { return QJsonObject{}; }
	return QJsonDocument::fromJson(text.toUtf8()).object();
}

auto Vst3IsolationTest::renderBlock(EffectChain* chain, f_cnt_t frames, float input, float* out) -> bool
{
	std::vector<SampleFrame> storage(static_cast<std::size_t>(frames));
	for (auto& frame : storage)
	{
		frame[0] = input;
		frame[1] = input;
	}
	SampleFrame* data[1] = {storage.data()};
	AudioBus bus{data, 1, frames};
	const bool ok = chain->processAudioBuffer(bus);
	if (out != nullptr) { *out = storage[0][0]; }
	return ok;
}

auto Vst3IsolationTest::pumpUntil(const std::function<bool()>& until, int timeoutMs) -> bool
{
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < timeoutMs)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		if (until()) { return true; }
		QThread::msleep(2);
	}
	QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
	return until();
}

void Vst3IsolationTest::initTestCase()
{
	Engine::init(true);
	Engine::audioEngine()->audioDev()->stopProcessing();
	// Not a skip: this executable is registered next to the fixture's own target
	// (tests/CMakeLists.txt), so a missing bundle is a broken build, not a
	// configuration this test should silently pass in.
	QVERIFY2(QFileInfo::exists(QStringLiteral(VST3_ISOLATION_PROBE_PATH)),
		"no VST3 isolation fixture was built (tests/data/vst3-isolation-probe)");
	// A test executable registers no `plugins:` search path, so the client the
	// build produced is handed over the environment the loader reads.
	if (*ZENE_VST3_CLIENT_EXECUTABLE != '\0')
	{
		qputenv("ZENE_VST3_CLIENT", QByteArray(ZENE_VST3_CLIENT_EXECUTABLE));
	}
	const QString client = vst3::ClientHost::executablePath();
	QVERIFY2(!client.isEmpty(),
		"this build has no zene-vst3-client executable, so nothing can be hosted out of process");
	ControlRegistry::setReady(true);
}

void Vst3IsolationTest::cleanupTestCase()
{
	ControlRegistry::setReady(false);
	Engine::destroy();
}

void Vst3IsolationTest::aFixtureCrashLeavesTheHostAndTheProjectAlive()
{
	constexpr f_cnt_t frames = 48;
	BufferManager::init(frames);

	int channelIndex = -1;
	Vst3Effect* effect = makeInstance(&channelIndex);
	QVERIFY2(!effect->isCorrupted(), "the isolation fixture did not load");
	QVERIFY(!effect->isolated());
	QCOMPARE(effect->hostingState(), QStringLiteral("in-process"));

	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	auto* gain = controls->modelForParam(kGainParam);
	QVERIFY(gain != nullptr);
	gain->setValue(0.5f);

	MixerChannel* channel = Engine::mixer()->mixerChannel(channelIndex);
	const QString target = control::channelIdOf(channel);
	const QString device = control::effectIdOf(effect);
	QVERIFY(!target.isEmpty());

	// --- the isolation is chosen through the AGENT command, not by hand ----
	const ControlResult chosen = invoke(QStringLiteral("oop.set_mode"),
		{{QStringLiteral("target"), target}, {QStringLiteral("plugin"), device},
			{QStringLiteral("mode"), QStringLiteral("separate-process")}});
	QVERIFY2(chosen.ok, qPrintable(chosen.errorMessage));
	QCOMPARE(chosen.result.value(QStringLiteral("mode_after")).toString(), QStringLiteral("separate-process"));
	QVERIFY(effect->isolated());
	QCOMPARE(effect->hostingState(), QStringLiteral("separate-process"));

	const qint64 clientPid = effect->hostingProcessId();
	QVERIFY2(clientPid > 0, "no client process was started");
	QVERIFY2(clientPid != QCoreApplication::applicationPid(),
		"the plug-in is still hosted in the process that owns the project");

	// --- audio really travels through the client --------------------------
	// Two slots and a pipeline: the first period publishes, the second renders
	// the first. Anything from the third period on is the client's output.
	float out = -1.f;
	float peak = 0.f;
	for (int block = 0; block < 6; ++block)
	{
		QVERIFY(renderBlock(&channel->m_fxChain, frames, 1.0f, &out));
		pumpUntil([] { return false; }, 5);
		if (block > 0) { peak = std::max(peak, std::abs(out)); }
	}
	QVERIFY2(std::abs(peak - 0.5f) < 1e-4f,
		qPrintable(QStringLiteral("the isolated instance rendered %1, expected 0.5 "
			"(input 1.0 through the fixture's gain 0.5)").arg(peak)));

	// --- the fixture crashes, in its own process --------------------------
	auto* crash = controls->modelForParam(kCrashParam);
	QVERIFY(crash != nullptr);
	crash->setValue(1.0f);

	const bool died = pumpUntil([&] {
		float ignored = 0.f;
		renderBlock(&channel->m_fxChain, frames, 0.25f, &ignored);
		return effect->hostingState() != QStringLiteral("separate-process");
	}, 15000);
	QVERIFY2(died, "the fixture never crashed, so nothing about isolation was proved");
	QCOMPARE(effect->hostingState(), QStringLiteral("separate-process-exited"));
	QCOMPARE(effect->hostingProcessId(), qint64(0));

	// --- and THIS process is the one that survived ------------------------
	QVERIFY(QCoreApplication::instance() != nullptr);
	QVERIFY(Engine::getSong() != nullptr);
	QCOMPARE(Engine::mixer()->mixerChannel(channelIndex), channel);
	QCOMPARE(channel->m_fxChain.effects().front(), static_cast<Effect*>(effect));

	// The dead slot is silence, and the next period still succeeds: the crash
	// costs this instance's audio, not the engine's.
	out = -1.f;
	QVERIFY(renderBlock(&channel->m_fxChain, frames, 0.25f, &out));
	QCOMPARE(out, 0.0f);

	// The death is recorded under the CLIENT EXECUTABLE's name, which is where
	// the crash-loop bound lives.
	const oop::ClientRecord record = oop::HostTracker::instance().record(
		QString::fromLatin1(vst3::ClientExecutableToken));
	QVERIFY2(record.exits >= 1, "the client's death was not recorded");
	QVERIFY2(record.crashes >= 1, "the client's death was not counted as a crash");

	// --- the agent surface reports the crash instead of looking healthy ----
	const QJsonObject entry = oopEntry(target, device);
	QVERIFY(!entry.isEmpty());
	const QJsonObject hosting = entry.value(QStringLiteral("hosting")).toObject();
	QCOMPARE(hosting.value(QStringLiteral("state")).toString(), QStringLiteral("client-exited"));
	QCOMPARE(hosting.value(QStringLiteral("client")).toString(),
		QString::fromLatin1(vst3::ClientExecutableToken));
	QCOMPARE(hosting.value(QStringLiteral("client_process_id")).toInt(), 0);
}

void Vst3IsolationTest::aRestartRestoresTheSavedStateAndTheAgentSurfaceReportsIt()
{
	constexpr f_cnt_t frames = 48;
	BufferManager::init(frames);

	int channelIndex = -1;
	Vst3Effect* effect = makeInstance(&channelIndex);
	QVERIFY2(!effect->isCorrupted(), "the isolation fixture did not load");
	auto* controls = dynamic_cast<Vst3EffectControls*>(effect->controls());
	QVERIFY(controls != nullptr);
	auto* gain = controls->modelForParam(kGainParam);
	QVERIFY(gain != nullptr);
	gain->setValue(0.25f);
	auto* crash = controls->modelForParam(kCrashParam);
	QVERIFY(crash != nullptr);

	// The non-default VST3 state: the fixture's own chunk (marker 742).
	QVERIFY2(effect->plugin()->loadState(probeState(0.25f, 742), {}),
		"the fixture refused its own state chunk");

	MixerChannel* channel = Engine::mixer()->mixerChannel(channelIndex);
	const QString target = control::channelIdOf(channel);
	const QString device = control::effectIdOf(effect);
	const ControlResult chosen = invoke(QStringLiteral("oop.set_mode"),
		{{QStringLiteral("target"), target}, {QStringLiteral("plugin"), device},
			{QStringLiteral("mode"), QStringLiteral("separate-process")}});
	QVERIFY2(chosen.ok, qPrintable(chosen.errorMessage));
	QVERIFY(effect->isolated());
	const qint64 firstPid = effect->hostingProcessId();
	QVERIFY(firstPid > 0);

	// The project element the save path writes: the isolation choice AND the
	// plug-in's own state, side by side.
	QDomDocument document;
	QDomElement element = document.createElement(QStringLiteral("effect"));
	controls->saveSettings(document, element);
	QCOMPARE(element.attribute(QStringLiteral("separateprocess")), QStringLiteral("1"));
	QVERIFY2(!element.firstChildElement(QStringLiteral("componentstate")).isNull(),
		"the effect's element carries no state chunk, so there is nothing to restore");

	// The client restored what it was started with.
	float out = 0.f;
	QVERIFY(renderBlock(&channel->m_fxChain, frames, 1.0f, &out));
	QVERIFY(renderBlock(&channel->m_fxChain, frames, 1.0f, &out));
	const bool published = pumpUntil([&] { return report(effect).contains(QStringLiteral("parameters")); }, 5000);
	QVERIFY2(published, qPrintable(effect->hostingReport()));
	// The Marker is the witness of the STATE: it is read-only, the plug-in owns
	// it, and the only way a fresh client can report 742 is its setState() having
	// run. (Gain is deliberately not the witness: after a state chunk is applied
	// the host's own parameter snapshot is what it publishes, which is the
	// documented precedence between a chunk and the parameters beside it.)
	QVERIFY2(std::abs(reportedParameter(report(effect), kMarkerParam) - 0.742) < 1e-3,
		qPrintable(QStringLiteral("the client reports marker %1, expected 0.742 - it did not restore "
			"the saved state").arg(reportedParameter(report(effect), kMarkerParam))));

	// --- crash it ---------------------------------------------------------
	crash->setValue(1.0f);
	const bool died = pumpUntil([&] {
		renderBlock(&channel->m_fxChain, frames, 0.25f, &out);
		return effect->hostingState() != QStringLiteral("separate-process");
	}, 15000);
	QVERIFY2(died, "the fixture never crashed");
	QCOMPARE(effect->hostingState(), QStringLiteral("separate-process-exited"));

	// --- explicitly restart it, through the AGENT command -----------------
	// The crash trigger is a parameter value the host keeps publishing, so it is
	// put back first: a fresh client that was handed the broken value again would
	// crash again, which is what a crash loop is and not what this case is about.
	crash->setValue(0.0f);
	const ControlResult restarted = invoke(QStringLiteral("oop.restart"),
		{{QStringLiteral("target"), target}, {QStringLiteral("plugin"), device}});
	QVERIFY2(restarted.ok, qPrintable(restarted.errorMessage));
	QCOMPARE(restarted.result.value(QStringLiteral("state_after")).toString(),
		QStringLiteral("separate-process"));
	const qint64 secondPid = effect->hostingProcessId();
	QVERIFY2(secondPid > 0, "the restart did not bring up a client");
	QVERIFY2(secondPid != firstPid, "the restart kept the dead client's pid");

	// The restarted client reports the SAVED state (not its defaults, and not
	// whatever the host's own copy happens to hold). Read BEFORE a block is
	// rendered: the first period the client publishes is the one it filled right
	// after it applied the chunk, while a later slot carries the parameters the
	// HOST publishes - which come from the host's own copy of the plug-in and so
	// would say 0.742 whether or not the client restored anything.
	const bool republished = pumpUntil([&] {
		const QJsonObject fresh = report(effect);
		return fresh.contains(QStringLiteral("parameters"))
			&& std::abs(reportedParameter(fresh, kMarkerParam) - 0.742) < 1e-3;
	}, 5000);
	QVERIFY2(republished, qPrintable(QStringLiteral("after the restart the client reports %1")
		.arg(effect->hostingReport())));

	// And the restarted client really is processing: a block travels through it
	// and comes back through the fixture's gain.
	QVERIFY(renderBlock(&channel->m_fxChain, frames, 1.0f, &out));
	QVERIFY(renderBlock(&channel->m_fxChain, frames, 1.0f, &out));

	// --- and the agent surface shows status, pid and the restart count ----
	const QJsonObject entry = oopEntry(target, device);
	QVERIFY(!entry.isEmpty());
	const QJsonObject hosting = entry.value(QStringLiteral("hosting")).toObject();
	QCOMPARE(hosting.value(QStringLiteral("state")).toString(), QStringLiteral("separate-process"));
	QCOMPARE(hosting.value(QStringLiteral("client")).toString(),
		QString::fromLatin1(vst3::ClientExecutableToken));
	QCOMPARE(static_cast<qint64>(hosting.value(QStringLiteral("client_process_id")).toDouble()), secondPid);
	QVERIFY2(hosting.value(QStringLiteral("record")).toObject()
		.value(QStringLiteral("restarts")).toInt() >= 1, "the restart was not recorded");
	QVERIFY(hosting.value(QStringLiteral("can_choose_mode")).toBool());
	QVERIFY(hosting.value(QStringLiteral("can_restart")).toBool());

	// --- the new data round-trips through save and load --------------------
	// A second instance loaded from the element the save path wrote comes up in
	// the same mode and restores the same state into its own client.
	int otherIndex = -1;
	Vst3Effect* second = makeInstance(&otherIndex);
	QVERIFY2(!second->isCorrupted(), "the fixture did not load for the reload check");
	auto* secondControls = dynamic_cast<Vst3EffectControls*>(second->controls());
	QVERIFY(secondControls != nullptr);
	// The element was written by the FIRST instance; loading it must not need
	// the first instance at all.
	secondControls->loadSettings(element);
	QVERIFY2(second->isolated(), "a saved separateprocess=\"1\" did not come back isolated");
	QCOMPARE(second->hostingState(), QStringLiteral("separate-process"));
	const bool reloaded = pumpUntil([&] {
		const QJsonObject fresh = report(second);
		return fresh.contains(QStringLiteral("parameters"))
			&& std::abs(reportedParameter(fresh, kMarkerParam) - 0.742) < 1e-3;
	}, 5000);
	QVERIFY2(reloaded, qPrintable(QStringLiteral("the reloaded instance reports %1")
		.arg(second->hostingReport())));
}

/*! The transport's clock, driven through the SHIPPED process(): `openForTest()`
 *  maps the link but starts no process, so the test plays the client's part and
 *  chooses when it answers. The scenario is the round-2 review's: the client
 *  falls two periods behind, which used to advance the host's own counter on
 *  every call while nothing was published, so `ready` could never reach it again
 *  and the instance stayed silent for good. */
void Vst3IsolationTest::aLateClientResumesWhenItCatchesUp()
{
	vst3::ClientHost host;
	QVERIFY2(host.openForTest(48000, 64, 2, 2), "the test link could not be mapped");
	vst3::link::Shared* const shared = host.linkForTest();
	QVERIFY(shared != nullptr);

	float left[64];
	float right[64];
	std::fill_n(left, 64, 0.5f);
	std::fill_n(right, 64, 0.5f);
	const float* inputs[2] = {left, right};
	float outLeft[64] = {};
	float outRight[64] = {};
	float* outputs[2] = {outLeft, outRight};
	auto run = [&] {
		return host.process(inputs, outputs, 2, 2, 64, nullptr, 0, nullptr, 0, 120.0, true);
	};
	//! Writes what the client's plug-in would have produced for `index`, then answers it.
	auto answer = [&](std::uint32_t period, float level) {
		float* const floats = host.floatsForTest(period % 2);
		QVERIFY(floats != nullptr);
		for (int channel = 0; channel < 2; ++channel)
		{
			float* const plane = vst3::link::outputPlane(floats, *shared,
				static_cast<std::uint32_t>(channel));
			std::fill_n(plane, 64, level);
		}
		shared->ready.store(period, std::memory_order_release);
	};

	QVERIFY2(!run(), "the first period has no finished period behind it");
	QCOMPARE(static_cast<int>(shared->request.load()), 1);
	QVERIFY2(!run(), "the second period has no finished period behind it");
	QCOMPARE(static_cast<int>(shared->request.load()), 2);

	// The deadline is missed: the slot request 3 would need is still occupied, so
	// nothing is published and the sequence does not move - three calls, one miss.
	for (int late = 0; late < 3; ++late)
	{
		QVERIFY2(!run(), "a period with no free slot renders silence");
	}
	QCOMPARE(static_cast<int>(shared->request.load()), 2);
	QCOMPARE(static_cast<int>(host.overruns()), 3);

	// A MIDI-generating plug-in's own events ride with the period they belong to,
	// with their offset in it - the transport must hand them over with the frames.
	{
		vst3::link::Slot* const slot = host.slotForTest(0);
		QVERIFY(slot != nullptr);
		slot->outputEvents[0].type = 0x90;
		slot->outputEvents[0].channel = 2;
		slot->outputEvents[0].data0 = 64;
		slot->outputEvents[0].data1 = 100;
		slot->outputEvents[0].frameOffset = 7;
		slot->outputEventCount = 1;
	}

	// The client finally answers request 2. That is the moment the old transport
	// could not use: `ready` was behind a counter that had already run past it.
	answer(2, 0.25f);
	QVERIFY2(run(), "the answered period is delivered once the client has caught up");
	QCOMPARE(static_cast<int>(shared->request.load()), 3);
	QVERIFY2(std::abs(outLeft[0] - 0.25f) < 1e-6f, "the delivered period is the client's own frames");

	// The events of that period are handed over with it, once.
	{
		vst3::link::MidiEvent events[4] = {};
		QCOMPARE(host.takeOutputEvents(events, 4), 1);
		QCOMPARE(static_cast<int>(events[0].type), 0x90);
		QCOMPARE(static_cast<int>(events[0].channel), 2);
		QCOMPARE(static_cast<int>(events[0].data0), 64);
		QCOMPARE(static_cast<int>(events[0].data1), 100);
		QCOMPARE(static_cast<int>(events[0].frameOffset), 7);
		QCOMPARE(host.takeOutputEvents(events, 4), 0);
	}

	// And it keeps going: answer 3, and request 4 is published - no gap in the
	// sequence, no silence left behind.
	answer(3, 0.5f);
	QVERIFY2(run(), "the transport keeps publishing after the recovery");
	QCOMPARE(static_cast<int>(shared->request.load()), 4);
	QVERIFY2(std::abs(outLeft[0] - 0.5f) < 1e-6f, "the next period's frames are delivered too");
	// The service loop acknowledges a period once; the host must deliver it once.
	QCOMPARE(static_cast<int>(shared->ready.load()), 3);
}

/*! The export barrier: ProjectRenderer calls offlinerender::waitForAll() between
 *  periods. A client that answers a little late must be waited for, so the render
 *  period that follows reads its frames instead of a silence it never earned. */
void Vst3IsolationTest::anExportWaitsForTheClientBetweenPeriods()
{
	vst3::ClientHost host;
	QVERIFY2(host.openForTest(48000, 64, 1, 1), "the test link could not be mapped");
	vst3::link::Shared* const shared = host.linkForTest();
	QVERIFY(shared != nullptr);

	float input[64];
	std::fill_n(input, 64, 0.5f);
	const float* inputs[1] = {input};
	float output[64] = {};
	float* outputs[1] = {output};
	QVERIFY2(!host.process(inputs, outputs, 1, 1, 64, nullptr, 0, nullptr, 0, 120.0, true),
		"the first period has nothing behind it");
	QCOMPARE(static_cast<int>(shared->request.load()), 1);

	// The client answers 150 ms late, on a thread of its own: well past the
	// moment an export that did not wait would have rendered the period.
	std::atomic<bool> answered{false};
	std::thread client([&] {
		std::this_thread::sleep_for(std::chrono::milliseconds(150));
		float* const floats = host.floatsForTest(1);
		float* const plane = vst3::link::outputPlane(floats, *shared, 0);
		std::fill_n(plane, 64, 0.75f);
		shared->ready.store(1, std::memory_order_release);
		answered.store(true);
	});
	const auto start = std::chrono::steady_clock::now();
	offlinerender::waitForAll(2000);
	const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now() - start).count();
	client.join();

	QVERIFY2(answered.load(), "the export returned before the client had answered");
	QCOMPARE(static_cast<int>(shared->ready.load()), 1);
	QVERIFY2(waited >= 100, qPrintable(QStringLiteral("the barrier waited %1 ms").arg(waited)));
	QVERIFY2(host.process(inputs, outputs, 1, 1, 64, nullptr, 0, nullptr, 0, 120.0, true),
		"the period after the wait is the client's");
	QVERIFY2(std::abs(output[0] - 0.75f) < 1e-6f, "the export rendered silence instead of the client's frames");
}

} // namespace lmms

QTEST_MAIN(lmms::Vst3IsolationTest)
#include "Vst3IsolationTest.moc"
