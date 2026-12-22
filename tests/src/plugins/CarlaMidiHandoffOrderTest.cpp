/*
 * CarlaMidiHandoffOrderTest.cpp - cluster new-p14-428: Carla receives each period's MIDI in time order;
 *                                   cluster new-p14-429: an event that misses its period's drain is retimed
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "CarlaMidiHandoff.h"
#include "../core/AllocationProbe.h"

namespace
{

using Events = std::vector<NativeMidiEvent>;

lmms::MidiEvent noteOn(int channel, int key) { return lmms::MidiEvent(lmms::MidiNoteOn, channel, key, 100); }
lmms::MidiEvent noteOff(int channel, int key) { return lmms::MidiEvent(lmms::MidiNoteOff, channel, key, 0); }

//! Runs one period and returns the events exactly as the plug-in's process call received them.
template<std::size_t Capacity>
Events runPeriod(lmms::CarlaMidiHandoff<Capacity>& handoff)
{
	Events seen;
	handoff.processPeriod([&seen](const NativeMidiEvent* events, std::uint32_t count)
	{
		seen.assign(events, events + count);
	});
	return seen;
}

//! Runs one period whose process callback enqueues @a late (at @a lateOffset) while the period is open:
//! after the drain, before the callback returns. That is the missed-drain window the finding names.
//! The capture is a fixed array, so no allocation of this test's own is counted while the probe is armed.
template<std::size_t Capacity>
std::uint32_t runPeriodWithLateEnqueue(lmms::CarlaMidiHandoff<Capacity>& handoff, NativeMidiEvent* seen,
	const lmms::MidiEvent& late, std::uint32_t lateOffset)
{
	std::uint32_t count = 0;
	handoff.processPeriod([&](const NativeMidiEvent* events, std::uint32_t n)
	{
		count = n;
		for (std::uint32_t i = 0; i < n; ++i) { seen[i] = events[i]; }
		if (late.type() != lmms::MidiMetaEvent) { QVERIFY(handoff.enqueue(late, lateOffset)); }
	});
	return count;
}

//! The plug-in must never see an event earlier than one before it.
void verifyNonDecreasingTimes(const Events& seen)
{
	for (std::size_t i = 1; i < seen.size(); ++i)
	{
		QVERIFY2(seen[i - 1].time <= seen[i].time, "events reached the plug-in out of time order");
	}
}

//! Checks one staged event's status nibble, first data byte and time.
void verifyEvent(const NativeMidiEvent& event, int status, int data1, std::uint32_t time)
{
	QCOMPARE(static_cast<int>(event.data[0] & 0xf0), status);
	QCOMPARE(static_cast<int>(event.data[1]), data1);
	QCOMPARE(event.time, time);
}

//! Checks an all-notes-off cut for \a channel at \a time.
void verifyCut(const NativeMidiEvent& event, int channel, std::uint32_t time)
{
	QCOMPARE(static_cast<int>(event.data[0]), 0xB0 | channel);
	QCOMPARE(static_cast<int>(event.data[1]), 123);
	QCOMPARE(event.time, time);
}

} // namespace

class CarlaMidiHandoffOrderTest : public QObject
{
	Q_OBJECT

private slots:
	void descendingOffsetsReachCarlaInTimeOrder()
	{
		lmms::CarlaMidiHandoff<8> handoff;
		QVERIFY(handoff.enqueue(noteOn(0, 60), 20));
		QVERIFY(handoff.enqueue(noteOn(0, 64), 5));

		const Events seen = runPeriod(handoff);
		QCOMPARE(seen.size(), std::size_t{2});
		verifyNonDecreasingTimes(seen);
		verifyEvent(seen[0], lmms::MidiNoteOn, 64, 5);
		verifyEvent(seen[1], lmms::MidiNoteOn, 60, 20);
	}

	void equalOffsetsKeepEnqueueOrder()
	{
		lmms::CarlaMidiHandoff<8> handoff;
		QVERIFY(handoff.enqueue(noteOn(0, 60), 8));
		QVERIFY(handoff.enqueue(noteOff(0, 60), 8));
		QVERIFY(handoff.enqueue(noteOn(0, 62), 3));

		const Events seen = runPeriod(handoff);
		QCOMPARE(seen.size(), std::size_t{3});
		verifyNonDecreasingTimes(seen);
		verifyEvent(seen[0], lmms::MidiNoteOn, 62, 3);
		verifyEvent(seen[1], lmms::MidiNoteOn, 60, 8);
		verifyEvent(seen[2], lmms::MidiNoteOff, 60, 8);
	}

	//! cluster new-p14-429: an event produced while the period is open (after drainMidi() returned) misses
	//! its period's drain. Its offset names a frame of a buffer that is already rendered, so it must be
	//! delivered at frame 0 of the period it does reach - while an event queued before the drain keeps
	//! its own frame. The late producer is injected from inside the process callback (the exact window):
	//! deterministic, one thread, no clock, no sleep, no race.
	void lateMidiEventLandsAtTheStartOfThePeriodItReaches()
	{
		lmms::CarlaMidiHandoff<8> handoff;
		std::array<NativeMidiEvent, 8> seen{};
		// The probe stays armed across the handoff calls only; every QVERIFY/QCOMPARE below also allocates
		// in its reporting, so each one runs disarmed and the recorded values are compared afterwards.
		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;

		// An empty period first: the period whose drain comes next starts empty.
		const std::uint32_t emptyCount = runPeriodWithLateEnqueue(handoff, seen.data(), lmms::MidiEvent(lmms::MidiMetaEvent), 0);
		lmms::test::tlCountAllocations = false;
		QCOMPARE(emptyCount, std::uint32_t{0});
		lmms::test::tlCountAllocations = true;

		// The note-on is queued before the drain, so frame 7 of this period is its frame. The note-off is
		// queued while the period is open: after the drain, before the callback returns.
		const bool onQueued = handoff.enqueue(noteOn(1, 60), 7);
		const std::uint32_t firstCount = runPeriodWithLateEnqueue(handoff, seen.data(), noteOff(1, 60), 9);
		const NativeMidiEvent firstEvent = seen[0];
		lmms::test::tlCountAllocations = false;
		QVERIFY(onQueued);
		QCOMPARE(firstCount, std::uint32_t{1});
		verifyEvent(firstEvent, lmms::MidiNoteOn, 60, 7);
		lmms::test::tlCountAllocations = true;

		// The note-off missed its own period, so it plays at the first frame of this one. Frame 9 belongs
		// to a buffer that is already rendered: keeping it would be a period of latency at the wrong time.
		const std::uint32_t secondCount = runPeriodWithLateEnqueue(handoff, seen.data(), lmms::MidiEvent(lmms::MidiMetaEvent), 0);
		const NativeMidiEvent secondEvent = seen[0];
		lmms::test::tlCountAllocations = false;
		QCOMPARE(secondCount, std::uint32_t{1});
		verifyEvent(secondEvent, lmms::MidiNoteOff, 60, 0);
		lmms::test::tlCountAllocations = true;

		// A late controller (11, from inside the open period) and, once the period has closed, a
		// controller of the next period (5): only the missed-drain event is retimed.
		const lmms::MidiEvent lateCc(lmms::MidiControlChange, 2, 7, 64);
		const std::uint32_t thirdCount = runPeriodWithLateEnqueue(handoff, seen.data(), lateCc, 11);
		const bool freshQueued = handoff.enqueue(lmms::MidiEvent(lmms::MidiControlChange, 2, 10, 20), 5);
		const std::uint32_t fourthCount = runPeriodWithLateEnqueue(handoff, seen.data(), lmms::MidiEvent(lmms::MidiMetaEvent), 0);
		const NativeMidiEvent lateEvent = seen[0];
		const NativeMidiEvent freshEvent = seen[1];
		lmms::test::tlCountAllocations = false;
		QCOMPARE(thirdCount, std::uint32_t{0});
		QVERIFY(freshQueued);
		QCOMPARE(fourthCount, std::uint32_t{2});
		QVERIFY(lateEvent.time <= freshEvent.time);
		verifyEvent(lateEvent, lmms::MidiControlChange, 7, 0);
		verifyEvent(freshEvent, lmms::MidiControlChange, 10, 5);

		QCOMPARE(lmms::test::tlAllocationCount, std::uint64_t{0});
		// The render path must not free either (cluster new-p10-389's probe covers both directions).
		QCOMPARE(lmms::test::tlFreeCount, std::uint64_t{0});
	}

	//! cluster new-p14-429 (round 2): a capacity carry-over (the emitted cap leaves a positive-offset event
	//! queued) followed by an event enqueued while the next period is open. The carried-over event missed its
	//! own period's drain like any other, so it is retimed to frame 0; the late event joins it at frame 0 in
	//! push order, ahead of a fresh event - the plug-in must never see decreasing times.
	void carriedOverEventAndLateEventKeepTimeOrder()
	{
		lmms::CarlaMidiHandoff<4> handoff;
		std::array<NativeMidiEvent, 8> seen{};

		// Period 1: the queue fills and channel 0 is refused; its cut stays pending behind the emitted cap.
		for (int i = 0; i < 4; ++i) { QVERIFY(handoff.enqueue(noteOn(0, 40 + i), 1 + i)); }
		QVERIFY(!handoff.enqueue(noteOff(0, 40), 5));
		QCOMPARE(runPeriodWithLateEnqueue(handoff, seen.data(), lmms::MidiEvent(lmms::MidiMetaEvent), 0), std::uint32_t{4});

		// Period 2: the channel 0 cut leads and three events follow; H (offset 20) is carried over by the cap.
		// A late event is enqueued from inside this period's process callback.
		QVERIFY(handoff.enqueue(noteOn(1, 50), 9));
		QVERIFY(handoff.enqueue(noteOn(1, 51), 8));
		QVERIFY(handoff.enqueue(noteOn(1, 52), 7));
		QVERIFY(handoff.enqueue(noteOn(1, 60), 20));
		const std::uint32_t secondCount = runPeriodWithLateEnqueue(handoff, seen.data(), noteOn(1, 62), 3);
		QCOMPARE(secondCount, std::uint32_t{4});
		QVERIFY(handoff.enqueue(noteOn(1, 63), 6));

		// Period 3: H (carried over) and the late event both missed period 2, so both sit at frame 0 in push
		// order, ahead of the fresh event.
		const std::uint32_t thirdCount = runPeriodWithLateEnqueue(handoff, seen.data(), lmms::MidiEvent(lmms::MidiMetaEvent), 0);
		QCOMPARE(thirdCount, std::uint32_t{3});
		verifyNonDecreasingTimes(Events(seen.begin(), seen.begin() + thirdCount));
		verifyEvent(seen[0], lmms::MidiNoteOn, 60, 0);
		verifyEvent(seen[1], lmms::MidiNoteOn, 62, 0);
		verifyEvent(seen[2], lmms::MidiNoteOn, 63, 6);
	}

	//! Variant with a second channel's cut pending in the carry-over period: H, then the cut, then the late
	//! event - all at frame 0, in that order (the cut follows the events queued before its refusal).
	void carriedOverEventCutAndLateEventKeepTimeOrder()
	{
		lmms::CarlaMidiHandoff<4> handoff;
		std::array<NativeMidiEvent, 8> seen{};

		// Period 1 fills and refuses channel 0; its cut is pending.
		for (int i = 0; i < 4; ++i) { QVERIFY(handoff.enqueue(noteOn(0, 40 + i), 1 + i)); }
		QVERIFY(!handoff.enqueue(noteOff(0, 40), 5));
		QCOMPARE(runPeriodWithLateEnqueue(handoff, seen.data(), lmms::MidiEvent(lmms::MidiMetaEvent), 0), std::uint32_t{4});

		// Period 2: cut 0 leads, three events follow, H is carried over; channel 1 is then refused (its cut
		// pending). A late event is enqueued from inside the callback.
		QVERIFY(handoff.enqueue(noteOn(1, 50), 9));
		QVERIFY(handoff.enqueue(noteOn(1, 51), 8));
		QVERIFY(handoff.enqueue(noteOn(1, 52), 7));
		QVERIFY(handoff.enqueue(noteOn(1, 60), 20));
		QVERIFY(!handoff.enqueue(noteOff(1, 60), 25));
		const std::uint32_t secondCount = runPeriodWithLateEnqueue(handoff, seen.data(), noteOn(1, 62), 3);
		QCOMPARE(secondCount, std::uint32_t{4});

		// Period 3: H@0, the channel 1 cut@0, then the late event@0.
		const std::uint32_t thirdCount = runPeriodWithLateEnqueue(handoff, seen.data(), lmms::MidiEvent(lmms::MidiMetaEvent), 0);
		QCOMPARE(thirdCount, std::uint32_t{3});
		verifyNonDecreasingTimes(Events(seen.begin(), seen.begin() + thirdCount));
		verifyEvent(seen[0], lmms::MidiNoteOn, 60, 0);
		verifyCut(seen[1], 1, 0);
		verifyEvent(seen[2], lmms::MidiNoteOn, 62, 0);
	}

	void cutStaysBetweenEventsQueuedAroundTheRefusal()
	{
		lmms::CarlaMidiHandoff<4> handoff;
		// Period 1: the queue fills, channel 0 is refused and its cut stays pending behind the emitted cap.
		for (int i = 0; i < 4; ++i) { QVERIFY(handoff.enqueue(noteOn(0, 40 + i), 1 + i)); }
		QVERIFY(!handoff.enqueue(noteOff(0, 40), 5));
		QCOMPARE(runPeriod(handoff).size(), std::size_t{4});

		// Period 2: the channel 0 cut leads, three of four queued events follow, the fourth is carried over.
		QVERIFY(handoff.enqueue(noteOn(1, 50), 9));
		QVERIFY(handoff.enqueue(noteOn(1, 51), 8));
		QVERIFY(handoff.enqueue(noteOn(1, 52), 7));
		QVERIFY(handoff.enqueue(noteOn(1, 60), 20));
		QVERIFY(!handoff.enqueue(noteOff(1, 60), 25));
		const Events second = runPeriod(handoff);
		QCOMPARE(second.size(), std::size_t{4});
		verifyNonDecreasingTimes(second);
		verifyCut(second[0], 0, 0);
		verifyEvent(second[1], lmms::MidiNoteOn, 52, 7);
		verifyEvent(second[2], lmms::MidiNoteOn, 51, 8);
		verifyEvent(second[3], lmms::MidiNoteOn, 50, 9);

		// Period 3: event H (offset 20) was queued before the channel 1 refusal, I and J after it with lower offsets.
		// H missed period 2's drain (the emitted cap carried it over), so its frame 20 names a buffer that was
		// already rendered: it is retimed to frame 0 of this period, the cut follows it at frame 0, and I (2) and
		// J (1) keep their offsets, sorted. The old H@20/cut@20/I,J@20 pin encoded that stale offset.
		QVERIFY(handoff.enqueue(noteOn(1, 64), 2));
		QVERIFY(handoff.enqueue(noteOn(1, 65), 1));
		const Events third = runPeriod(handoff);
		QCOMPARE(third.size(), std::size_t{4});
		verifyNonDecreasingTimes(third);
		verifyEvent(third[0], lmms::MidiNoteOn, 60, 0);
		verifyCut(third[1], 1, 0);
		verifyEvent(third[2], lmms::MidiNoteOn, 65, 1);
		verifyEvent(third[3], lmms::MidiNoteOn, 64, 2);
	}
};

QTEST_APPLESS_MAIN(CarlaMidiHandoffOrderTest)

#include "CarlaMidiHandoffOrderTest.moc"
