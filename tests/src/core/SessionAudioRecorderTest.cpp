/*
 * SessionAudioRecorderTest.cpp - the launcher cell's audio take, as a unit (0.5.0 L02, WF-055)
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

/*! include/SessionAudioRecorder.h without an engine: the round trip skipped from the head, the take running on
 *  past the stop to exactly its span, a fixed length and an earlier stop, a cell that starts and stops on the
 *  same tick (a zero-length take holds nothing), events for another cell ignored, a period before the capture
 *  started counted against the head - and the audio thread's three entry points
 *  allocating NOTHING in any state (AllocationProbe.h, the SessionSchedulerTest pattern). SessionAudioRecordTest
 *  proves the same take on the real engine, through the agent surface. */

#include <QtTest>

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "AllocationProbe.h"
#include "MidiClock.h"
#include "SampleBuffer.h"
#include "SampleFrame.h"
#include "SessionAudioRecorder.h"
#include "SessionScheduler.h"

using namespace lmms;

namespace
{

constexpr f_cnt_t Period = 256;
constexpr float FramesPerTick = 10.0f;

SampleFrame frameAt(std::uint64_t n)
{
	return SampleFrame(static_cast<float>(n % 1000) / 1000.0f, static_cast<float>(n / 1000) / 1000.0f);
}

//! Feeds periods of the known signal, counting the input stream's frames.
class Feeder
{
public:
	void push(SessionAudioRecorder& recorder, int periods = 1)
	{
		for (int p = 0; p < periods; ++p)
		{
			for (f_cnt_t f = 0; f < Period; ++f) { m_block[static_cast<std::size_t>(f)] = frameAt(m_fed + static_cast<std::uint64_t>(f)); }
			recorder.push(m_block.data(), Period, true, Period);
			m_fed += Period;
		}
	}
	std::uint64_t fed() const { return m_fed; }

private:
	std::vector<SampleFrame> m_block = std::vector<SampleFrame>(Period);
	std::uint64_t m_fed = 0;
};

using State = SessionAudioRecorder::State;

constexpr tick_t TicksPerBar = 192;
constexpr tick_t TickStep = 4;
constexpr tick_t MidBar = 100;

SessionClockContext clockAt(tick_t ticks)
{
	SessionClockContext ctx;
	ctx.positionTicks = ticks;
	ctx.ticksPerBar = TicksPerBar;
	ctx.framesPerTick = FramesPerTick;
	ctx.transportRunning = true;
	return ctx;
}

//! Drives the scheduler `periods` periods, one TickStep apart from `from`: the audio thread, with no engine.
void runPeriods(SessionScheduler& scheduler, tick_t from, int periods)
{
	for (int p = 0; p < periods; ++p) { scheduler.processAudio(clockAt(from + p * TickStep), Period); }
}

bool armTake(SessionScheduler& scheduler) { return scheduler.audioRecorder().arm(0, 0, 0, 48000, 0); }

bool launchNow(SessionScheduler& scheduler)
{
	return scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None);
}

//! Idle and naming no cell: nothing is armed any more.
void verifyDisarmed(const SessionAudioRecorder& recorder)
{
	QVERIFY(recorder.state() == State::Idle);
	QCOMPARE(recorder.track(), -1);
	QCOMPARE(recorder.scene(), -1);
}

bool clockAwaiting() { return MidiClock::instance()->captureAwaiting(); }

//! A clock-synced take armed for a bar-quantised launch the audio thread has seen but not yet started.
void armPendingSyncedTake(SessionScheduler& scheduler)
{
	QVERIFY(scheduler.audioRecorder().arm(0, 0, 0, 48000, 0, true));
	QVERIFY(clockAwaiting());  // the capture waits for the span to open
	QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::Bar));
	runPeriods(scheduler, MidBar, 1);  // the launch waits for the next bar line
	QVERIFY(scheduler.audioRecorder().state() == State::Armed);
}

//! The reset, then the period of the audio thread that carries it out.
void resetAndCarryItOut(SessionScheduler& scheduler)
{
	scheduler.reset();
	runPeriods(scheduler, MidBar + TickStep, 1);
}

//! The dropped take is gone, and with it the clock's wait for its span.
void verifyClockForgotten(const SessionAudioRecorder& recorder)
{
	verifyDisarmed(recorder);
	QVERIFY(!QTest::currentTestFailed());  // a helper's QVERIFY returns from the helper only
	QVERIFY(!clockAwaiting());
	QVERIFY(!recorder.syncsClock());
}

} // namespace

