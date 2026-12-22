/*
 * InputChannelRingTest.cpp - construction invariants of the interleaved input
 *                            ring (include/InputChannelRing.h)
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
 *
 */

#include "InputChannelRing.h"

#include <QtTest>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <vector>

using lmms::InputChannelRing;

namespace {

constexpr float Sentinel = -1234.f;

// read() with the destination's capacity (cluster new-p18-35). Against the old
// read(dst, frames, width), which had no capacity, the same call writes
// frames * width floats whatever dst holds - that is what the guard detects.
template <typename Ring>
std::size_t readInto(Ring& ring, float* dst, std::size_t dstFloats, std::size_t frames, int* width)
{
	if constexpr (requires { ring.read(dst, dstFloats, frames, width); })
	{
		return ring.read(dst, dstFloats, frames, width);
	}
	else
	{
		return ring.read(dst, frames, width);
	}
}

//! Producer side: adopt \a width and publish \a frames frames whose value is frame * width + channel + 1.
bool produceFrames(InputChannelRing& ring, int width, std::size_t frames)
{
	if (!ring.adoptWidth(width)) { return false; }
	std::vector<float> block(frames * static_cast<std::size_t>(width));
	for (std::size_t i = 0; i < block.size(); ++i) { block[i] = static_cast<float>(i + 1); }
	return ring.writeBlock(block.data(), width, frames) == frames;
}

bool isUntouched(const std::vector<float>& buffer, std::size_t from)
{
	return std::all_of(buffer.begin() + static_cast<std::ptrdiff_t>(from), buffer.end(),
		[](float value) { return value == Sentinel; });
}

bool holdsCountingValues(const std::vector<float>& buffer, std::size_t count, float first)
{
	for (std::size_t i = 0; i < count; ++i)
	{
		if (buffer[i] != first + static_cast<float>(i)) { return false; }
	}
	return true;
}

} // namespace

class InputChannelRingTest : public QObject
{
	Q_OBJECT

private slots:
	void roundsCapacityUpToAPowerOfTwo()
	{
		const InputChannelRing small(1000, 2);
		QVERIFY(small.capacity() >= 1000);
		QVERIFY((small.capacity() & (small.capacity() - 1)) == 0);
		const InputChannelRing exact(1u << 16, 2);
		QCOMPARE(exact.capacity(), std::size_t(1u << 16));
	}

	// Past the largest power of two a size_t holds, `result <<= 1` wrapped to
	// zero and the constructor never returned. SampleFrameRingBuffer::nextPowerOfTwo
	// already refuses such a value; this ring must refuse it too.
	void refusesACapacityThatCannotBeRoundedUp()
	{
		const auto beyondLargestPowerOfTwo = (std::numeric_limits<std::size_t>::max() >> 1) + 2;
		QVERIFY_EXCEPTION_THROWN({ InputChannelRing ring(beyondLargestPowerOfTwo, 2); },
			std::length_error);
	}

	// capacity * maxChannels wrapped, so storage was allocated too small and
	// every write went out of bounds.
	void refusesAStorageSizeThatOverflows()
	{
		const auto hugeChannels = 1 << 20;
		const auto framesSoStorageOverflows = std::numeric_limits<std::size_t>::max() / hugeChannels + 2;
		QVERIFY_EXCEPTION_THROWN({ InputChannelRing ring(framesSoStorageOverflows, 2, hugeChannels); },
			std::length_error);
	}

