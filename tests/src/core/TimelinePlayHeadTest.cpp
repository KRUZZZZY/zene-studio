/*
 * TimelinePlayHeadTest.cpp - the play head, published as one value for other threads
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

// The audio thread moves the play head with two writes, one after the other: the tick, then the frame
// offset inside it (Song::processNextBuffer). A telemetry read between the two paired the NEW tick with the
// offset the OLD tick had reached - up to a whole tick ahead - and the next read went backwards, which
// tests/control-meters-frame.py caught on the live engine about one run in three. Timeline::playHead()
// is one atomic word holding both; these cases hold the pair together, single-threaded at the exact
// point between the two writes and then under a writer that never stops.

#include <QtTest>

#include <atomic>
#include <thread>

#include "ControlTransportFrame.h"
#include "Engine.h"
#include "Timeline.h"

using namespace lmms;

class TimelinePlayHeadTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// Timeline::setTicks and incrementTicks read the engine's sample rate.
		Engine::init(true);
		QVERIFY2(Engine::audioEngine() != nullptr, "engine failed to initialise");
	}

	void cleanupTestCase() { Engine::destroy(); }

	void aTickAndItsOffsetArePublishedTogether()
	{
		Timeline timeline;
		timeline.setTicks(10, false);
		timeline.setFrameOffset(240.0f);
		QCOMPARE(timeline.playHead().ticks, 10);
		QCOMPARE(timeline.playHead().frameOffset, 240.0f);

		// Between the two writes: the fields disagree, the published pair is still the old one.
		timeline.incrementTicks(1);
		QCOMPARE(timeline.ticks(), 11);
		QCOMPARE(timeline.frameOffset(), 240.0f);
		QCOMPARE(timeline.playHead().ticks, 10);
		QCOMPARE(timeline.playHead().frameOffset, 240.0f);

		timeline.setFrameOffset(3.0f);
		QCOMPARE(timeline.playHead().ticks, 11);
		QCOMPARE(timeline.playHead().frameOffset, 3.0f);
	}

	void aJumpPublishesTheNewTickWithNoOffset()
	{
		Timeline timeline;
		timeline.setTicks(40, false);
		timeline.setFrameOffset(199.5f);
		timeline.setTicks(7, false);
		QCOMPARE(timeline.playHead().ticks, 7);
		QCOMPARE(timeline.playHead().frameOffset, 0.0f);
		// A pre-roll position is negative, and comes back as it went in.
		timeline.setTicks(-5, false);
		QCOMPARE(timeline.playHead().ticks, -5);
		QCOMPARE(timeline.playHead().frameOffset, 0.0f);
	}

	//! The writer advances exactly as the render loop does - the offset climbs to the tick's length, then the
	//! tick is incremented and the offset set to the remainder. A reader on this thread must never see the
	//! position go backwards, nor leave the tick it names.
	void aReaderOnAnotherThreadNeverSeesThePlayHeadGoBackwards()
	{
		constexpr float FramesPerTick = 250.0f;
		constexpr float Step = 64.0f;
		constexpr int Ticks = 400000;
		Timeline timeline;
		timeline.setTicks(0, false);
		std::atomic<bool> done{false};
		std::thread writer([&timeline, &done]
		{
			float offset = 0.0f;
			for (int tick = 0; tick < Ticks; )
			{
				offset += Step;
				timeline.setFrameOffset(offset);
				if (offset >= FramesPerTick)
				{
					offset -= FramesPerTick;
					timeline.incrementTicks(1);
					timeline.setFrameOffset(offset);
					++tick;
				}
			}
			done.store(true);
		});

		double last = 0.0;
		long long reads = 0;
		long long backwards = 0;
		long long outside = 0;
		while (!done.load())
		{
			const Timeline::PlayHead head = timeline.playHead();
			const double position = controlSubTickPosition(head.ticks, head.frameOffset, FramesPerTick);
			if (position < last) { ++backwards; }
			if (position < head.ticks || position >= head.ticks + 1) { ++outside; }
			last = position;
			++reads;
		}
		writer.join();
		QVERIFY2(reads > 1000, "the reader did not run beside the writer");
		QCOMPARE(backwards, 0LL);
		QCOMPARE(outside, 0LL);
		QCOMPARE(timeline.playHead().ticks, Ticks);
	}
};

QTEST_MAIN(TimelinePlayHeadTest)

#include "TimelinePlayHeadTest.moc"
