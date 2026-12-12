/*
 * LinkAudioFollower.cpp - include/LinkAudioFollower.h: the audio-thread half of
 *                         Ableton Link session sync. Read the header first; it
 *                         lists everything a period does and why each step is
 *                         realtime-safe.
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
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include "LinkAudioFollower.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <thread>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Song.h"
#include "Timeline.h"

namespace lmms
{

namespace
{

//! Zene's beat is a quarter note, DefaultTicksPerBar / 4 ticks - a Link beat.
constexpr double TicksPerBeat = DefaultTicksPerBar / 4.0;
//! A period within this of "now" means the audio thread is running.
constexpr std::int64_t AudioAliveUs = 200000;
//! The transport edge log keeps the state of this many most recent edges.
constexpr std::uint32_t EdgeHistory = 32;
std::uint32_t edgeCount(std::uint64_t log) { return static_cast<std::uint32_t>(log >> 32); }
bool edgeState(std::uint64_t log, std::uint32_t edge) { return ((log >> (edge % EdgeHistory)) & 1u) != 0; }
//! The first two state changes among the edges logged after \a seen.
struct EdgeScan
{
	int changes = 0;               //!< 0, 1 or 2 (the scan stops at the second)
	std::uint32_t firstChange = 0; //!< the edge number of the first change
	bool state = false;            //!< the state after the last change scanned
};

EdgeScan scanEdges(std::uint64_t log, std::uint32_t seen, bool state)
{
	const std::uint32_t count = edgeCount(log);
	// Only the last EdgeHistory edges are in the log; older ones are long past.
	std::uint32_t edge = count - seen > EdgeHistory ? count - EdgeHistory : seen;
	EdgeScan scan;
	scan.state = state;
	while (edge != count && scan.changes < 2)
	{
		++edge;
		if (edgeState(log, edge) == scan.state) { continue; }
		scan.state = !scan.state;
		if (++scan.changes == 1) { scan.firstChange = edge; }
	}
	return scan;
}

//! Constructed during Song setup; render-thread access is a plain pointer read.
LinkAudioFollower* s_follower = nullptr;

//! Marks the session in use for the length of one period, so attach(nullptr)
//! can wait for it to be let go of.
class BusyScope
{
public:
	explicit BusyScope(std::atomic<bool>& busy) : m_busy(busy) { m_busy.store(true); }
	~BusyScope() { m_busy.store(false, std::memory_order_release); }
	BusyScope(const BusyScope&) = delete;
	BusyScope& operator=(const BusyScope&) = delete;

private:
	std::atomic<bool>& m_busy;
};

double playHeadBeats(const Timeline& timeline, double framesPerTick)
{
	return (static_cast<double>(timeline.ticks())
		+ static_cast<double>(timeline.frameOffset()) / framesPerTick) / TicksPerBeat;
}

/*! Move the frame offset by \a frames without changing which tick is processed:
 *  backward never below one frame into the tick (frame 0 is where the tick's
 *  events fire, Song::processNextBuffer), forward never more than half a frame
 *  into the next tick (that tick is then processed, as it would have been). */
void nudgeFrameOffset(Timeline& timeline, double frames, double framesPerTick)
{
	const double offset = timeline.frameOffset();
	const double moved = frames >= 0.0 ? std::min(offset + frames, framesPerTick + 0.5)
		: std::max(offset + frames, std::min(offset, 1.0));
	timeline.setFrameOffset(static_cast<float>(moved));
}

//! The re-lock: put the play head on a beat of the session grid, through the
//! conversion the phase lock owns (link::playHeadForBeat).
void jumpTo(Timeline& timeline, double beats, double framesPerTick)
{
	const link::PlayHead head = link::playHeadForBeat(beats, framesPerTick);
	timeline.setTicks(head.ticks);
	timeline.setFrameOffset(head.frameOffset);
}

} // namespace