	// The consumer sized its buffer from channels() == 2, then the producer adopted
	// width 8 and wrote. read() picks the width itself, so without a capacity it wrote
	// 4 * 8 floats into the 8 the consumer owns.
	void readNeverWritesPastTheConsumersBufferAfterAWidthChange()
	{
		InputChannelRing ring(16, 2, 8);
		QCOMPARE(ring.channels(), 2);
		const std::size_t frames = 4;
		const auto dstFloats = frames * static_cast<std::size_t>(ring.channels());

		QVERIFY(produceFrames(ring, 8, frames));

		// The first dstFloats floats are the consumer's buffer, the rest is a guard.
		std::vector<float> dst(frames * static_cast<std::size_t>(ring.maxChannels()), Sentinel);
		int width = 0;
		const auto got = readInto(ring, dst.data(), dstFloats, frames, &width);

		QCOMPARE(width, 8);
		QCOMPARE(got, std::size_t(1));
		QVERIFY(isUntouched(dst, dstFloats));
		QVERIFY(holdsCountingValues(dst, 8, 1.f));

		// The frames that did not fit are still in the ring.
		QCOMPARE(ring.available(), std::size_t(3));
		std::vector<float> rest(3 * 8, Sentinel);
		const auto gotRest = readInto(ring, rest.data(), rest.size(), 3, &width);
		QCOMPARE(gotRest, std::size_t(3));
		QVERIFY(holdsCountingValues(rest, rest.size(), 9.f));
	}

	// Less than one whole frame of room: nothing is read and nothing is written.
	void readOfLessThanOneFrameTakesNothing()
	{
		InputChannelRing ring(16, 2, 8);
		QVERIFY(produceFrames(ring, 8, 1));

		std::vector<float> dst(8, Sentinel);
		int width = 0;
		const auto got = readInto(ring, dst.data(), 7, 1, &width);

		QCOMPARE(got, std::size_t(0));
		QVERIFY(isUntouched(dst, 0));
		QCOMPARE(ring.available(), std::size_t(1));
	}

	// Cluster 5310 (port): available() sampled the write position before the
	// read position, so a producer+consumer step landing between the loads
	// (replayed here by the availableObserving seam) made the unsigned
	// subtraction wrap to a near-maximum count. After the step the ring is
	// empty, so the observed count must be 0, never a huge wrapped value.
	// Port adaptation: this branch's read() is capacity-aware
	// (cluster new-p18-35), so the seam hook passes the destination size in
	// floats instead of the old frames-only signature.
	void availableDoesNotUnderflowBetweenItsLoads()
	{
		InputChannelRing ring{64, 2};
		const std::vector<float> first(20, 0.5f);
		const std::vector<float> more(20, 0.25f);
		QCOMPARE(ring.writeBlock(first.data(), 2, 10), std::size_t{10});

		std::vector<float> scratch(40, 0.f);
		const auto observed = ring.availableObserving([&ring, &more, &scratch] {
			ring.writeBlock(more.data(), 2, 10);
			ring.read(scratch.data(), scratch.size(), scratch.size() / 2);
		});
		QCOMPARE(observed, std::size_t{0});
		QCOMPARE(ring.available(), std::size_t{0});

		// Quiescent counts stay exact.
		QCOMPARE(ring.writeBlock(first.data(), 2, 7), std::size_t{7});
		QCOMPARE(ring.available(), std::size_t{7});
		QCOMPARE(ring.read(scratch.data(), scratch.size(), 7), std::size_t{7});
		QCOMPARE(ring.available(), std::size_t{0});
	}

	// Cluster 5310 (port), several producer/consumer cycles between the loads:
	// the observed count must stay within the ring's capacity (and here the
	// hook leaves the ring drained, so it is exactly 0).
	void availableStaysWithinCapacityBetweenItsLoads()
	{
		InputChannelRing ring{64, 2};
		const std::vector<float> first(20, 0.5f);
		const std::vector<float> more(16, 0.25f);
		QCOMPARE(ring.writeBlock(first.data(), 2, 10), std::size_t{10});

		std::vector<float> scratch(128, 0.f);
		const auto observed = ring.availableObserving([&ring, &more, &scratch] {
			for (int cycle = 0; cycle < 5; ++cycle)
			{
				ring.writeBlock(more.data(), 2, 8);
				ring.read(scratch.data(), scratch.size(), scratch.size() / 2);
			}
		});
		QVERIFY(observed <= ring.capacity());
		QCOMPARE(observed, std::size_t{0});
		QCOMPARE(ring.available(), std::size_t{0});
	}
};

QTEST_GUILESS_MAIN(InputChannelRingTest)
#include "InputChannelRingTest.moc"
