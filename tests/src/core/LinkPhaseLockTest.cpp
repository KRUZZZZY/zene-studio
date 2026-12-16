/*
 * LinkPhaseLockTest.cpp - the Ableton Link follower's beat-grid arithmetic
 *                         (include/LinkPhaseLock.h), case by case with numbers
 *                         worked by hand, and the audio-thread follower
 *                         (include/LinkAudioFollower.h) held to the realtime rule.
 *
 * The arithmetic needs no network and no engine, so every rule the header states
 * is pinned here with exact inputs: the count-in, the join of a running session,
 * the bounded nudge, the re-lock of a seek, and sync switched on mid-song.
 *
 * The realtime half: 64 periods of followLinkSession() - with a tempo committed
 * through the mailbox, a start/stop edge, a count-in, a lock and a re-lock jump
 * among them - allocate nothing on the calling thread. The count goes through
 * the shared AllocationProbe.h (via LinkRealtimeProbe.h's allocationsDuring()),
 * whose operator new replaces the WHOLE program's since BUGS_FOUND 13.9's fix.
 *
 * The lifetime half: attach() publishes the session the audio thread may use and
 * returns only once the session it replaces is out of every period, so the caller
 * may destroy it there. The test parks one period inside the follower through the
 * seam (LinkFollowerSeam) and lets attach()'s own wait loop release it.
 *
 * The commit half: AbletonLinkBridge::commitTempo's application-thread commit
 * (Link's appSetTempo, for when the audio thread is not running) takes the
 * follower's application-commit claim, which waits for the period in flight and
 * keeps the next one out of the session - so a point-in-time audioRunning()
 * reading never lets an application commit and an audio-thread one overlap. The
 * same parked period proves it: a commit without the claim returns into it.
 *
 * The release half: the block that releases the session (LinkPeriod::Released) is
 * the engine's own again, and with a tempo map in force that means the MAP's tempo
 * at the play head in that very block - not the global tempo, which is only the
 * tempo before the map's first event - so the release costs no block at the wrong
 * rate. The four periods are driven through Song::processNextBuffer() and their
 * frame/tick rates compared with the engine's own expression, with a map and
 * without one.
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

#include <QtTest>

#include <atomic>
#include <limits>
#include <thread>

#include "AbletonLinkBridge.h"
#include "AbletonLinkSession.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "LinkAudioFollower.h"
#include "LinkPhaseLock.h"
#include "LinkSync.h"
#include "Song.h"
#include "TempoMap.h"
#include "TimePos.h"
// The shared allocation probe (its operator new replaces the whole program's; naming it here is
// what links it - tests/CMakeLists.txt) and the Link tests' allocationsDuring() helper over it.
#include "AllocationProbe.h"
#include "LinkRealtimeProbe.h"

using namespace lmms;
using link::PhaseAction;
using link::PhaseLock;
using link::PhaseLockInput;

namespace
{

PhaseLockInput at(double linkBeat, double zeneBeat, bool started = false)
{
	PhaseLockInput in;
	in.linkBeat = linkBeat;
	in.zeneBeat = zeneBeat;
	in.quantum = 4.0;
	in.periodBeats = 0.0116;   // 256 frames at 44.1 kHz and 120 BPM
	in.started = started;
	return in;
}

/*! The follower's test seam handles for the lifetime and commit tests: one period
 *  is parked inside the follower, holding its session, until the control thread's
 *  own wait loop - attach()'s, or the application-commit claim's - or, without
 *  that wait, the test itself lets it go. Everything is a flag the two threads set
 *  and read, so the order of events is the test's, not the scheduler's: no sleeps
 *  and no clock. */
struct AttachGate
{
	std::atomic<bool> inPeriod{false};       //!< a period is holding the session
	std::atomic<bool> release{false};        //!< the parked period may finish
	std::atomic<bool> releasedByAttach{false}; //!< attach()'s wait loop released it

	//! Audio thread, once attach() has published the replacement: park, then go on.
	void parkInPeriod()
	{
		inPeriod.store(true, std::memory_order_release);
		while (!release.load(std::memory_order_acquire)) { std::this_thread::yield(); }
		inPeriod.store(false, std::memory_order_release);
	}

