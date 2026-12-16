/*
 * SessionArrangementRecordTest.cpp - Arrangement Record's ring, and the
 *                                     engine-driven behaviour that feeds it
 *                                     (task #641, the #596 engine half).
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

//! WHAT THIS FILE PROVES. Arrangement Record is a performance tap: the audio
//! thread pushes one event per launch and per stop into a bounded ring
//! (include/SessionArrangementRecorder.h) and the model thread lands it. So this
//! file drives the ring directly (arming, the bounded drop, the NON-destructive
//! snapshot a land pass decides on, disarm-keeps-the-performance) and then
//! drives the SCHEDULER period by period to produce the events:
//!
//!   * the #596 acceptance in miniature - one launch request, then nothing but
//!     the clock, with the armed cell's `next` chain walking its column across
//!     four clips and one stop/start pair recorded per move;
//!   * a `stop` chain ending the cell, with its pair closed on the grid line;
//!   * a REFUSED action (a jump outside the grid) firing once per action time
//!     rather than once per audio period - the rule that keeps a chain which can
//!     do nothing from spinning on the audio path;
//!   * a reset recording the stop of every slot it ends, which is the engine
//!     half of session.back_to_arrangement and what leaves a land pass with
//!     nothing open to refuse.
//!
//! The pure Follow Action decisions are proven beside this file, in
//! tests/src/core/SessionFollowTest.cpp - the split is the file-length
//! ratchet's (these two were one file and measured 667 lines).

#include <QtTest>

#include <atomic>
#include <concepts>
#include <cstdint>
#include <thread>

#include "SessionArrangementRecorder.h"
#include "SessionFollow.h"
#include "SessionScheduler.h"

using namespace lmms;

namespace
{

constexpr tick_t kTicksPerBar = 192;
constexpr tick_t kTickStep = 4;
constexpr f_cnt_t kFramesPerPeriod = 16;
constexpr float kFramesPerTick = 4.0f;
constexpr int kSceneCount = 4;
constexpr std::size_t kCapacity = SessionArrangementRecorder::Capacity;

// The two ends of the deterministic in-flight handshake test. The producer
// parks INSIDE the write, after it has passed the armed gate; the consumer's
// wait hook releases it. Flags, not timers: the test never sleeps.
std::atomic<bool> g_producerParked{ false };
std::atomic<bool> g_releaseProducer{ false };
std::atomic<bool> g_consumerWaited{ false };

void parkProducerAtTheWriteBoundary()
{
	g_producerParked.store( true, std::memory_order_release );
	while( !g_releaseProducer.load( std::memory_order_acquire ) )
	{
		std::this_thread::yield();
	}
}

void releaseTheParkedProducer()
{
	g_consumerWaited.store( true, std::memory_order_release );
	g_releaseProducer.store( true, std::memory_order_release );
}

SessionClockContext clock(tick_t ticks)
{
	SessionClockContext ctx;
	ctx.positionTicks = ticks;
	ctx.ticksPerBar = kTicksPerBar;
	ctx.framesPerTick = kFramesPerTick;
	ctx.transportRunning = true;
	return ctx;
}

FollowAction action(FollowAction::Type type, double chance, bool linked, double timeBars,
	int jumpTo)
{
	FollowAction out;
	out.type = type;
	out.chance = chance;
	out.linked = linked;
	out.timeBars = timeBars;
	out.jumpTo = jumpTo;
	return out;
}

//! A one-entry chain, which is the plain "always this" action.
FollowPlan single(const FollowAction& entry, int sceneCount)
{
	FollowPlan plan;
	plan.enabled = true;
	plan.count = 1;
	plan.entries[0] = entry;
	plan.sceneCount = sceneCount;
	return plan;
}

//! Drives the scheduler one period at a time from `from` to `to` inclusive.
void drive(SessionScheduler& scheduler, SessionClockContext& ctx, tick_t from, tick_t to)
{
	for (tick_t position = from; position <= to; position += kTickStep)
	{
		ctx.positionTicks = position;
		scheduler.processAudio(ctx, kFramesPerPeriod);
	}
}

//! Cluster new-p14-294: the recorder states, as a compile-time fact, that every
//! atomic push() touches on the audio thread is lock-free. False when it makes
//! no such promise, so the test below fails instead of failing to compile.
template<typename Recorder>
constexpr bool declaresLockFreeAudioPath()
{
	if constexpr (requires { { Recorder::audioPathIsLockFree() } -> std::same_as<bool>; })
	{
		return Recorder::audioPathIsLockFree();
	}
	return false;
}

} // namespace

class SessionArrangementRecordTest : public QObject
{
	Q_OBJECT

private slots:
	//! Cluster new-p14-294: push() runs on the audio thread and bumps 64-bit
	//! counters; a target where those atomics are not lock-free would take a
	//! hidden lock there. The recorder must promise lock-freedom at compile time.
	void recorderAudioPathIsLockFree()
	{
		QVERIFY2(declaresLockFreeAudioPath<SessionArrangementRecorder>(),
			"SessionArrangementRecorder makes no compile-time lock-free promise for push()'s atomics");
	}

	//! Nothing is recorded while the tap is disarmed, and a FULL ring drops and
	//! counts rather than growing.
	void recorderRequiresArmingAndDropsWhenFull()
	{
		SessionArrangementRecorder recorder;
		QVERIFY(!recorder.armed());
		QVERIFY(!recorder.recordStart(0, 0, 0));
		QCOMPARE(recorder.recorded(), std::uint64_t(0));
		QCOMPARE(recorder.dropped(), std::uint64_t(0));
		QCOMPARE(recorder.pending(), std::size_t(0));

		recorder.setArmed(true);
		QVERIFY(recorder.armed());
		for (std::size_t i = 0; i < kCapacity; ++i)
		{
			QVERIFY2(recorder.recordStart(0, 0, static_cast<tick_t>(i)), "the ring refused a slot");
		}
		QCOMPARE(recorder.recorded(), static_cast<std::uint64_t>(kCapacity));
		// The ring is bounded: one more event is DROPPED and counted, never
		// grown into.
		QVERIFY(!recorder.recordStart(0, 0, 999));
		QCOMPARE(recorder.dropped(), std::uint64_t(1));
		QCOMPARE(recorder.recorded(), static_cast<std::uint64_t>(kCapacity));
	}

	//! The ring must hold ONE WHOLE worst-case performance: every slot the
	//! scheduler can run at once, started and then stopped. A capacity below
	//! 2 * MaxActiveSlots lets the starts fill the ring, so every later stop is
	//! DROPPED - and a land pass that sees the unmatched starts refuses and
	//! consumes nothing, which leaves the performance permanently unlandable
	//! (disarm and reset do not clear the ring).
	void recorderCapacityCoversAWorstCasePerformance()
	{
		SessionArrangementRecorder recorder;
		recorder.setArmed(true);
		QVERIFY(SessionArrangementRecorder::Capacity >= 2 * SessionScheduler::MaxActiveSlots);

		for (std::size_t i = 0; i < SessionScheduler::MaxActiveSlots; ++i)
		{
			QVERIFY2(recorder.recordStart(0, 0, static_cast<tick_t>(i)),
				"the ring refused a launch the scheduler can actually run");
		}
		for (std::size_t i = 0; i < SessionScheduler::MaxActiveSlots; ++i)
		{
			// The stop that closes an already-recorded start. Losing one here
			// is what strands the performance.
			QVERIFY2(recorder.recordStop(0, 0, static_cast<tick_t>(i + 1)),
				"a stop was dropped, leaving its start open forever");
		}
		QCOMPARE(recorder.dropped(), std::uint64_t(0));
		QCOMPARE(recorder.pending(), 2 * SessionScheduler::MaxActiveSlots);

		SessionArrangementRecorder::Event events[kCapacity];
		const std::size_t count = recorder.snapshot(events, kCapacity);
		QCOMPARE(count, 2 * SessionScheduler::MaxActiveSlots);
		int open = 0;
		for (std::size_t i = 0; i < count; ++i)
		{
			if (events[i].started) { ++open; } else { --open; }
		}
		QCOMPARE(open, 0);
	}

	//! FIFO order, and the snapshot reads without consuming: the pair a land
	//! pass decides on is the pair it then consumes.
	void recorderSnapshotIsNonDestructiveAndOrdered()
	{
		SessionArrangementRecorder recorder;
		recorder.setArmed(true);
		QVERIFY(recorder.recordStart(2, 1, 96));
		QVERIFY(recorder.recordStop(2, 1, 288));
		QVERIFY(recorder.recordStart(0, 0, 288));
		QCOMPARE(recorder.pending(), std::size_t(3));

		SessionArrangementRecorder::Event events[kCapacity];
		const std::size_t seen = recorder.snapshot(events, kCapacity);
		QCOMPARE(seen, std::size_t(3));
		// The snapshot did NOT consume anything.
		QCOMPARE(recorder.pending(), std::size_t(3));
		QVERIFY(events[0].started);
		QCOMPARE(events[0].track, 2);
		QCOMPARE(events[0].scene, 1);
		QCOMPARE(static_cast<int>(events[0].tick), 96);
		QVERIFY(!events[1].started);
		QCOMPARE(static_cast<int>(events[1].tick), 288);
		QVERIFY(events[2].started);
		QCOMPARE(events[2].track, 0);
		QCOMPARE(static_cast<int>(events[2].tick), 288);

		// A bounded snapshot copies the OLDEST events and stops.
		SessionArrangementRecorder::Event two[2];
		QCOMPARE(recorder.snapshot(two, 2), std::size_t(2));
		QCOMPARE(two[0].track, 2);
		QVERIFY(!two[1].started);

		// Consuming is FIFO over the same order the snapshot reported.
		SessionArrangementRecorder::Event popped;
		QVERIFY(recorder.pop(popped));
		QCOMPARE(popped.track, 2);
		QVERIFY(popped.started);
		QVERIFY(recorder.pop(popped));
		QVERIFY(!popped.started);
		QVERIFY(recorder.pop(popped));
		QCOMPARE(popped.track, 0);
		QVERIFY(!recorder.pop(popped));
		QCOMPARE(recorder.pending(), std::size_t(0));
	}

	//! Disarming KEEPS what the ring carries: the performance is landed, not
	//! dropped (session.arrangement_record_arm's contract).
	void recorderDisarmKeepsThePerformance()
	{
		SessionArrangementRecorder recorder;
		recorder.setArmed(true);
		QVERIFY(recorder.recordStart(1, 0, 0));
		QVERIFY(recorder.recordStop(1, 0, 192));
		recorder.setArmed(false);
		QVERIFY(!recorder.armed());
		QCOMPARE(recorder.pending(), std::size_t(2));
		SessionArrangementRecorder::Event event;
		QVERIFY(recorder.pop(event));
		QVERIFY(event.started);
		QCOMPARE(recorder.recorded(), std::uint64_t(2));
		// ...and nothing new is taped while it is disarmed.
		QVERIFY(!recorder.recordStart(1, 1, 192));
		QCOMPARE(recorder.pending(), std::size_t(1));
	}

	//! A disarm that races a REAL in-flight write cannot leave that write behind
	//! the consumer: snapshot() waits the producer out, so the start it already
	//! passed the gate for is IN the snapshot (and the later stop can close it).
	//! Without the wait the snapshot runs before the write publishes, sees an
	//! empty ring, and the start lands without the consumer having seen it.
	void snapshotWaitsForAnInFlightProducerWrite()
	{
		g_producerParked.store( false );
		g_releaseProducer.store( false );
		g_consumerWaited.store( false );

		SessionArrangementRecorder recorder;
		recorder.setArmed( true );
		recorder.setPushBoundaryHookForTest( &parkProducerAtTheWriteBoundary );

		bool recorded = false;
		std::thread producer( [&] { recorded = recorder.recordStart( 0, 0, 96 ); } );
		while( !g_producerParked.load( std::memory_order_acquire ) )
		{
			std::this_thread::yield();
		}

		// The producer is inside push(): it has read armed == true and has not
		// published. The model thread now disarms and snapshots - the exact
		// window the finding names.
		recorder.setArmed( false );
		recorder.setConsumerWaitHookForTest( &releaseTheParkedProducer );
		SessionArrangementRecorder::Event events[kCapacity];
		std::size_t count = 0;
		std::thread consumer( [&] { count = recorder.snapshot( events, kCapacity ); } );
		consumer.join();
		if( !g_consumerWaited.load( std::memory_order_acquire ) )
		{
			// Pre-fix path: the snapshot did not wait. Release the producer so
			// the test fails on the assertion below rather than hanging.
			g_releaseProducer.store( true, std::memory_order_release );
		}
		producer.join();

		recorder.setPushBoundaryHookForTest( nullptr );
		recorder.setConsumerWaitHookForTest( nullptr );

		QVERIFY( g_consumerWaited.load( std::memory_order_acquire ) );
		QVERIFY( recorded );
		QCOMPARE( count, std::size_t( 1 ) );
		QVERIFY( events[0].started );
		QCOMPARE( events[0].track, 0 );
		QCOMPARE( events[0].scene, 0 );
		QCOMPARE( static_cast<int>( events[0].tick ), 96 );
	}

	//! A disarmed tap still tapes the stop that closes a start the ring ALREADY
	//! carries. A start with no stop is what a land pass refuses - and it
	//! refuses without consuming anything - so a disarm that dropped the
	//! closing stop would leave the performance unlandable for good. A stop
	//! that closes nothing is still not taped: a disarmed tap records nothing
	//! NEW, and a start is never taped while disarmed.
	void recorderTapesTheStopThatClosesARecordedStart()
	{
		SessionArrangementRecorder recorder;
		recorder.setArmed( true );
		QVERIFY( recorder.recordStart( 0, 0, 96 ) );
		recorder.setArmed( false );
		// The stop that ends the recorded start is taped even though the tap is
		// disarmed now - the start it closes is already in the ring.
		QVERIFY( recorder.recordStop( 0, 0, 288 ) );
		QCOMPARE( recorder.pending(), std::size_t( 2 ) );
		// A stop that closes NOTHING is not taped.
		QVERIFY( !recorder.recordStop( 1, 1, 288 ) );
		QCOMPARE( recorder.pending(), std::size_t( 2 ) );
		// A START is never taped while disarmed.
		QVERIFY( !recorder.recordStart( 0, 0, 288 ) );
		QCOMPARE( recorder.pending(), std::size_t( 2 ) );

		SessionArrangementRecorder::Event events[kCapacity];
		QCOMPARE( recorder.snapshot( events, kCapacity ), std::size_t( 2 ) );
		QVERIFY( events[0].started );
		QCOMPARE( static_cast<int>( events[0].tick ), 96 );
		QVERIFY( !events[1].started );
		QCOMPARE( static_cast<int>( events[1].tick ), 288 );
	}

	//! The user-visible path from the finding: a cell is playing when the tap is
	//! switched off. Its start is already in the ring; the stop that ends the
	//! cell arrives while disarmed and must still close that start, or every
	//! later land pass refuses the performance forever.
	void aDisarmedTapStillClosesTheStartItRecorded()
	{
		SessionScheduler scheduler;
		scheduler.arrangementRecorder().setArmed( true );
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::None ) );
		SessionClockContext ctx = clock( 0 );
		scheduler.processAudio( ctx, kFramesPerPeriod );
		// The cell is playing: its start is in the ring.
		QCOMPARE( scheduler.arrangementRecorder().pending(), std::size_t( 1 ) );

		// The tap is switched off while the cell is still playing.
		scheduler.arrangementRecorder().setArmed( false );

		// The cell ends after the disarm: the stop that closes the recorded
		// start is taped anyway.
		ctx.positionTicks = kTicksPerBar;
		QVERIFY( scheduler.requestStop( 0, 0, LaunchMode::Trigger, LaunchQuantisation::None ) );
		scheduler.processAudio( ctx, kFramesPerPeriod );

		SessionArrangementRecorder::Event events[kCapacity];
		const std::size_t count = scheduler.arrangementRecorder().snapshot( events, kCapacity );
		QCOMPARE( count, std::size_t( 2 ) );
		QVERIFY( events[0].started );
		QCOMPARE( static_cast<int>( events[0].tick ), 0 );
		QVERIFY( !events[1].started );
		QCOMPARE( static_cast<int>( events[1].tick ), static_cast<int>( kTicksPerBar ) );
		// Nothing is left open: a land pass has nothing to refuse.
		int open = 0;
		for( std::size_t i = 0; i < count; ++i )
		{
			if( events[i].started ) { ++open; } else { --open; }
		}
		QCOMPARE( open, 0 );
	}

	//! THE #596 ACCEPTANCE, in miniature: one launch request, then nothing but
	//! the clock. EVERY cell of the column carries the same `next` chain (which
	//! is the per-CLIP model Live uses and the data layer persists: the chain
	//! belongs to the clip that is playing, so the next clip's own action takes
	//! over when the column moves), and the armed column walks scene 0 -> 1 ->
	//! 2 -> 3 with the ring carrying one stop/start pair per move - which is
	//! what "launches, moves" means in SPEC §4.1.
	void followChainRunsHandsFreeAcrossClips()
	{
		SessionScheduler scheduler;
		scheduler.arrangementRecorder().setArmed(true);

		for (int scene = 0; scene < kSceneCount; ++scene)
		{
			QVERIFY(scheduler.publishSlotContent(0, scene, 7, 0));
			QVERIFY(scheduler.requestFollowPlan(0, scene,
				single(action(FollowAction::Type::Next, 1.0, false, 1.0, 0), kSceneCount)));
		}
		// One launch, and no other request for the rest of the test.
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));

		SessionClockContext ctx = clock(0);
		// Install the plans and start the clip.
		scheduler.processAudio(ctx, kFramesPerPeriod);
		QCOMPARE(scheduler.armedFollowCells(), 4);
		// bits (0 * 8 + 0) .. (0 * 8 + 3)
		QCOMPARE(scheduler.armedFollowCellsMask(), std::uint64_t(0xf));
		QVERIFY(scheduler.trackIsSessionActive(0));

		// Four bars of periods: the chain fires at 192, 384, 576 and 768.
		drive(scheduler, ctx, kTickStep, 4 * kTicksPerBar);
		QCOMPARE(static_cast<int>(scheduler.followFires()), 4);
		QCOMPARE(scheduler.completedLaunches(), std::uint64_t(5)); // the launch + 4 moves
		const std::uint64_t last = scheduler.lastFollowFire();
		QCOMPARE(static_cast<int>(followFireOutcome(last)),
			static_cast<int>(FollowOutcome::SwitchScene));
		QCOMPARE(followFireIndex(last), 0);
		QCOMPARE(followFireTargetScene(last), 0); // 3 -> next wraps to 0
		// The LAST fire's action time is the fourth bar line: a fire reports the
		// tick it was SCHEDULED for, not the period that noticed it.
		QCOMPARE(static_cast<int>(followFireTick(last)), 4 * kTicksPerBar);
		QVERIFY(scheduler.trackIsSessionActive(0));

		// The recorded performance: start(0) stop(0) start(1) stop(1) start(2)
		// stop(2) start(3) stop(3) start(0) - nine events, four closed pairs.
		SessionArrangementRecorder::Event events[kCapacity];
		const std::size_t count = scheduler.arrangementRecorder().snapshot(events, kCapacity);
		QCOMPARE(count, std::size_t(9));
		QVERIFY(events[0].started);
		QCOMPARE(events[0].scene, 0);
		QCOMPARE(static_cast<int>(events[0].tick), 0);
		int stops = 0;
		int startedScenes[4] = {-1, -1, -1, -1};
		int index = 0;
		for (std::size_t i = 0; i < count; ++i)
		{
			if (!events[i].started) { ++stops; }
			else if (index < 4) { startedScenes[index++] = events[i].scene; }
		}
		QCOMPARE(stops, 4);
		QCOMPARE(startedScenes[0], 0);
		QCOMPARE(startedScenes[1], 1);
		QCOMPARE(startedScenes[2], 2);
		QCOMPARE(startedScenes[3], 3);
		// Every stop is the scene that was playing, so the pairs are 0-0, 1-1,
		// 2-2 and 3-3 and the FIRST four events alternate start/stop.
		for (std::size_t i = 0; i < 8; i += 2)
		{
			QVERIFY(events[i].started);
			QVERIFY(!events[i + 1].started);
			QCOMPARE(events[i].scene, events[i + 1].scene);
		}
	}

	//! The chain belongs to the CLIP that is playing: a column whose NEXT cell
	//! carries no plan stops following there. This semantic decides how many
	//! cells a chain has to be armed on, and it was MEASURED rather than assumed
	//! - the first revision of followChainRunsHandsFreeAcrossClips armed one
	//! cell and the column stopped after the first move.
	void aCellWithNoPlanDoesNotFollow()
	{
		SessionScheduler scheduler;
		QVERIFY(scheduler.publishSlotContent(0, 0, 7, 0));
		QVERIFY(scheduler.publishSlotContent(0, 1, 7, 0));
		QVERIFY(scheduler.requestFollowPlan(0, 0,
			single(action(FollowAction::Type::Next, 1.0, false, 1.0, 0), kSceneCount)));
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		SessionClockContext ctx = clock(0);
		scheduler.processAudio(ctx, kFramesPerPeriod);
		drive(scheduler, ctx, kTickStep, 4 * kTicksPerBar);
		// One move - into the cell that has no plan - and nothing after it.
		QCOMPARE(static_cast<int>(scheduler.followFires()), 1);
		QCOMPARE(followFireTargetScene(scheduler.lastFollowFire()), 1);
		QVERIFY(scheduler.trackIsSessionActive(0));
	}

	//! A `stop` chain ends the cell (and records only its stop: the start that
	//! opened the pair is already in the ring), at the ACTION time and not at
	//! the period that noticed it.
	void followStopEndsTheClip()
	{
		SessionScheduler scheduler;
		scheduler.arrangementRecorder().setArmed(true);
		QVERIFY(scheduler.requestFollowPlan(1, 0,
			single(action(FollowAction::Type::Stop, 1.0, false, 1.0, 0), kSceneCount)));
		QVERIFY(scheduler.requestLaunch(1, 0, LaunchMode::Trigger, LaunchQuantisation::None));

		SessionClockContext ctx = clock(0);
		scheduler.processAudio(ctx, kFramesPerPeriod);
		QVERIFY(scheduler.trackIsSessionActive(1));
		drive(scheduler, ctx, kTickStep, kTicksPerBar + kTickStep);
		QCOMPARE(static_cast<int>(scheduler.followFires()), 1);
		QCOMPARE(static_cast<int>(followFireOutcome(scheduler.lastFollowFire())),
			static_cast<int>(FollowOutcome::Stop));
		QCOMPARE(static_cast<int>(scheduler.slotPhase(1, 0)), static_cast<int>(SlotPhase::Idle));
		QVERIFY(!scheduler.trackIsSessionActive(1));
		SessionArrangementRecorder::Event events[kCapacity];
		const std::size_t count = scheduler.arrangementRecorder().snapshot(events, kCapacity);
		QCOMPARE(count, std::size_t(2));
		QVERIFY(events[0].started);
		QVERIFY(!events[1].started);
		QCOMPARE(static_cast<int>(events[1].tick), kTicksPerBar);
	}

	//! A cell the chain ended with a Follow Stop starts again FROM ITS OWN TOP:
	//! the phase origin of the span that ended is given back with it, so legato
	//! on the relaunch has nothing left to continue and cannot resume a phase
	//! that is several bars old.
	void aFollowStopGivesBackItsLegatoPhaseOrigin()
	{
		SessionScheduler scheduler;
		QVERIFY(scheduler.publishSlotContent(0, 0, 7, 0, true));
		QVERIFY(scheduler.requestFollowPlan(0, 0,
			single(action(FollowAction::Type::Stop, 1.0, false, 1.0, 0), kSceneCount)));
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));

		SessionClockContext ctx = clock(0);
		scheduler.processAudio(ctx, kFramesPerPeriod);
		QCOMPARE(static_cast<int>(scheduler.playbackForColumn(0).positionTicks), 0);

		// The chain stops the cell one bar in, so that playback is over.
		drive(scheduler, ctx, kTickStep, kTicksPerBar + kTickStep);
		QCOMPARE(static_cast<int>(scheduler.slotPhase(0, 0)), static_cast<int>(SlotPhase::Idle));
		QVERIFY(!scheduler.trackIsSessionActive(0));

		// Launching the same cell again - the slot is reused, it is not reset - must
		// start the new playback at its own top. A stale marker left by the stopped
		// playback would hand legatoOriginFor() the origin of the bar-0 span and the
		// relaunch would render as if it were still the span that ended.
		ctx.positionTicks = 2 * kTicksPerBar;
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		scheduler.processAudio(ctx, kFramesPerPeriod);
		QCOMPARE(static_cast<int>(scheduler.slotPhase(0, 0)), static_cast<int>(SlotPhase::Playing));
		QCOMPARE(static_cast<int>(scheduler.playbackForColumn(0).positionTicks), 0);
	}

	//! A REFUSED action (a jump outside the grid) fires ONCE PER ACTION TIME and
	//! not once per audio period: the rule that keeps a chain that can do
	//! nothing from spinning on the audio path.
	void refusedFollowFiresOncePerActionTime()
	{
		SessionScheduler scheduler;
		QVERIFY(scheduler.requestFollowPlan(0, 0,
			single(action(FollowAction::Type::Jump, 1.0, false, 1.0, kSceneCount + 5),
				kSceneCount)));
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		SessionClockContext ctx = clock(0);
		scheduler.processAudio(ctx, kFramesPerPeriod);
		drive(scheduler, ctx, kTickStep, 2 * kTicksPerBar);
		// Two action times in two bars: exactly two fires, not the 96 periods.
		QCOMPARE(static_cast<int>(scheduler.followFires()), 2);
		QCOMPARE(static_cast<int>(followFireOutcome(scheduler.lastFollowFire())),
			static_cast<int>(FollowOutcome::Refused));
		QCOMPARE(followFireTargetScene(scheduler.lastFollowFire()), -1);
		// The cell is still playing: a refused action does not stop anything.
		QVERIFY(scheduler.trackIsSessionActive(0));
	}

	//! A reset ENDS the performance for every slot it drops, so the ring holds a
	//! matched pair rather than a start whose stop never came. This is the
	//! engine half of session.back_to_arrangement, and what makes
	//! session.arrangement_record_land able to land the performance it ends.
	void resetRecordsTheStopsItEnds()
	{
		SessionScheduler scheduler;
		scheduler.arrangementRecorder().setArmed(true);
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		QVERIFY(scheduler.requestLaunch(1, 1, LaunchMode::Trigger, LaunchQuantisation::None));
		SessionClockContext ctx = clock(0);
		scheduler.processAudio(ctx, kFramesPerPeriod);
		ctx.positionTicks = kTicksPerBar;
		scheduler.processAudio(ctx, kFramesPerPeriod);
		QCOMPARE(scheduler.activeSlotCount(), 2);

		scheduler.reset();
		scheduler.processAudio(ctx, kFramesPerPeriod);
		QCOMPARE(scheduler.activeSlotCount(), 0);
		QCOMPARE(scheduler.armedFollowCells(), 0);
		QCOMPARE(scheduler.armedFollowCellsMask(), std::uint64_t(0));

		// Four events - two starts and, for each, the stop the reset recorded -
		// so every start is paired and a land pass has nothing open to refuse.
		SessionArrangementRecorder::Event events[kCapacity];
		const std::size_t count = scheduler.arrangementRecorder().snapshot(events, kCapacity);
		QCOMPARE(count, std::size_t(4));
		int starts = 0;
		int stops = 0;
		for (std::size_t i = 0; i < count; ++i)
		{
			if (events[i].started) { ++starts; } else { ++stops; }
		}
		QCOMPARE(starts, 2);
		QCOMPARE(stops, 2);
		// ...and the ring KEEPS the performance across the reset: the feature
		// exists to land it, so a reset that cleared the ring would be the data
		// loss it is there to prevent.
		QCOMPARE(scheduler.arrangementRecorder().pending(), std::size_t(4));
	}

	//! Repeat's retrigger closes the previous recorded span before it opens the
	//! next one, so every launch remains landable after the slot is stopped.
	void repeatRetriggerRecordsAStopBeforeItsNextStart()
	{
		SessionScheduler scheduler;
		scheduler.arrangementRecorder().setArmed(true);
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Repeat, LaunchQuantisation::Bar));
		SessionClockContext ctx = clock(0);
		scheduler.processAudio(ctx, kFramesPerPeriod);
		ctx.positionTicks = kTicksPerBar;
		scheduler.processAudio(ctx, kFramesPerPeriod);

		SessionArrangementRecorder::Event events[kCapacity];
		QCOMPARE(scheduler.arrangementRecorder().snapshot(events, kCapacity), std::size_t(3));
		QVERIFY(events[0].started);
		QCOMPARE(static_cast<int>(events[0].tick), 0);
		QVERIFY(!events[1].started);
		QCOMPARE(static_cast<int>(events[1].tick), static_cast<int>(kTicksPerBar));
		QVERIFY(events[2].started);
		QCOMPARE(static_cast<int>(events[2].tick), static_cast<int>(kTicksPerBar));
	}
};

QTEST_GUILESS_MAIN(SessionArrangementRecordTest)
#include "SessionArrangementRecordTest.moc"
