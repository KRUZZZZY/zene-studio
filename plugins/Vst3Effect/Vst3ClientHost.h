/*
 * Vst3ClientHost.h - the host side of out-of-process VST3 hosting (stage 1)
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

#ifndef LMMS_VST3_CLIENT_HOST_H
#define LMMS_VST3_CLIENT_HOST_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QProcess>
#include <QString>

#include "OfflineRenderBarrier.h"
#include "Vst3ClientLink.h"

namespace lmms::vst3
{

//! The client executable's token: what the crash record and `oop.*` are keyed by.
inline constexpr auto ClientExecutableToken = "zene-vst3-client";

/*! One VST3 instance, hosted in a process of its own (`zene-vst3-client`).
 *
 *  The host keeps its own in-process copy of the plug-in for everything that is
 *  not audio - the parameter list, the editor, state chunks - and hands the
 *  audio to the client. That is what makes a crash of the client survivable: the
 *  process that owns the project, the song and every other plug-in is not the
 *  process the plug-in's process() runs in.
 *
 *  THREADS. start()/stop()/state()/parameters()/latencyFrames() are GUI-thread
 *  calls and may allocate, wait and log. process() is the audio thread: it
 *  copies planes in and out, writes the slot header and reads/writes four
 *  relaxed atomics. It allocates nothing, takes no lock, waits for nothing and
 *  never touches the QProcess. The pointers it dereferences are published by
 *  start() under a release store of `m_running`, and withdrawn by stop() under
 *  a release store of the same flag, so the audio thread's acquire load is what
 *  orders them (see the comment on m_running).
 *
 *  A client that dies changes nothing about the project or this process: the
 *  instance reports `separate-process-exited`, its periods render as silence
 *  until a caller asks for `oop.restart`, and the death is recorded under the
 *  client executable's name by HostTracker (the same accounting VST2 and
 *  ZynAddSubFx use, so the crash-loop refusal covers this family too).
 */
class ClientHost : public offlinerender::Participant
{
public:
	//! What this instance's client is doing.
	enum class State
	{
		Stopped, //!< no client has been started, or it was stopped on purpose
		Running, //!< a client is running and processing
		Exited,  //!< a client ran and has gone away (a crash or a killed process)
		Failed   //!< a client could not be started, or refused the plug-in
	};

	ClientHost();
	~ClientHost();

	ClientHost(const ClientHost&) = delete;
	auto operator=(const ClientHost&) -> ClientHost& = delete;

	/*! Starts a fresh client for `modulePath` + `classId` and restores the two
	 *  state chunks into it. A client already running is stopped first, so this
	 *  is also the restart path. `parameterIds` are the host's parameter ids in
	 *  its own order: the client verifies its list against them and refuses to
	 *  run against a module whose parameter surface differs.
	 *  @return false (with *error set) when no client could be started. */
	auto start(const QString& modulePath, const QString& classId, std::uint32_t sampleRate,
		int framesPerPeriod, int inChannels, int outChannels,
		const std::vector<std::uint32_t>& parameterIds,
		const QByteArray& componentState, const QByteArray& controllerState,
		const QString& instanceLabel, QString* error) -> bool;

	//! Stops the client if one is running. Deliberate: recorded as a shutdown, never as a crash.
	void stop();

	auto state() const -> State { return m_state; }
	auto isRunning() const -> bool { return m_state == State::Running && m_running.load(std::memory_order_acquire); }
	//! pid of the client process, 0 when none is running.
	auto processId() const -> qint64;
	//! The client executable's token (`zene-vst3-client`), as the crash record is keyed.
	auto clientToken() const -> QString { return QString::fromLatin1(ClientExecutableToken); }
	//! The last error a client reported, or why it could not be started.
	auto lastError() const -> QString { return m_lastError; }

	/*! One period. Publishes this period's input, parameter values, MIDI and
	 *  transport state into the slot the client is free to read, and copies the
	 *  PREVIOUS period's output out of the slot the client finished. When the
	 *  geometry does not match what the client was started with (a buffer-size
	 *  change), or no client is running, every output channel is cleared and
	 *  false is returned: the caller's period becomes silence, never stale data.
	 *  Audio thread. */
	auto process(const float* const* inputs, float* const* outputs, int inChannels, int outChannels,
		int frames, const float* parameters, int parameterCount, const link::MidiEvent* events,
		int eventCount, double tempo, bool playing) -> bool;

	//! The plug-in's own latency plus the one-period pipeline, or 0 when nothing runs. GUI thread.
	auto latencyFrames() const -> int;
	//! Whether the client's geometry no longer matches the caller's (GUI thread: re-start it).
	auto geometryMismatch(int inChannels, int outChannels, int frames) const -> bool;
	//! Periods rendered as silence because the client was behind. Any thread.
	auto overruns() const -> std::uint32_t;
	//! The parameter values the client last published, in the host's parameter order.
	//! False when the client has not published any (no client, or it has not processed yet).
	auto clientParameters(std::vector<float>* values) const -> bool;

	/*! Audio thread, right after process() returned true: the events the plug-in
	 *  produced for the period process() just delivered, with their frame offsets
	 *  inside it. Reads them ONCE: a second call for the same period returns 0, so
	 *  a note is never forwarded twice. Copies only, no allocation. */
	auto takeOutputEvents(link::MidiEvent* out, int capacity) -> int;
	//! Output events the client dropped because a slot was full. Any thread.
	auto outputEventsDropped() const -> std::uint32_t;