	//! Control thread, inside attach()'s wait loop: let the parked period finish.
	void releaseFromAttachWait()
	{
		releasedByAttach.store(true, std::memory_order_release);
		release.store(true, std::memory_order_release);
	}

	//! Control thread: wait until the period is parked (it sets the flag itself).
	void waitForPeriod()
	{
		while (!inPeriod.load(std::memory_order_acquire)) { std::this_thread::yield(); }
	}
};

void parkInPeriod(void* context) { static_cast<AttachGate*>(context)->parkInPeriod(); }
void releaseFromAttachWait(void* context) { static_cast<AttachGate*>(context)->releaseFromAttachWait(); }

//! The global tempo every test below starts from, the tempo its single-event
//! tempo map carries, and the tempo of the session it joins: three different
//! rates, so the frame/tick scalar says which of them a block ran at.
constexpr int kGlobalTempo = 120;
constexpr int kMappedTempo = 90;
constexpr int kSessionTempo = 150;

//! Engine::updateFramesPerTick() / updateFramesPerTickForTempo()'s expression,
//! transcribed here (TempoMapTest compares the engine against the same one) so
//! the expected rates are not produced by the code under test.
float framesPerTickFor(sample_rate_t sampleRate, int bpm)
{
	return sampleRate * 60.0f * 4 / DefaultTicksPerBar / bpm;
}

//! Install \a bpm as the song's ONLY tempo-map event, at tick 0, and switch the
//! map on: the tempo is \a bpm at every tick from the start on.
bool installTempoMap(Song* song, int bpm)
{
	if (!song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; })) { return false; }
	TempoMapEvent event;
	event.tick = 0;
	event.hasTempo = true;
	event.tempo = bpm;
	if (!song->tempoMap().edit([&event](TempoMap& map) { return map.addEvent(event); })) { return false; }
	return song->tempoMap().edit([](TempoMap& map) { map.setActive(true); return true; });
}

bool clearTempoMap(Song* song)
{
	return song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
}

//! The frame/tick rate each period of one sync session captured, in order.
struct ReleaseRates
{
	float before = 0.0f;   //!< playing on the engine's own sources
	float engaged = 0.0f;  //!< the period the session's rate won
	float released = 0.0f; //!< the period that released the session
	float settled = 0.0f;  //!< the period after it
};

/*! Play four periods through Song::processNextBuffer() - the engine's own call,
 *  not the follower's - and answer the frame/tick rate each of them captured:
 *  with only the engine's own sources in force, with the session engaged, in the
 *  block that releases it, and in the block after that.
 *
 *  Each rate is read straight after the period that captured it. A period takes
 *  its rate ONCE, right after the Link follower has had its say, and nothing
 *  later in the period writes it (src/core/Song.cpp: `framesPerTick`), so the
 *  scalar the period leaves behind IS the rate it rendered at. */
ReleaseRates fourPeriodsAroundRelease(Song* song, AbletonLinkSession& session)
{
	LinkAudioFollower& follower = LinkAudioFollower::instance();
	ReleaseRates rates;
	follower.attach(&session);
	follower.setQuantum(4.0);
	follower.setStartStopSync(false);
	// A known starting scalar: the engine's own tempo expression (what the tempo
	// dial leaves), not whatever the previous test stopped at.
	Engine::updateFramesPerTick();
	song->setPlayPos(0);
	song->playSong();
	song->processNextBuffer();
	rates.before = Engine::framesPerTick();
	follower.setEngaged(true);
	song->processNextBuffer();
	rates.engaged = Engine::framesPerTick();
	follower.setEngaged(false);
	song->processNextBuffer();
	rates.released = Engine::framesPerTick();
	song->processNextBuffer();
	rates.settled = Engine::framesPerTick();
	follower.attach(nullptr);
	song->stop();
	return rates;
}

} // namespace

class LinkPhaseLockTest : public QObject
{
	Q_OBJECT
private slots:
	void phaseHelpers()
	{
		QVERIFY(std::fabs(PhaseLock::signedDistance(3.9, 0.1, 4.0) + 0.2) < 1e-12);
		QVERIFY(std::fabs(PhaseLock::signedDistance(0.1, 3.9, 4.0) - 0.2) < 1e-12);
		QCOMPARE(PhaseLock::nextPhaseMatch(5.0, 1.0, 4.0), 5.0);
		QCOMPARE(PhaseLock::nextPhaseMatch(5.5, 1.0, 4.0), 9.0);
		QCOMPARE(PhaseLock::nextPhaseMatch(-1.0, 2.0, 4.0), 2.0);
	}