class SessionAudioRecorderTest : public QObject
{
	Q_OBJECT

private slots:
	void theTakeSkipsTheRoundTripAndRunsOnToItsSpan()
	{
		SessionAudioRecorder recorder;
		QVERIFY(recorder.arm(3, 1, 0, 48000, 300));
		QVERIFY(!recorder.arm(3, 2, 0, 48000, 300));  // one take at a time
		Feeder feeder;
		feeder.push(recorder, 2);  // armed, not started: nothing is taken
		QCOMPARE(recorder.framesRecorded(), std::uint64_t{0});
		QCOMPARE(recorder.slotStarted(3, 1, 192, FramesPerTick), tick_t{0});
		QVERIFY(recorder.state() == State::Recording);
		const std::uint64_t startFrame = feeder.fed();
		feeder.push(recorder, 3);  // 768 input frames, 300 of them the round trip
		recorder.slotStopped(3, 1, 192 + 96);  // a 96-tick span: 960 frames
		QVERIFY(recorder.state() == State::Finishing);
		QCOMPARE(recorder.targetFrames(), std::uint64_t{960});
		feeder.push(recorder, 3);
		QVERIFY(recorder.state() == State::Done);
		QCOMPARE(recorder.framesRecorded(), std::uint64_t{960});
		const auto take = recorder.takeFinished();
		QVERIFY(take != nullptr);
		QCOMPARE(take->size(), std::size_t{960});
		for (std::size_t i = 0; i < take->size(); ++i)
		{
			QCOMPARE(take->data()[i].left(), frameAt(startFrame + 300 + i).left());
			QCOMPARE(take->data()[i].right(), frameAt(startFrame + 300 + i).right());
		}
		QVERIFY(recorder.state() == State::Idle);
	}

	void aFixedLengthIsGivenItsStopAndAnEarlierStopShortensIt()
	{
		SessionAudioRecorder recorder;
		QVERIFY(recorder.arm(0, 0, 192, 48000, 0));
		QCOMPARE(recorder.slotStarted(0, 0, 0, FramesPerTick), tick_t{192});  // the cell must stop after a bar
		QCOMPARE(recorder.targetFrames(), std::uint64_t{1920});
		Feeder feeder;
		feeder.push(recorder, 2);
		recorder.slotStopped(0, 0, 96);  // stopped half way
		QCOMPARE(recorder.targetFrames(), std::uint64_t{960});
		feeder.push(recorder, 2);
		QVERIFY(recorder.state() == State::Done);
		QCOMPARE(recorder.takeFinished()->size(), std::size_t{960});

		QVERIFY(recorder.arm(0, 0, 192, 48000, 0));
		recorder.slotStarted(0, 0, 0, FramesPerTick);
		feeder.push(recorder, 10);  // past the length while the cell still plays: the take stops at it
		QCOMPARE(recorder.framesRecorded(), std::uint64_t{1920});
		recorder.slotStopped(0, 0, 192);
		QVERIFY(recorder.state() == State::Done);
	}

	//! BUG 4 (new-p15-192): a cell that starts and stops on the same tick records a zero-length span. The stop
	//! settles the take's length, and zero is a length: the take holds nothing and is done - it does not keep the
	//! input a period already handed it, and the recorder is free again, so the next take arms.
	void aTakeThatStartsAndStopsOnTheSameTickIsEmptyAndDone()
	{
		SessionAudioRecorder recorder;
		QVERIFY(recorder.arm(1, 0, 0, 48000, 0));
		QCOMPARE(recorder.slotStarted(1, 0, 96, FramesPerTick), tick_t{0});
		QVERIFY(recorder.state() == State::Recording);
		Feeder feeder;
		feeder.push(recorder);  // the cell is up for a period before the stop lands
		QCOMPARE(recorder.framesRecorded(), std::uint64_t{Period});
		recorder.slotStopped(1, 0, 96);  // the stop lands on the line the take started on
		QCOMPARE(recorder.targetFrames(), std::uint64_t{0});
		QVERIFY(recorder.state() == State::Done);      // settled: no frame it waits for can arrive
		QVERIFY(recorder.finishedTake() == nullptr);   // a zero-tick span holds no audio
		QVERIFY(recorder.finishedTake() == nullptr);   // and peeking again does not hand the input over
		QVERIFY(recorder.takeFinished() == nullptr);
		QVERIFY(recorder.state() == State::Idle);
		QVERIFY(recorder.arm(1, 0, 0, 48000, 0));  // the next take can be armed
		recorder.cancel();                          // and dropped again
		QVERIFY(recorder.state() == State::Idle);

		// The same tick for a cell armed for a bar: the stop settles the fixed length at nothing too.
		QVERIFY(recorder.arm(1, 0, 192, 48000, 0));
		QCOMPARE(recorder.slotStarted(1, 0, 96, FramesPerTick), tick_t{192});
		QCOMPARE(recorder.targetFrames(), std::uint64_t{1920});
		feeder.push(recorder);
		recorder.slotStopped(1, 0, 96);
		QCOMPARE(recorder.targetFrames(), std::uint64_t{0});
		QVERIFY(recorder.state() == State::Done);
		QVERIFY(recorder.finishedTake() == nullptr);
		QVERIFY(recorder.takeFinished() == nullptr);
		QVERIFY(recorder.state() == State::Idle);
	}