	/*! offlinerender::Participant: an export calls this between periods, so the
	 *  client's frames for the period about to be rendered are in the slot before
	 *  the render period reads them. Never the audio thread; waits at most
	 *  @a limitMs, and returns at once when no client runs. */
	void waitUntilCaughtUp(int limitMs) override;

#ifdef LMMS_TESTING
	/*! Test seams (LMMS_TESTING builds only). openForTest() maps the link exactly
	 *  as start() does and marks the host running against a client the TEST
	 *  plays; nothing is spawned, so a test can drive the shipped process() with
	 *  the clock it chooses. GUI thread. */
	auto openForTest(std::uint32_t sampleRate, int framesPerPeriod, int inChannels, int outChannels) -> bool;
	//! The mapped block the test plays the client's part in. Null until openForTest().
	auto linkForTest() -> link::Shared*;
	//! Slot `index` (0 or 1) of that block, and its float area: where a test writes
	//! the output planes and the events it plays the client's part with.
	auto slotForTest(std::uint32_t index) -> link::Slot*;
	auto floatsForTest(std::uint32_t index) -> float*;
#endif

	//! The client executable this build ships, resolved where it was installed.
	static auto executablePath() -> QString;

private:
	void onFinished(int exitCode, QProcess::ExitStatus exitStatus);
	void onError(QProcess::ProcessError error);
	void releaseSegments();

	//! The two mapped segments (the audio transport and the initial state).
	class Segments;

	/*! Why this start request cannot be served, or an empty string when it can.
	 *  GUI thread; one place for the bounds the link's layout imposes. */
	static auto startProblem(const QString& modulePath, int framesPerPeriod, int inChannels,
		int outChannels, std::size_t parameterCount) -> QString;
	//! Why this geometry does not fit the link, or an empty string when it does.
	static auto geometryProblem(int framesPerPeriod, int inChannels, int outChannels) -> QString;
	/*! Maps the two segments and writes the geometry, the parameter ids and the
	 *  state chunks into them. On success m_segments owns them. GUI thread. */
	auto openSegments(const link::Shared& geometry, const std::vector<std::uint32_t>& parameterIds,
		const QByteArray& componentState, const QByteArray& controllerState, QString* error) -> bool;
	//! The client's command line: the two keys and the geometry, nothing else.
	static auto clientArguments(const QString& modulePath, const QString& classId,
		std::uint32_t sampleRate, int framesPerPeriod, int inChannels, int outChannels,
		const QString& linkKey, const QString& initKey) -> QStringList;
	//! Waits for the client to report Running; false with *why when it did not, and
	//! the process is stopped either way. GUI thread.
	auto waitUntilRunning(Segments& segments, QString* why) -> bool;
	//! Why the client is not running, in the client's own words when it wrote any.
	auto startFailureReason(Segments& segments) -> QString;
	/*! Audio thread: true when the slot that request `published + 1` would be
	 *  published into is free - the client has finished the period that occupied
	 *  it two publications ago. False means this call publishes nothing and the
	 *  request sequence stays gap-free. */
	static auto slotFree(std::uint32_t published, std::uint32_t ready) -> bool;
	//! True when the client has finished a period the host has not delivered yet. Audio thread.
	static auto undeliveredPeriod(std::uint32_t delivered, std::uint32_t ready) -> bool;
	/*! Audio thread: copies the newest finished period's output planes out, once,
	 *  and remembers the period. False when there is nothing new to deliver. */
	auto deliverNewest(std::uint32_t ready, float* const* outputs, int outChannels, int frames) -> bool;
	/*! Audio thread: publishes the next request into the free slot, or counts the
	 *  missed deadline and publishes nothing. */
	auto publishNext(std::uint32_t ready, const float* const* inputs, int inChannels, int outChannels,
		int frames, const float* parameters, int parameterCount, const link::MidiEvent* events,
		int eventCount, double tempo, bool playing) -> bool;
	//! Audio thread: one more missed deadline, in this object and in the shared block.
	void noteOverrun();
	/*! Audio thread: this period's input planes, values and events into `slot`.
	 *  Copies only; every pointer it writes through came from start(). */
	static void publishInputs(link::Slot* slot, float* floats, const link::Shared& shared,
		const float* const* inputs, int inChannels, int outChannels, int frames,
		const float* parameters, int parameterCount, const link::MidiEvent* events, int eventCount,
		double tempo, bool playing);
	//! Audio thread: copies the answered period's output planes into the caller's buffers.
	static void copyOutputs(float* const* outputs, int outChannels, int frames, float* floats,
		const link::Shared& shared, int preparedFrames);

	QProcess m_process;
	QString m_lastError;
	State m_state = State::Stopped;
	//! Set by stop() so the finished() handler records a shutdown rather than a crash.
	bool m_stopRequested = false;
	QString m_instanceLabel;

	//! The mapped segments. Owned by this object while it lives.
	std::unique_ptr<Segments> m_segments;

	/*! Publication flag for the audio thread: the shared block and the client's
	 *  geometry are valid only while this is true, and both are written before a
	 *  release store of true (start()) and cleared after a release store of false
	 *  (stop()). */
	std::atomic<bool> m_running{false};
	//! The newest period the audio thread PUBLISHED. Gap-free; start() resets it. Audio thread only.
	std::atomic<std::uint32_t> m_published{0};
	//! The newest period the audio thread DELIVERED to its caller. Audio thread only.
	std::atomic<std::uint32_t> m_delivered{0};
	//! True while the period process() delivered has events nobody took yet. Audio thread only.
	bool m_outputEventsPending = false;
	//! True while this object is in the export barrier's registry. GUI thread.
	bool m_inRenderBarrier = false;
	//! Periods rendered as silence because the client was more than one period behind.
	std::atomic<std::uint32_t> m_overruns{0};
};

} // namespace lmms::vst3

#endif // LMMS_VST3_CLIENT_HOST_H