void LinkAudioFollower::initialize()
{
	// Called from Song setup on the main thread, before the audio device starts.
	// Keep the allocation alive for process lifetime; the render thread may still
	// reach it during static destruction.
	if (s_follower == nullptr) { s_follower = new LinkAudioFollower(); }
}

LinkAudioFollower& LinkAudioFollower::instance()
{
	// Song::Song() initializes this on the main thread before rendering starts.
	return *s_follower;
}

void LinkAudioFollower::attach(AbletonLinkSession* session)
{
	// Publish FIRST and wait after it: a period raises m_busy before it loads the
	// pointer (process), so once the flag is seen clear after this exchange, no
	// period can still be holding the session that was published before it -
	// whether that one is withdrawn (nullptr) or replaced by a different session.
	// A replacement therefore returns only when the previous session is free to
	// destroy, which is what a caller that swaps sessions needs.
	AbletonLinkSession* const previous = m_session.exchange(session);
	if (session != nullptr && (previous == nullptr || previous == session))
	{
		// Nothing published before this store is in a period: nothing to wait for.
		return;
	}
	while (m_busy.load()) { pauseAttachWait(); }
}

void LinkAudioFollower::pauseAttachWait() const
{
	if (const LinkFollowerSeam* const seam = m_seam.load(std::memory_order_acquire))
	{
		if (seam->attachWait != nullptr)
		{
			seam->attachWait(seam->context);
			return;
		}
	}
	std::this_thread::yield();
}

void LinkAudioFollower::beginAppCommit()
{
	// Claim FIRST and wait after it, the order attach() uses: a period raises
	// m_busy before it reads the claim (process), so once the flag is seen clear
	// here no period is inside the session, and a period that starts after this
	// store reads the claim and stays out of it until endAppCommit(). Both
	// seq_cst: the claim store and the audio thread's claim load are the two sides
	// of a Dekker pattern with the m_busy handshake, and only a total order over
	// them makes "the claim was not seen, so the period raised m_busy first" hold.
	m_appCommit.store(true, std::memory_order_seq_cst);
	while (m_busy.load()) { pauseAttachWait(); }
}

void LinkAudioFollower::endAppCommit()
{
	m_appCommit.store(false, std::memory_order_seq_cst);
}

void LinkAudioFollower::noteTransportEdge()
{
	// The state Song::processNextBuffer() passes as `rolling`: the song playing
	// in Song mode, not exporting.
	const Song* song = Engine::getSong();
	noteTransportEdge(song != nullptr && song->isPlaying() && song->playMode() == Song::PlayMode::Song);
}

void LinkAudioFollower::noteTransportEdge(bool rolling)
{
	std::uint64_t log = m_transportLog.load(std::memory_order_relaxed);
	std::uint64_t next = 0;
	do
	{
		const std::uint32_t edge = edgeCount(log) + 1u;
		const std::uint64_t bit = std::uint64_t{1} << (edge % EdgeHistory);
		const std::uint64_t states = (rolling ? (log | bit) : (log & ~bit)) & 0xffffffffu;
		next = (static_cast<std::uint64_t>(edge) << 32) | states;
	} while (!m_transportLog.compare_exchange_weak(log, next, std::memory_order_release,
		std::memory_order_relaxed));
}

bool LinkAudioFollower::audioRunning(std::int64_t nowUs) const
{
	const std::int64_t last = m_lastPeriodUs.load(std::memory_order_relaxed);
	return last != 0 && nowUs - last < AudioAliveUs;
}

LinkFollowerReading LinkAudioFollower::reading() const
{
	LinkFollowerReading reading;
	reading.engaged = engaged();
	reading.locked = m_locked.load(std::memory_order_relaxed);
	reading.periods = m_periods.load(std::memory_order_relaxed);
	reading.holds = m_holds.load(std::memory_order_relaxed);
	reading.jumps = m_jumps.load(std::memory_order_relaxed);
	reading.lastErrorBeats = m_lastError.load(std::memory_order_relaxed);
	reading.lastHostTimeUs = m_lastHostUs.load(std::memory_order_relaxed);
	return reading;
}