	void eventsForAnotherCellAreIgnoredAndCancelDropsTheTake()
	{
		SessionAudioRecorder recorder;
		QVERIFY(recorder.arm(2, 2, 0, 44100, 0));
		QCOMPARE(recorder.slotStarted(2, 3, 0, FramesPerTick), tick_t{0});
		QVERIFY(recorder.state() == State::Armed);
		recorder.slotStarted(2, 2, 0, FramesPerTick);
		recorder.slotStopped(1, 2, 96);
		QVERIFY(recorder.state() == State::Recording);
		recorder.cancel();
		QVERIFY(recorder.state() == State::Idle);
		QVERIFY(recorder.takeFinished() == nullptr);
		QVERIFY(recorder.arm(2, 2, 0, 44100, 0));  // free again
	}

	//! BUGS_FOUND 11.29's rule, as SampleRecordHandle keeps it: a period with no capture yet is a staging block
	//! the take never sees, so it counts against the round trip skipped from the head.
	void aPeriodBeforeTheCaptureStartedCountsAgainstTheHead()
	{
		SessionAudioRecorder recorder;
		QVERIFY(recorder.arm(0, 0, 0, 48000, 2 * Period));
		recorder.slotStarted(0, 0, 0, FramesPerTick);
		recorder.push(nullptr, 0, false, Period);  // the device has delivered nothing yet
		Feeder feeder;
		feeder.push(recorder);
		QCOMPARE(recorder.framesRecorded(), std::uint64_t{0});  // one period of head left, skipped here
		feeder.push(recorder);
		QCOMPARE(recorder.framesRecorded(), std::uint64_t{Period});
	}

	//! BUG 7, cluster new-p10-369: a frames-per-tick the take cannot use - NaN, infinity, or a rate whose
	//! product with the span is past the range a frame target can name - leaves the take's length UNKNOWN
	//! (0, the recorder's "not known yet"), never a wrapped-around 2^63-frame target no commit of frames can
	//! reach. The take then ends at its stop instead of running on in Finishing for ever.
	void anUnusableFramesPerTickNamesNoTakeLength()
	{
		const float unusable[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
			std::numeric_limits<float>::max()};
		for (const float rate : unusable)
		{
			// A fixed length: the cell still stops after its bar, and the take ends on that stop.
			SessionAudioRecorder fixed;
			QVERIFY(fixed.arm(0, 0, 192, 48000, 0));
			QCOMPARE(fixed.slotStarted(0, 0, 0, rate), tick_t{192});
			QCOMPARE(fixed.targetFrames(), std::uint64_t{0});
			Feeder feeder;
			feeder.push(fixed, 2);
			QCOMPARE(fixed.framesRecorded(), std::uint64_t{2 * Period});
			fixed.slotStopped(0, 0, 192);
			QVERIFY(fixed.state() == State::Done);  // not stuck in Finishing on a target it can never reach
			QCOMPARE(fixed.targetFrames(), std::uint64_t{0});
			const auto take = fixed.takeFinished();
			QVERIFY(take != nullptr);
			QCOMPARE(take->size(), static_cast<std::size_t>(2 * Period));

			// A take that ends on its stop: the span is unusable as well, and names no length either.
			SessionAudioRecorder open;
			QVERIFY(open.arm(1, 1, 0, 48000, 0));
			QCOMPARE(open.slotStarted(1, 1, 0, rate), tick_t{0});
			Feeder follower;
			follower.push(open);
			open.slotStopped(1, 1, 96);  // a 96-tick span at an unusable rate
			QVERIFY(open.state() == State::Done);
			QCOMPARE(open.targetFrames(), std::uint64_t{0});
			QCOMPARE(open.takeFinished()->size(), static_cast<std::size_t>(Period));
		}
	}

