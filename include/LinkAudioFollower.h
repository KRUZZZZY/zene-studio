/*
 * LinkAudioFollower.h - the audio-thread half of Ableton Link session sync
 *                       (docs/LINK-SYNC.md section 7).
 *
 * Song::processNextBuffer() calls followLinkSession() once per period. With sync
 * off that is one relaxed atomic load. With a session engaged it is, in this
 * order and nothing else:
 *   1. the period's host time: Link's HostTimeFilter over the running sample
 *      count, plus the output latency (one engine period plus the device's own);
 *   2. ONE capture -> change -> commit of the session through
 *      AbletonLinkSession::audioPeriod() - Link's captureAudioSessionState /
 *      commitAudioSessionState, used exactly as Link.hpp prescribes: in a local
 *      scope, on the audio thread only. The change carries a tempo the UI thread
 *      posted (a lock-free mailbox) and, with start/stop sync on, this
 *      transport's own start or stop edge;
 *   3. while the song plays: the frame/tick rate for the session tempo
 *      (Engine::updateFramesPerTickForTempo of its whole part - the engine runs a
 *      hair slow, never fast, and the phase lock makes up the difference
 *      forward), and the phase lock (include/LinkPhaseLock.h) applied to the
 *      play head: a bounded nudge of the frame offset, a count-in Hold, or a
 *      re-lock Jump.
 * No allocation, no lock, no log, no Qt call that allocates: the reposition
 * uses Timeline::setTicks, which the loop wrap (Song::enforceLoop) already calls
 * on this thread. LinkPhaseLockTest measures the allocation count.
 *
 * Every control-side setter is a relaxed or release atomic store: the UI thread
 * never waits on the audio thread, except in attach() and beginAppCommit(), which
 * wait for the period in flight to let go of the session before the caller
 * destroys or modifies it. The audio thread never waits on the UI thread: a
 * period that finds the application-commit claim set leaves the session alone for
 * that period.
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

#ifndef LMMS_LINK_AUDIO_FOLLOWER_H
#define LMMS_LINK_AUDIO_FOLLOWER_H

#include <atomic>
#include <cstdint>

#include "AbletonLinkSession.h"
#include "LinkPhaseLock.h"
#include "lmms_export.h"

namespace lmms
{

class Song;
class Timeline;

//! What Song::processNextBuffer() does with this period.
enum class LinkPeriod
{
	Off,        //!< no session engaged: the engine's own block
	Following,  //!< engaged: render the block as usual (rate and play head already set)
	Hold,       //!< the count-in to the session's phase: render nothing, advance nothing
	Released    //!< the follower stopped setting the rate: restore the engine's own
};

//! A snapshot of the follower for link.get_state and the tests.
struct LinkFollowerReading
{
	bool engaged = false;
	bool locked = false;
	std::uint64_t periods = 0;
	std::uint64_t holds = 0;
	std::uint64_t jumps = 0;
	double lastErrorBeats = 0.0;
	std::int64_t lastHostTimeUs = 0;
};

/*! Test seam; the product never sets one and LinkPhaseLockTest is the only
 *  setter. Each callback runs on the thread named here, and a callback that runs
 *  on the audio thread does what any audio-thread code does: no allocation, no
 *  lock, no log.
 *   - inPeriod:   audio thread, inside a period, after the session pointer is
 *                 loaded and while it is held (BusyScope). Lets a test keep one
 *                 period in flight at a point the test chooses.
 *   - attachWait: control thread, once per poll of a control-thread wait loop
 *                 (attach()'s or the application-commit claim's), in place of the
 *                 yield. Lets a test see that the caller waits and release the
 *                 period it is waiting for. */
struct LinkFollowerSeam
{
	void (*inPeriod)(void* context) = nullptr;
	void (*attachWait)(void* context) = nullptr;
	void* context = nullptr;
};

class LMMS_EXPORT LinkAudioFollower
{
public:
	//! Main thread: construct the process-wide follower before rendering starts.
	static void initialize();
	static LinkAudioFollower& instance();