LinkPeriod LinkAudioFollower::process(Song& song, bool rolling) noexcept
{
	if (!m_engaged.load(std::memory_order_acquire)) { return disengaged(); }
	const BusyScope busy(m_busy);
	AbletonLinkSession* session = m_session.load();
	if (session == nullptr) { return disengaged(); }
	// An application-thread commit holds the session (beginAppCommit): this period
	// leaves it alone instead of capturing, changing and committing it at the same
	// time (Link.hpp). One seq_cst load and a branch - the audio thread never waits
	// for the control thread - and no follower state moves: the rate and play head
	// of the last period still stand, so the block renders as usual.
	if (m_appCommit.load(std::memory_order_seq_cst))
	{
		return m_wasEngaged ? LinkPeriod::Following : LinkPeriod::Off;
	}
	if (const LinkFollowerSeam* const seam = m_seam.load(std::memory_order_acquire))
	{
		if (seam->inPeriod != nullptr) { seam->inPeriod(seam->context); }
	}
	return engagedPeriod(*session, song, rolling);
}

LinkPeriod LinkAudioFollower::disengaged() noexcept
{
	// Sync off and nothing to undo: the period pays this test and nothing else.
	if (!m_wasEngaged && !m_overriding) { return LinkPeriod::Off; }
	m_wasEngaged = false;
	m_wasRolling = false;
	m_lock.reset();
	m_locked.store(false, std::memory_order_relaxed);
	return m_overriding ? releaseRate() : LinkPeriod::Off;
}

LinkPeriod LinkAudioFollower::releaseRate() noexcept
{
	if (!m_overriding) { return LinkPeriod::Following; }
	m_overriding = false;
	return LinkPeriod::Released;
}

LinkPeriod LinkAudioFollower::engagedPeriod(AbletonLinkSession& session, Song& song, bool rolling) noexcept
{
	if (!m_wasEngaged)
	{
		session.resetHostTimeFilter();
		m_sampleTime = 0.0;
		m_wasEngaged = true;
		// Joining is not a start or a stop: the transport's state when sync is
		// switched on is not announced (Link.hpp: the local start/stop state
		// persists when joining), and a song already playing re-locks in place.
		m_seenEdges = edgeCount(m_transportLog.load(std::memory_order_acquire));
		m_wasRolling = rolling;
	}
	const PeriodClock clock = clockFor(session);
	const EdgeStep edge = nextEdge(rolling);
	const LinkAudioChange change = takeChange(song, edge.rolling, edge.edged);
	// Published BEFORE the commit, so the application thread that sees the
	// committed state also sees that it is this follower's own (queuedEcho).
	if (edge.intermediate) { publishQueuedEdge(edge.rolling, clock.hostUs); }
	const double quantum = m_quantum.load(std::memory_order_relaxed);
	const LinkTimelinePoint point = session.audioPeriod(clock.hostUs, quantum, change);
	m_periods.fetch_add(1, std::memory_order_relaxed);
	m_lastHostUs.store(clock.hostUs, std::memory_order_relaxed);
	const bool started = rolling && edge.edged;
	m_wasRolling = edge.rolling;
	if (edge.intermediate) { return holdForEdge(rolling); }
	if (!rolling)
	{
		m_lock.reset();
		m_locked.store(false, std::memory_order_relaxed);
		return releaseRate();
	}
	return lockPeriod(song, point, clock, started);
}