	//! A zero-tick stop is known even at an unusable rate; a positive, representable
	//! span that rounds to zero frames is known as well. Neither retains captured audio.
	void zeroFramesAreKnownApartFromAnUnusablePositiveSpan()
	{
		for (const float rate : {std::numeric_limits<float>::quiet_NaN(), 0.001f})
		{
			SessionAudioRecorder recorder;
			QVERIFY(recorder.arm(0, 0, 0, 48000, 0));
			QCOMPARE(recorder.slotStarted(0, 0, 96, rate), tick_t{0});
			Feeder feeder;
			feeder.push(recorder);
			recorder.slotStopped(0, 0, std::isfinite(rate) ? 97 : 96);
			QVERIFY(recorder.state() == State::Done);
			QCOMPARE(recorder.targetFrames(), std::uint64_t{0});
			QVERIFY(recorder.takeFinished() == nullptr);
		}
	}

	//! The bound's other side: a rate that IS representable still names its length however large, and the
	//! pre-existing "zero or below names nothing" boundary is unchanged. Passes before and after the fix; it
	//! pins that the new check rejects only what a frame target cannot hold.
	void aRepresentableFramesPerTickStillNamesItsLength()
	{
		SessionAudioRecorder large;
		QVERIFY(large.arm(0, 0, 192, 48000, 0));
		QCOMPARE(large.slotStarted(0, 0, 0, 1.0e9f), tick_t{192});
		QCOMPARE(large.targetFrames(), std::uint64_t{192} * 1000000000ULL);

		SessionAudioRecorder still;
		QVERIFY(still.arm(0, 0, 192, 48000, 0));
		QCOMPARE(still.slotStarted(0, 0, 0, 0.0f), tick_t{192});
		QCOMPARE(still.targetFrames(), std::uint64_t{0});
	}

	//! The realtime rule: push(), slotStarted() and slotStopped() allocate nothing, in every state.
	void theAudioThreadPathDoesNotAllocate()
	{
		SessionAudioRecorder recorder;
		Feeder feeder;
		feeder.push(recorder);  // the feeder's own block exists before counting
		lmms::test::tlCountAllocations = true;
		lmms::test::resetAllocationCount();
		feeder.push(recorder, 100);  // idle
		lmms::test::tlCountAllocations = false;
		QVERIFY(recorder.arm(0, 0, 0, 48000, 512));  // the ring and its thread: the control thread's cost
		lmms::test::tlCountAllocations = true;
		feeder.push(recorder, 100);  // armed
		recorder.slotStarted(0, 0, 0, FramesPerTick);
		feeder.push(recorder, 400);  // recording
		recorder.slotStopped(0, 0, 192 * 8);
		feeder.push(recorder, 200);  // finishing, then done
		const std::uint64_t allocations = lmms::test::tlAllocationCount;
		lmms::test::tlCountAllocations = false;
		QVERIFY2(allocations == 0, qPrintable(QStringLiteral("the audio-thread path allocated %1 times").arg(allocations)));
		QVERIFY(recorder.state() == State::Done);
		QCOMPARE(recorder.framesDropped(), std::uint64_t{0});
		// Recording ran past the line the stop named (a span counted in whole ticks can): the take is cut to it.
		QCOMPARE(recorder.takeFinished()->size(), std::size_t{192 * 8 * 10});
	}