	/*! The interval include/LinkPhaseLock.h states is (-period/2, period/2], so an
	 *  exact half-period distance belongs to the POSITIVE boundary: with a period
	 *  of 4 both +2 and -2 wrap to +2. floor(x + 0.5) returned -2 for both, and
	 *  the Ableton report built from it (AbletonLinkBridge.cpp:275, surfaced as
	 *  the link status's phase_error_beats) then said "2 beats behind" where the
	 *  session is 2 beats ahead. LinkSyncEngine::signedPhaseDifference
	 *  (src/core/LinkSync.cpp:104), the zene-link-style report's helper, already
	 *  returns the positive boundary for the same tie. */
	void exactHalfPeriodDistancesUseThePositiveBoundary()
	{
		QCOMPARE(PhaseLock::signedDistance(2.0, 0.0, 4.0), 2.0);    // +period/2 is inside
		QCOMPARE(PhaseLock::signedDistance(-2.0, 0.0, 4.0), 2.0);   // -period/2 is not
		QCOMPARE(PhaseLock::signedDistance(6.0, 0.0, 4.0), 2.0);    // one period up
		QCOMPARE(PhaseLock::signedDistance(1.0, -1.0, 4.0), 2.0);   // the tie inside the range
		QCOMPARE(PhaseLock::signedDistance(1.0, 0.0, 2.0), 1.0);    // any period, not just 4
		QCOMPARE(PhaseLock::signedDistance(-1.0, 0.0, 2.0), 1.0);
	}

	//! Either side of the tie keeps its own sign, and a period that cannot be a
	//! period is passed through: the tie convention must not move the distances
	//! the helpers already returned.
	void distancesEitherSideOfTheTieAreUnchanged()
	{
		QCOMPARE(PhaseLock::signedDistance(1.5, 0.0, 4.0), 1.5);
		QCOMPARE(PhaseLock::signedDistance(-1.5, 0.0, 4.0), -1.5);
		QCOMPARE(PhaseLock::signedDistance(2.5, 0.0, 4.0), -1.5);
		QCOMPARE(PhaseLock::signedDistance(3.0, 1.0, 0.0), 2.0);
		QCOMPARE(PhaseLock::signedDistance(3.0, 1.0, -4.0), 2.0);
	}

	//! Started on its own at bar 1 while the session is 1.5 beats into its bar:
	//! hold until the session reaches its next bar line, then play from there.
	void aLocalStartCountsInToTheSessionsPhase()
	{
		PhaseLock lock;
		auto out = lock.step(at(1.5, 0.0, true));
		QCOMPARE(out.action, PhaseAction::Hold);
		QCOMPARE(lock.offset(), -4.0);
		QCOMPARE(out.targetBeat, -2.5);
		out = lock.step(at(3.99, 0.0));
		QCOMPARE(out.action, PhaseAction::Hold);
		out = lock.step(at(4.0, 0.0));
		QCOMPARE(out.action, PhaseAction::Nudge);
		QVERIFY(lock.locked());
		QCOMPARE(out.moveBeats, 0.0);
	}

	//! Started because a session that began at its beat 8 is playing (start/stop
	//! sync), half a beat late: catch up in one jump, phase-aligned.
	void joiningARunningSessionCatchesUp()
	{
		PhaseLock lock;
		PhaseLockInput in = at(8.5, 0.0, true);
		in.joinRunning = true;
		in.sessionStartBeat = 8.0;
		const auto out = lock.step(in);
		QCOMPARE(out.action, PhaseAction::Jump);
		QCOMPARE(out.targetBeat, 0.5);
		QCOMPARE(out.moveBeats, 0.5);
	}