	// ---- control side (UI thread) ------------------------------------------
	//! Publish the session the audio thread may use. Returns only once no period
	//! is using the session published before it - nullptr withdraws that session,
	//! a different pointer replaces it - so the caller may destroy the previous
	//! session the moment this returns.
	void attach(AbletonLinkSession* session);
	void setEngaged(bool on) { m_engaged.store(on, std::memory_order_release); }
	bool engaged() const { return m_engaged.load(std::memory_order_acquire); }
	void setQuantum(double beats) { m_quantum.store(beats, std::memory_order_relaxed); }
	void setStartStopSync(bool on) { m_startStopSync.store(on, std::memory_order_relaxed); }
	//! Ask the next period to commit \a bpm to the session (Link's audio-thread commit).
	void requestTempo(double bpm) { m_requestedTempo.store(bpm, std::memory_order_release); }
	//! A tempo requested and not yet committed by a period, or 0.
	double pendingTempo() const { return m_requestedTempo.load(std::memory_order_acquire); }
	/*! The transport started, paused or stopped (Song::playbackStateChanged).
	 *  The audio thread also sees the transport's state each period, but a stop
	 *  and a start inside ONE period look like no change at all there; this log
	 *  makes every edge visible, in order, with the state it left the transport
	 *  in - the Song's own (Engine::getSong()), or \a rolling - so a period can
	 *  commit a stop and the next one the start that followed it. Lock-free. */
	void noteTransportEdge();
	void noteTransportEdge(bool rolling);
	//! True when a period ran within the last 200 ms of \a nowUs (Link clock):
	//! the audio thread is running, so session changes must go through it.
	bool audioRunning(std::int64_t nowUs) const;
	/*! The application thread is about to modify the session itself - Link's
	 *  application-thread commit (AbletonLinkSession::appSetTempo), which Link
	 *  prescribes for when the audio thread is NOT running. audioRunning() is a
	 *  reading of the last period, not a lock, so a period can start in the moment
	 *  between that reading and the commit; this claim makes the two exclusive:
	 *  it returns once no period is inside the session, and every period that
	 *  starts after it leaves the session alone until endAppCommit(). Control
	 *  thread only; the pair does not nest. */
	void beginAppCommit();
	void endAppCommit();
	LinkFollowerReading reading() const;
	/*! True when the session's start/stop state \a playing at \a startTimeUs
	 *  (LinkTimelinePoint) is one this follower committed for a queued edge the
	 *  transport had already left again - a stop between a stop and a restart.
	 *  AbletonLinkBridge must not play that state back into the Song as a peer's
	 *  command: the Song is already past it, and the next period commits where
	 *  it is now. Any thread; lock-free. */
	bool queuedEcho(bool playing, std::int64_t startTimeUs) const;

	// ---- audio thread ------------------------------------------------------
	LinkPeriod process(Song& song, bool rolling) noexcept;

	//! Test seam (see LinkFollowerSeam); nullptr removes it. Control thread.
	void setTestSeam(const LinkFollowerSeam* seam) { m_seam.store(seam, std::memory_order_release); }

private:
	//! The transport edge one period commits (nextEdge).
	struct EdgeStep
	{
		bool edged = false;        //!< commit this period's start/stop state
		bool rolling = false;      //!< the state this period commits and follows
		bool intermediate = false; //!< a state a later queued edge leaves again
	};

	struct PeriodClock
	{
		std::int64_t hostUs = 0;
		double frames = 0.0;
		double rate = 0.0;
	};

	LinkPeriod disengaged() noexcept;
	LinkPeriod engagedPeriod(AbletonLinkSession& session, Song& song, bool rolling) noexcept;
	PeriodClock clockFor(AbletonLinkSession& session) noexcept;
	std::int64_t filteredHostTime(AbletonLinkSession& session, std::int64_t now, const PeriodClock& clock) noexcept;
	EdgeStep nextEdge(bool rolling) noexcept;
	void publishQueuedEdge(bool playing, std::int64_t hostUs) noexcept;
	LinkPeriod holdForEdge(bool rolling) noexcept;
	LinkAudioChange takeChange(Song& song, bool rolling, bool edged) noexcept;
	LinkPeriod lockPeriod(Song& song, const LinkTimelinePoint& point, const PeriodClock& clock,
		bool started) noexcept;
	void apply(Timeline& timeline, const link::PhaseLockOutput& out, double framesPerTick) noexcept;
	LinkPeriod releaseRate() noexcept;
	//! One poll of attach()'s wait: the test seam's callback, or a yield.
	void pauseAttachWait() const;

	std::atomic<AbletonLinkSession*> m_session{nullptr};
	std::atomic<bool> m_busy{false};
	//! Held from beginAppCommit() to endAppCommit(): no period touches the session.
	std::atomic<bool> m_appCommit{false};
	//! Test seam (LinkFollowerSeam); read once per engaged period and per poll below.
	std::atomic<const LinkFollowerSeam*> m_seam{nullptr};
	std::atomic<bool> m_engaged{false};
	std::atomic<bool> m_startStopSync{false};
	std::atomic<double> m_quantum{4.0};
	std::atomic<double> m_requestedTempo{0.0};
	/*! noteTransportEdge(): the edge count in the high 32 bits, and in the low
	 *  32 bit (count % 32) the state edge number `count` left the transport in. */
	std::atomic<std::uint64_t> m_transportLog{0};
	//! The last queued (intermediate) edges committed, as hostUs * 2 + playing,
	//! for queuedEcho(); written by the audio thread only.
	static constexpr std::uint32_t QueuedEchoSlots = 4;
	std::atomic<std::int64_t> m_queuedEchoes[QueuedEchoSlots];
	std::atomic<std::uint32_t> m_queuedEchoCount{0};

	// diagnostics, written by the audio thread
	std::atomic<std::int64_t> m_lastPeriodUs{0};
	std::atomic<std::int64_t> m_lastHostUs{0};
	std::atomic<double> m_lastError{0.0};
	std::atomic<bool> m_locked{false};
	std::atomic<std::uint64_t> m_periods{0};
	std::atomic<std::uint64_t> m_holds{0};
	std::atomic<std::uint64_t> m_jumps{0};

	// audio-thread state
	link::PhaseLock m_lock;
	double m_sampleTime = 0.0;
	bool m_wasEngaged = false;
	bool m_wasRolling = false;
	std::uint32_t m_seenEdges = 0;
	bool m_overriding = false;
};

//! The one call Song::processNextBuffer() makes per period (see the header).
LMMS_EXPORT LinkPeriod followLinkSession(Song& song, bool rolling) noexcept;

} // namespace lmms

#endif // LMMS_LINK_AUDIO_FOLLOWER_H