	//! A reset drops every launched slot - one waiting for its bar line included - so the take armed for that
	//! launch must go with it; left armed it would capture whatever cell the user launches next.
	void aResetDisarmsATakeWhoseLaunchIsPending()
	{
		SessionScheduler scheduler;
		QVERIFY(armTake(scheduler));
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::Bar));
		runPeriods(scheduler, MidBar, 1);  // the launch waits for the next bar line
		QVERIFY(scheduler.audioRecorder().state() == State::Armed);
		scheduler.reset();
		runPeriods(scheduler, MidBar + TickStep, 1);
		verifyDisarmed(scheduler.audioRecorder());
		QVERIFY(!QTest::currentTestFailed());  // a helper's QVERIFY returns from the helper only
		QVERIFY(launchNow(scheduler));
		runPeriods(scheduler, MidBar + 2 * TickStep, 4);  // the cell starts: it must not start a take
		QVERIFY(scheduler.audioRecorder().state() == State::Idle);
		QVERIFY(armTake(scheduler));  // the recorder is free again
	}

	void aResetDisarmsATakeWhoseLaunchIsStillQueued()
	{
		SessionScheduler scheduler;
		QVERIFY(armTake(scheduler));
		QVERIFY(launchNow(scheduler));  // queued, the audio thread has not seen it
		scheduler.reset();
		runPeriods(scheduler, 0, 1);
		verifyDisarmed(scheduler.audioRecorder());
		QVERIFY(!QTest::currentTestFailed());  // a helper's QVERIFY returns from the helper only
	}

	//! The reset must not reach forward: a take armed after it, before the audio thread noticed it, is kept.
	void aTakeArmedAfterTheResetSurvivesIt()
	{
		SessionScheduler scheduler;
		scheduler.reset();
		QVERIFY(armTake(scheduler));
		QVERIFY(launchNow(scheduler));
		runPeriods(scheduler, 0, 1);
		QVERIFY(scheduler.audioRecorder().state() == State::Recording);
	}

	void aRecordingTakeIsStillEndedByAReset()
	{
		SessionScheduler scheduler;
		QVERIFY(armTake(scheduler));
		QVERIFY(launchNow(scheduler));
		runPeriods(scheduler, 0, 1);
		QVERIFY(scheduler.audioRecorder().state() == State::Recording);
		scheduler.reset();
		runPeriods(scheduler, TickStep, 1);
		const State state = scheduler.audioRecorder().state();
		QVERIFY(state == State::Finishing || state == State::Done);
	}

	//! The singleton clock outlives every case: whatever a case left awaiting must not reach the next one
	//! (a failed QVERIFY returns before the case could cancel its take).
	void cleanup() { MidiClock::instance()->captureAbort(); }

	//! A clock-synced take also made the MIDI clock await its span (captureArm): dropping the take on a reset
	//! must forget that wait, or the clock's sender polls every millisecond for a span that can never open.
	void aResetForgetsTheClockCaptureOfASyncedArmedTake()
	{
		SessionScheduler scheduler;
		armPendingSyncedTake(scheduler);
		QVERIFY(!QTest::currentTestFailed());  // a helper's QVERIFY returns from the helper only
		resetAndCarryItOut(scheduler);
		verifyClockForgotten(scheduler.audioRecorder());
		QVERIFY(!QTest::currentTestFailed());  // a helper's QVERIFY returns from the helper only
	}

	//! The stale flag must not leak into the next take: an unsynced one armed afterwards cancels without
	//! having any capture to abort, and the clock is not left awaiting under it.
	void anUnsyncedTakeArmedAfterThatResetCancelsCleanly()
	{
		SessionScheduler scheduler;
		armPendingSyncedTake(scheduler);
		QVERIFY(!QTest::currentTestFailed());  // a helper's QVERIFY returns from the helper only
		resetAndCarryItOut(scheduler);
		SessionAudioRecorder& recorder = scheduler.audioRecorder();
		QVERIFY(recorder.arm(0, 0, 0, 48000, 0, false));
		QVERIFY(!clockAwaiting());
		QVERIFY(!recorder.syncsClock());
		recorder.cancel();
		verifyDisarmed(recorder);
		QVERIFY(!QTest::currentTestFailed());  // a helper's QVERIFY returns from the helper only
		QVERIFY(!clockAwaiting());
	}

	//! The reset must not reach forward here either: a synced take armed after it, before the audio thread
	//! noticed it, keeps its capture awaiting until the take is cancelled.
	void aSyncedTakeArmedAfterTheResetKeepsItsCapture()
	{
		SessionScheduler scheduler;
		scheduler.reset();
		SessionAudioRecorder& recorder = scheduler.audioRecorder();
		QVERIFY(recorder.arm(0, 0, 0, 48000, 0, true));
		runPeriods(scheduler, 0, 1);  // carries the reset out: no launch, nothing to drop
		QVERIFY(recorder.state() == State::Armed);
		QVERIFY(recorder.syncsClock());
		QVERIFY(clockAwaiting());
		recorder.cancel();
		QVERIFY(!clockAwaiting());
	}
};

QTEST_GUILESS_MAIN(SessionAudioRecorderTest)
#include "SessionAudioRecorderTest.moc"