	/*! Joining a session that is already playing NEVER counts in, wherever the
	 *  play head is: the join picks the quantum-aligned offset
	 *  (include/LinkPhaseLock.h), so the count-in Hold is the local start's and
	 *  nobody else's. A play head at 9.5 joining a session reading 8.5 (started
	 *  at its beat 8) catches up in one jump to 8.5 - it is not held for a beat
	 *  until the session reaches 9.5. The next period must not fall into the
	 *  Hold either, or the count-in has only moved one period later. */
	void joiningARunningSessionDoesNotCountIn()
	{
		// The same numbers as a LOCAL start: that one still counts in.
		PhaseLock local;
		QCOMPARE(local.step(at(8.5, 9.5, true)).action, PhaseAction::Hold);

		PhaseLock lock;
		PhaseLockInput in = at(8.5, 9.5, true);
		in.joinRunning = true;
		in.sessionStartBeat = 8.0;
		const auto out = lock.step(in);
		QCOMPARE(out.action, PhaseAction::Jump);
		QCOMPARE(out.targetBeat, 8.5);
		QCOMPARE(out.moveBeats, -1.0);
		QVERIFY(lock.locked());

		const auto next = lock.step(at(8.51, 8.51));
		QCOMPARE(next.action, PhaseAction::Nudge);
	}

	/*! The same join with the play head BEHIND the session's beat (1.0 against
	 *  8.5, session started at its beat 8): also one jump, to 0.5, the aligned
	 *  position nearest the play head - not a Hold that waits for the session to
	 *  reach 1.0. */
	void joiningBehindTheSessionBeatDoesNotCountIn()
	{
		PhaseLock lock;
		PhaseLockInput in = at(8.5, 1.0, true);
		in.joinRunning = true;
		in.sessionStartBeat = 8.0;
		const auto out = lock.step(in);
		QCOMPARE(out.action, PhaseAction::Jump);
		QCOMPARE(out.targetBeat, 0.5);
		QCOMPARE(out.moveBeats, -0.5);
	}

	//! Locked: a small error is corrected by at most 5 % of one period.
	void aLockedHeadIsNudgedWithinTheBound()
	{
		PhaseLock lock;
		lock.step(at(0.0, 0.0, true));
		QVERIFY(lock.locked());
		const auto ahead = lock.step(at(1.01, 1.0));
		QCOMPARE(ahead.action, PhaseAction::Nudge);
		QVERIFY(std::fabs(ahead.errorBeats - 0.01) < 1e-12);
		QVERIFY(std::fabs(ahead.moveBeats - PhaseLock::MaxNudgeFraction * 0.0116) < 1e-12);
		const auto behind = lock.step(at(2.0, 2.0001));
		QVERIFY(std::fabs(behind.moveBeats + 0.0001) < 1e-12);
	}

	//! A seek to beat 16.3 while the session reads beat 3: re-lock to the
	//! phase-aligned position nearest the seek (15.0), not back to where it was.
	void aSeekReLocksToTheNearestAlignedPosition()
	{
		PhaseLock lock;
		lock.step(at(0.0, 0.0, true));
		const auto out = lock.step(at(3.0, 16.3));
		QCOMPARE(out.action, PhaseAction::Jump);
		QCOMPARE(out.targetBeat, 15.0);
		QCOMPARE(out.moveBeats, -1.3);
		QCOMPARE(lock.offset(), 12.0);
	}

	/*! At the start of the timeline the phase-aligned position nearest the play
	 *  head can be before beat 0, where the play head cannot go. Jumping to the
	 *  next aligned position would move almost a whole quantum, so the lock
	 *  counts in at the play head instead: it holds until the session's phase
	 *  reaches it (at most half a quantum), then locks. quantum 4, session at 3,
	 *  play head at 0: the nearest aligned target is -1, not 3. */
	void aReLockAtTheTimelineStartHoldsInsteadOfSkippingAQuantum()
	{
		PhaseLock lock;
		const auto first = lock.step(at(3.0, 0.0));   // sync on while playing, at beat 0
		QCOMPARE(first.action, PhaseAction::Hold);
		QCOMPARE(first.targetBeat, -1.0);
		QCOMPARE(first.moveBeats, 0.0);
		QVERIFY(!lock.locked());

		// Still held while the session's phase is behind the play head.
		const auto mid = lock.step(at(3.5, 0.0));
		QCOMPARE(mid.action, PhaseAction::Hold);
		QCOMPARE(mid.moveBeats, 0.0);

		// The session's phase reaches the play head: lock and play from beat 0.
		const auto released = lock.step(at(4.0, 0.0));
		QCOMPARE(released.action, PhaseAction::Nudge);
		QCOMPARE(released.moveBeats, 0.0);
		QVERIFY(lock.locked());
	}