LinkAudioFollower::EdgeStep LinkAudioFollower::nextEdge(bool rolling) noexcept
{
	// Link takes one start/stop state per commit and Zene commits once a period,
	// so edges queued between two periods go out one change at a time, in order:
	// a stop and a start inside one period commit the stop now and the start the
	// next period, instead of collapsing into the "playing" the session already
	// says (and drops). Edges that do not change the state are passed over.
	const std::uint64_t log = m_transportLog.load(std::memory_order_acquire);
	const std::uint32_t count = edgeCount(log);
	const EdgeScan scan = scanEdges(log, m_seenEdges, m_wasRolling);
	EdgeStep step;
	// Only start/stop sync sends an edge to Link: without it there is nothing to
	// put in order, and the transport's state is all a period follows.
	step.intermediate = m_startStopSync.load(std::memory_order_relaxed)
		&& (scan.changes == 2 || (scan.changes == 1 && scan.state != rolling));
	if (!step.intermediate)
	{
		// Nothing queued past what this period sees: commit the transport's state.
		step.edged = count != m_seenEdges || rolling != m_wasRolling;
		step.rolling = rolling;
		m_seenEdges = count;
		return step;
	}
	// The first change goes out now; the edges after it wait for the next period.
	m_seenEdges = scan.changes == 2 ? scan.firstChange : count;
	step.edged = true;
	step.rolling = !m_wasRolling;
	return step;
}

void LinkAudioFollower::publishQueuedEdge(bool playing, std::int64_t hostUs) noexcept
{
	const std::uint32_t next = m_queuedEchoCount.load(std::memory_order_relaxed);
	m_queuedEchoes[next % QueuedEchoSlots].store(hostUs * 2 + (playing ? 1 : 0), std::memory_order_relaxed);
	m_queuedEchoCount.store(next + 1u, std::memory_order_release);
}

bool LinkAudioFollower::queuedEcho(bool playing, std::int64_t startTimeUs) const
{
	// Link may carry a start/stop time through its session's beat grid and ghost
	// time and back (Controller.hpp, mapStartStopStateFromSessionToClient), which
	// rounds to whole microseconds at each step: a match is the same moment to
	// within a few microseconds. Two periods' host times are a period (at least
	// about a millisecond) apart, and a peer's edge does not land there by chance.
	constexpr std::int64_t ToleranceUs = 10;
	const std::uint32_t count = m_queuedEchoCount.load(std::memory_order_acquire);
	const std::uint32_t filled = std::min<std::uint32_t>(count, QueuedEchoSlots);
	for (std::uint32_t slot = 0; slot < filled; ++slot)
	{
		const std::int64_t entry = m_queuedEchoes[slot].load(std::memory_order_relaxed);
		const bool same = ((entry & 1) != 0) == playing && std::llabs(entry / 2 - startTimeUs) <= ToleranceUs;
		if (same) { return true; }
	}
	return false;
}

LinkPeriod LinkAudioFollower::holdForEdge(bool rolling) noexcept
{
	// This period announced a state the transport has already left again: the
	// play head is not locked to that state's session. A song that plays again
	// renders nothing and stays where it restarted, as it would have stood still
	// while stopped, and the next period starts the lock from there.
	m_lock.reset();
	m_locked.store(false, std::memory_order_relaxed);
	return rolling ? LinkPeriod::Hold : releaseRate();
}

LinkAudioFollower::PeriodClock LinkAudioFollower::clockFor(AbletonLinkSession& session) noexcept
{
	AudioEngine* engine = Engine::audioEngine();
	PeriodClock clock;
	clock.frames = static_cast<double>(engine->framesPerPeriod());
	clock.rate = static_cast<double>(engine->outputSampleRate());
	const AudioDevice* device = engine->audioDev();
	const double deviceLatency = device != nullptr ? static_cast<double>(device->outputLatencyFrames()) : 0.0;
	// The first sample of this period reaches the output one engine period plus
	// the device's own latency from now (Link README, "Host time").
	const double latencyUs = (clock.frames + deviceLatency) * 1e6 / std::max(clock.rate, 1.0);
	const std::int64_t now = session.clockMicros();
	clock.hostUs = filteredHostTime(session, now, clock) + static_cast<std::int64_t>(std::llround(latencyUs));
	m_sampleTime += clock.frames;
	m_lastPeriodUs.store(now, std::memory_order_relaxed);
	return clock;
}

