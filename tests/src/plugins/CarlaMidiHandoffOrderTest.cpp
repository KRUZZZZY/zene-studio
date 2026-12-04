/*
 * CarlaMidiHandoffOrderTest.cpp - cluster new-p14-428: Carla receives each period's MIDI in time order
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
		QVERIFY(handoff.enqueue(noteOn(1, 64), 2));
		QVERIFY(handoff.enqueue(noteOn(1, 65), 1));
		const Events third = runPeriod(handoff);
		QCOMPARE(third.size(), std::size_t{4});
		verifyNonDecreasingTimes(third);
		verifyEvent(third[0], lmms::MidiNoteOn, 60, 20);
		verifyCut(third[1], 1, 20);
		verifyEvent(third[2], lmms::MidiNoteOn, 64, 20);
		verifyEvent(third[3], lmms::MidiNoteOn, 65, 20);
	}
};

QTEST_APPLESS_MAIN(CarlaMidiHandoffOrderTest)

#include "CarlaMidiHandoffOrderTest.moc"