	//! Sync switched on while the song plays at beat 5 and the session reads
	//! 2.25: no count-in - re-lock in place to 6.25 (phase 2.25, 1.25 away).
	void switchedOnWhilePlayingReLocksInPlace()
	{
		PhaseLock lock;
		const auto out = lock.step(at(2.25, 5.0, false));
		QCOMPARE(out.action, PhaseAction::Jump);
		QCOMPARE(out.targetBeat, 6.25);
	}

	/*! A re-lock target past the last tick the timeline can hold. A Link beat is a
	 *  double whose magnitude is local to the peer (ableton::Link::SessionState
	 *  beatAtTime), and the play head is reachable near the top of the tick type:
	 *  `transport.seek` accepts up to 0x7fffffff (src/core/ControlCommandsTransport.cpp:217).
	 *  The re-lock then asks for a phase-aligned target up to half a quantum past
	 *  the play head (PhaseLock::relock), and the conversion must hold the play
	 *  head to the last tick instead of wrapping the cast to a negative one. */
	void aReLockPastTheLastTickStaysOnTheTimeline()
	{
		constexpr double framesPerTick = 1000.0;
		constexpr tick_t LastTick = std::numeric_limits<tick_t>::max();
		const double lastBeat = static_cast<double>(LastTick) / 48.0;   // 48 ticks to the beat
		for (const double beats : {lastBeat + 1.0, lastBeat + 1000.0, 1e9, 1e12})
		{
			const link::PlayHead head = link::playHeadForBeat(beats, framesPerTick);
			QVERIFY2(head.ticks >= 0,
				qPrintable(QStringLiteral("beat %1 wrapped the play head to tick %2")
					.arg(beats).arg(head.ticks)));
			QCOMPARE(head.ticks, LastTick);
			QCOMPARE(head.frameOffset, 0.0f);
		}
	}

	//! Inside the tick range the conversion is exact (and a target before the
	//! session's start still lands on the first tick): the clamp above changes
	//! nothing a re-lock can ask for normally.
	void reLockPositionsInsideTheTickRangeAreUnchanged()
	{
		// 0.03125 beat is 1.5 ticks exactly: one whole tick, half a tick of frames.
		const link::PlayHead head = link::playHeadForBeat(0.03125, 1000.0);
		QCOMPARE(head.ticks, 1);
		QCOMPARE(head.frameOffset, 500.0f);
		const link::PlayHead first = link::playHeadForBeat(-3.0, 1000.0);
		QCOMPARE(first.ticks, 0);
		QCOMPARE(first.frameOffset, 0.0f);
	}

	//! The audio-thread follower, through the function Song::processNextBuffer()
	//! calls, allocates nothing over 64 periods that exercise every branch.
	void theFollowerPeriodDoesNotAllocate()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		AbletonLinkSession session(120.0);
		LinkAudioFollower& follower = LinkAudioFollower::instance();
		follower.attach(&session);
		follower.setQuantum(4.0);
		follower.setStartStopSync(true);
		follower.setEngaged(true);
		followLinkSession(*song, false);   // the first engaged period
		song->playSong();
		follower.noteTransportEdge();

		LinkFollowerReading before = follower.reading();
		// Only the follower's own call is counted: the UI-side request and the
		// seek below stand in for other threads and are made outside the count.
		std::uint64_t allocations = 0;
		for (int period = 0; period < 64; ++period)
		{
			if (period == 10) { follower.requestTempo(133.0); }
			if (period == 30) { song->getTimeline().setTicks(48 * 64, false); }
			allocations += lmms::test::link::allocationsDuring([&] { followLinkSession(*song, true); });
		}
		const LinkFollowerReading after = follower.reading();
		qInfo("allocations=%llu over 64 periods; periods %llu, holds %llu, jumps %llu",
			static_cast<unsigned long long>(allocations),
			static_cast<unsigned long long>(after.periods - before.periods),
			static_cast<unsigned long long>(after.holds - before.holds),
			static_cast<unsigned long long>(after.jumps - before.jumps));