std::int64_t LinkAudioFollower::filteredHostTime(AbletonLinkSession& session, std::int64_t now,
	const PeriodClock& clock) noexcept
{
	// The filter assumes the sample count and the clock advance together. A gap
	// in rendering (an xrun, a stalled engine, a device restart) breaks that, and
	// a filter that kept regressing over it would lag the clock - which would
	// stamp a start or stop EARLIER than a peer's, and Link keeps the later one.
	// So a reading further from `now` than two periods (plus 5 ms of scheduling
	// slack) restarts the filter, whose first estimate is `now` itself.
	const double gapUs = 2.0 * clock.frames * 1e6 / std::max(clock.rate, 1.0) + 5000.0;
	const std::int64_t filtered = session.hostTimeAtSample(m_sampleTime);
	if (std::fabs(static_cast<double>(filtered - now)) <= gapUs) { return filtered; }
	session.resetHostTimeFilter();
	m_sampleTime = 0.0;
	return session.hostTimeAtSample(m_sampleTime);
}

LinkAudioChange LinkAudioFollower::takeChange(Song& song, bool rolling, bool edged) noexcept
{
	LinkAudioChange change;
	change.tempo = m_requestedTempo.exchange(0.0, std::memory_order_acq_rel);
	if (m_startStopSync.load(std::memory_order_relaxed) && edged)
	{
		// This transport's own edge. AbletonLinkSession commits it only when the
		// session does not already say the same, so a start this engine made
		// BECAUSE the session started is not echoed back as a new start.
		change.playing = rolling ? 1 : 0;
		change.requestBeat = playHeadBeats(song.getTimeline(), Engine::framesPerTick());
	}
	return change;
}

LinkPeriod LinkAudioFollower::lockPeriod(Song& song, const LinkTimelinePoint& point,
	const PeriodClock& clock, bool started) noexcept
{
	// The whole part of the session tempo: the engine never runs FAST, so the
	// phase lock only ever has to make up ground forward (see the header).
	Engine::updateFramesPerTickForTempo(std::max(1, static_cast<int>(std::floor(point.tempo))));
	m_overriding = true;
	const double framesPerTick = Engine::framesPerTick();
	Timeline& timeline = song.getTimeline();

	link::PhaseLockInput in;
	in.linkBeat = point.beat;
	in.quantum = m_quantum.load(std::memory_order_relaxed);
	in.zeneBeat = playHeadBeats(timeline, framesPerTick);
	in.periodBeats = clock.frames * point.tempo / (60.0 * std::max(clock.rate, 1.0));
	in.started = started;
	// Join a session someone ELSE started; a start this period committed itself
	// counts in to the session's phase like a local start (immediate when alone,
	// where the commit mapped the play head's beat to now).
	in.joinRunning = started && point.playing && !point.committedPlaying
		&& m_startStopSync.load(std::memory_order_relaxed);
	in.sessionStartBeat = point.startBeat;
	const link::PhaseLockOutput out = m_lock.step(in);
	m_lastError.store(out.errorBeats, std::memory_order_relaxed);
	m_locked.store(m_lock.locked(), std::memory_order_relaxed);
	if (out.action == link::PhaseAction::Hold)
	{
		m_holds.fetch_add(1, std::memory_order_relaxed);
		return LinkPeriod::Hold;
	}
	apply(timeline, out, framesPerTick);
	return LinkPeriod::Following;
}

void LinkAudioFollower::apply(Timeline& timeline, const link::PhaseLockOutput& out, double framesPerTick) noexcept
{
	if (out.action == link::PhaseAction::Jump)
	{
		m_jumps.fetch_add(1, std::memory_order_relaxed);
		jumpTo(timeline, out.targetBeat, framesPerTick);
		return;
	}
	nudgeFrameOffset(timeline, out.moveBeats * TicksPerBeat * framesPerTick, framesPerTick);
}

LinkPeriod followLinkSession(Song& song, bool rolling) noexcept
{
	return LinkAudioFollower::instance().process(song, rolling);
}

} // namespace lmms