		follower.setEngaged(false);
		followLinkSession(*song, false);
		follower.attach(nullptr);
		song->stop();
		Engine::destroy();
		QCOMPARE(after.periods - before.periods, std::uint64_t{64});
		QVERIFY2(after.jumps > before.jumps, "no re-lock jump ran - the claim would not cover it");
		QCOMPARE(allocations, std::uint64_t{0});
	}

	/*! attach() of a DIFFERENT session returns only once no period is using the
	 *  session it replaces (include/LinkAudioFollower.h: the caller may destroy
	 *  the previous session the moment attach() returns). A period that loaded the
	 *  old pointer before the store is still inside that session; returning early
	 *  lets the caller free a session the audio thread is dereferencing.
	 *
	 *  The seam parks one period inside the follower, holding `first`, and only
	 *  attach()'s own wait loop releases it - so a follower that does not wait
	 *  leaves the period parked and attach() is seen returning into a live period,
	 *  with no clock and no sleep deciding the outcome. */
	void replacingASessionWaitsForThePeriodUsingIt()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		AbletonLinkSession first(120.0);
		AbletonLinkSession second(120.0);
		LinkAudioFollower& follower = LinkAudioFollower::instance();
		follower.attach(&first);
		follower.setQuantum(4.0);
		follower.setStartStopSync(false);
		follower.setEngaged(true);

		AttachGate gate;
		LinkFollowerSeam seam;
		seam.context = &gate;
		seam.inPeriod = &parkInPeriod;
		seam.attachWait = &releaseFromAttachWait;
		follower.setTestSeam(&seam);

		// One period, on a thread of its own, parked by the seam while it holds
		// `first` - the state the audio thread is in when a session is replaced.
		std::thread period([&] { followLinkSession(*song, true); });
		gate.waitForPeriod();

		follower.attach(&second);   // the call under test
		const bool periodStillRunning = gate.inPeriod.load(std::memory_order_acquire);
		const bool releasedByAttach = gate.releasedByAttach.load(std::memory_order_acquire);
		// A follower that did not wait leaves the period parked; let it go so the
		// thread joins and the failure is reported instead of a hung test.
		gate.release.store(true, std::memory_order_release);
		period.join();

		follower.setTestSeam(nullptr);
		follower.setEngaged(false);
		follower.attach(nullptr);
		song->stop();
		Engine::destroy();

		QVERIFY2(!periodStillRunning,
			"attach(&second) returned while the audio thread was still inside the session it replaced");
		QVERIFY2(releasedByAttach, "attach(&second) returned without waiting for the period using the old session");
	}

	/*! Publishing the SAME session again replaces nothing, so it must not stall the
	 *  caller for a period: the wait is for a session that is replaced or
	 *  withdrawn, not for work in flight. (Unchanged behaviour - this one holds
	 *  before the fix too, and guards the wait from spreading to a re-attach.) */
	void attachingTheSameSessionAgainDoesNotWait()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		AbletonLinkSession session(120.0);
		LinkAudioFollower& follower = LinkAudioFollower::instance();
		follower.attach(&session);
		follower.setQuantum(4.0);
		follower.setStartStopSync(false);
		follower.setEngaged(true);

		AttachGate gate;
		LinkFollowerSeam seam;
		seam.context = &gate;
		seam.inPeriod = &parkInPeriod;
		seam.attachWait = &releaseFromAttachWait;
		follower.setTestSeam(&seam);

		std::thread period([&] { followLinkSession(*song, true); });
		gate.waitForPeriod();

		follower.attach(&session);   // the same pointer: nothing is replaced
		const bool periodStillRunning = gate.inPeriod.load(std::memory_order_acquire);
		const bool enteredTheWait = gate.releasedByAttach.load(std::memory_order_acquire);
		gate.release.store(true, std::memory_order_release);
		period.join();

		follower.setTestSeam(nullptr);
		follower.setEngaged(false);
		follower.attach(nullptr);
		song->stop();
		Engine::destroy();

		QVERIFY2(periodStillRunning, "a re-attach of the same session waited for the period in flight");
		QVERIFY2(!enteredTheWait, "a re-attach of the same session entered attach()'s wait loop");
	}

	/*! A local tempo change committed from the application thread must not land
	 *  in the session while a period is inside it. `audioRunning()` is a reading
	 *  of the last period, not a lock (Link.hpp: an application thread may modify
	 *  the session only while the audio thread is not running, and committing from
	 *  both "will potentially lead to unexpected behavior"), so the bridge takes
	 *  the follower's application-commit claim, which waits for the period in
	 *  flight before it calls appSetTempo().
	 *
	 *  The seam parks one period inside the follower holding the session - the
	 *  audio thread starting while no period has reported yet, so audioRunning()
	 *  reads "not running" - and only the claim's wait loop releases it. A bridge
	 *  that commits on the strength of audioRunning() alone returns into the live
	 *  period and the first assertion fails; no clock and no sleep decide this. */
	void anApplicationTempoCommitWaitsForThePeriodInFlight()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		bool periodStillRunning = true;
		bool enteredTheWait = false;
		{
			AbletonLinkBridge bridge;   // publishes its session to the follower
			LinkAudioFollower& follower = LinkAudioFollower::instance();
			follower.setQuantum(4.0);
			follower.setStartStopSync(false);
			follower.setEngaged(true);

			AttachGate gate;
			LinkFollowerSeam seam;
			seam.context = &gate;
			seam.inPeriod = &parkInPeriod;
			seam.attachWait = &releaseFromAttachWait;
			follower.setTestSeam(&seam);

			std::thread period([&] { followLinkSession(*song, true); });
			gate.waitForPeriod();

			bridge.declareTempo(133.5);   // the call under test
			periodStillRunning = gate.inPeriod.load(std::memory_order_acquire);
			enteredTheWait = gate.releasedByAttach.load(std::memory_order_acquire);
			// A bridge that did not coordinate leaves the period parked; let it go
			// so the thread joins and the failure is reported instead of a hang.
			gate.release.store(true, std::memory_order_release);
			period.join();

			follower.setTestSeam(nullptr);
			follower.setEngaged(false);
			song->stop();
		}
		Engine::destroy();

		QVERIFY2(!periodStillRunning,
			"declareTempo() committed to the session from the application thread while the audio thread was inside it");
		QVERIFY2(enteredTheWait, "declareTempo() did not wait for the period using the session");
	}

	/*! With no audio thread running there is nothing to coordinate with: the
	 *  application-thread commit must reach the session at once, and at the exact
	 *  tempo declared - the case the finding names (Link in use while the audio
	 *  device is stopped). The claim must not turn that into a mailbox request
	 *  that only a period would ever deliver. */
	void anApplicationTempoCommitLandsWhileNoPeriodRuns()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		double sessionTempo = 0.0;
		int engineTempo = 0;
		{
			AbletonLinkBridge bridge;
			bridge.declareTempo(133.5);
			link::LinkSessionReport report;
			bridge.fill(report);
			sessionTempo = report.sessionTempo;
			engineTempo = song->getTempo();
			song->stop();
		}
		Engine::destroy();

		// Link's session tempo comes back quantized to whole microseconds per beat
		// (AbletonLinkBridge.cpp, sameSessionTempo): 133.5 is off by at most
		// 133.5^2 * 0.5 / 60e6 = 0.00015 BPM, far inside this bound.
		QVERIFY2(std::fabs(sessionTempo - 133.5) < 0.01,
			qPrintable(QStringLiteral("the session tempo is %1, not the 133.5 declared")
				.arg(sessionTempo, 0, 'f', 4)));
		QCOMPARE(engineTempo, 134);
	}

	/*! The other side of the claim: while the application thread holds it, a period
	 *  does not wait for the control thread (it never may) and does not touch the
	 *  session either - it leaves the rate and play head of the last period where
	 *  they are and moves no follower state, so the period that follows the commit
	 *  carries on instead of re-locking. The period runs on its own thread and is
	 *  joined, so there is no clock and no scheduler decision in the outcome. */
	void anApplicationCommitKeepsTheNextPeriodOutOfTheSession()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		AbletonLinkSession session(120.0);
		LinkAudioFollower& follower = LinkAudioFollower::instance();
		follower.attach(&session);
		follower.setQuantum(4.0);
		follower.setStartStopSync(false);
		follower.setEngaged(true);
		followLinkSession(*song, false);   // one ordinary engaged period

		const LinkFollowerReading before = follower.reading();
		follower.beginAppCommit();
		std::thread period([&] { followLinkSession(*song, true); });
		period.join();
		const LinkFollowerReading claimed = follower.reading();
		follower.endAppCommit();
		followLinkSession(*song, false);
		const LinkFollowerReading after = follower.reading();

		follower.setEngaged(false);
		follower.attach(nullptr);
		song->stop();
		Engine::destroy();

		QCOMPARE(claimed.periods, before.periods);
		QCOMPARE(claimed.lastHostTimeUs, before.lastHostTimeUs);
		QVERIFY2(claimed.engaged, "the claim disengaged Link instead of skipping the session for one period");
		QCOMPARE(after.periods, before.periods + 1);
	}

	/*! Releasing Link sync runs the RELEASE BLOCK at the tempo map's tempo
	 *  (docs/LINK-SYNC.md section 5 item 4: the session tempo wins the frame/tick
	 *  rate while a session plays, and the map takes over again when sync is
	 *  switched off). The follower's release handed the block the ENGINE'S own
	 *  tempo - the global model's - and with a map in force that is only the tempo
	 *  of the region BEFORE the map's first event (docs/TEMPO-MAP.md section 4), so
	 *  that one block ran at the wrong rate and the map corrected it a block later.
	 *
	 *  The four rates are the four periods, in order: the map's own, the session's
	 *  (the session wins while it is engaged), the release block - again the map's,
	 *  in that very block - and the block after it, which must not move again. */
	void releasingSyncRunsTheReleaseBlockAtTheTempoMapsTempo()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		const sample_rate_t rate = Engine::audioEngine()->outputSampleRate();
		bool installed = false;
		ReleaseRates rates;
		{
			song->stop();
			song->setTempo(kGlobalTempo);
			installed = installTempoMap(song, kMappedTempo);
			AbletonLinkSession session(kSessionTempo);
			rates = fourPeriodsAroundRelease(song, session);
			clearTempoMap(song);
			song->stop();
		}
		Engine::destroy();

		QVERIFY2(installed, "the test could not install its tempo map - the claim below would not be measured");
		QCOMPARE(rates.before, framesPerTickFor(rate, kMappedTempo));
		QCOMPARE(rates.engaged, framesPerTickFor(rate, kSessionTempo));
		QVERIFY2(rates.released == framesPerTickFor(rate, kMappedTempo),
			qPrintable(QStringLiteral("the release block ran at %1 frames/tick; the tempo map's %2 BPM is %3")
				.arg(rates.released).arg(kMappedTempo).arg(framesPerTickFor(rate, kMappedTempo))));
		QCOMPARE(rates.settled, framesPerTickFor(rate, kMappedTempo));
	}

	/*! The other side of that release, which the fix must leave alone: with NO
	 *  tempo map in force the release block still gets the engine's own tempo back
	 *  - the global model's, the scalar the tempo dial writes - on that block and
	 *  not a block later. */
	void releasingSyncWithoutATempoMapRestoresTheEnginesOwnTempo()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		const sample_rate_t rate = Engine::audioEngine()->outputSampleRate();
		bool cleared = false;
		ReleaseRates rates;
		{
			song->stop();
			song->setTempo(kGlobalTempo);
			cleared = clearTempoMap(song);
			AbletonLinkSession session(kSessionTempo);
			rates = fourPeriodsAroundRelease(song, session);
			song->stop();
		}
		Engine::destroy();

		QVERIFY2(cleared, "the test could not clear the tempo map - the claim below would not be measured");
		QCOMPARE(rates.before, framesPerTickFor(rate, kGlobalTempo));
		QCOMPARE(rates.engaged, framesPerTickFor(rate, kSessionTempo));
		QVERIFY2(rates.released == framesPerTickFor(rate, kGlobalTempo),
			qPrintable(QStringLiteral("the release block ran at %1 frames/tick; the engine's own %2 BPM is %3")
				.arg(rates.released).arg(kGlobalTempo).arg(framesPerTickFor(rate, kGlobalTempo))));
		QCOMPARE(rates.settled, framesPerTickFor(rate, kGlobalTempo));
	}
};

QTEST_GUILESS_MAIN(LinkPhaseLockTest)
#include "LinkPhaseLockTest.moc"
