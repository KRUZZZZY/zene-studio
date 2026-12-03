// Copyright (c) 2026 Zene Studio contributors
// SPDX-License-Identifier: GPL-2.0-or-later

//! Cluster new-p16-193: RingBuffer cursor and span arithmetic must not wrap.
//! The position was a 32-bit unsigned and write offsets were summed with it
//! before the modulo, so a buffer above UINT_MAX frames (or an offset near the
//! top of the frame-count type) landed at the wrong place or past the
//! allocation. The pure helpers are tested with synthetic capacities above
//! UINT_MAX (nothing that large is allocated); the real RingBuffer is tested
//! through its public API.

#include <QtTest>

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include "AudioEngine.h"
#include "Engine.h"
#include "RingBuffer.h"
#include "RingBufferCursor.h"
#include "SampleFrame.h"

using namespace lmms;

namespace
{

constexpr std::size_t kBig = 6'000'000'007ull; // above UINT_MAX
constexpr std::size_t kOddSize = 1'000'003;    // not a power of two

SampleFrame frameOf(float v) { return SampleFrame(v, -v); }

bool sameFrame(const SampleFrame& f, float v) { return f.left() == v && f.right() == -v; }

} // namespace

class RingBufferCursorTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();

	void advanceCursorDoesNotWrapAboveUintMax();
	void advanceCursorReducesHugeAmounts();
	void offsetCursorHandlesNegativeAndExtremeOffsets();
	void splitSpanComparesAgainstTheDistanceToTheEnd();
	void checkedBufferSizeRejectsOverflowAndEmpty();
	void checkedBufferSizeAcceptsNormalSizes();

	void writeWithOffsetNearFrameCountMaxLandsModuloSize();
	void writeAddingWithHugeOffsetLandsModuloSize();
	void popAcrossTheWrapPointReturnsTheWholePeriod();
	void rejectedResizeKeepsTheOldData();
};

void RingBufferCursorTest::initTestCase()
{
	Engine::init(true);
	QVERIFY(Engine::audioEngine() != nullptr);
}

void RingBufferCursorTest::cleanupTestCase()
{
	Engine::destroy();
}

void RingBufferCursorTest::advanceCursorDoesNotWrapAboveUintMax()
{
	// position near the end of a buffer larger than UINT_MAX
	QCOMPARE(ringbuffer::advanceCursor(kBig - 1, 1, kBig), std::size_t{0});
	QCOMPARE(ringbuffer::advanceCursor(kBig - 1, 2, kBig), std::size_t{1});
	QCOMPARE(ringbuffer::advanceCursor(kBig - 5, 256, kBig), std::size_t{251});
	// a position above UINT_MAX must be kept whole
	const std::size_t pos = std::size_t{5'000'000'000ull};
	QCOMPARE(ringbuffer::advanceCursor(pos, 100, kBig), pos + 100);
	// a capacity near SIZE_MAX: position + step would wrap in size_t
	const std::size_t huge = std::numeric_limits<std::size_t>::max() - 10;
	QCOMPARE(ringbuffer::advanceCursor(huge - 1, 5, huge), std::size_t{4});
}

void RingBufferCursorTest::advanceCursorReducesHugeAmounts()
{
	const std::uint64_t top = std::numeric_limits<std::uint64_t>::max();
	const auto expected = static_cast<std::size_t>(
		(static_cast<unsigned __int128>(3) + top) % kOddSize);
	QCOMPARE(ringbuffer::advanceCursor(3, top, kOddSize), expected);
}

void RingBufferCursorTest::offsetCursorHandlesNegativeAndExtremeOffsets()
{
	QCOMPARE(ringbuffer::offsetCursor(0, -1, kBig), kBig - 1);
	QCOMPARE(ringbuffer::offsetCursor(10, -10, kBig), std::size_t{0});
	QCOMPARE(ringbuffer::offsetCursor(10, -11, kBig), kBig - 1);
	const std::int64_t lowest = std::numeric_limits<std::int64_t>::min();
	const __int128 reference = ((static_cast<__int128>(7) + lowest) % static_cast<__int128>(kOddSize)
		+ static_cast<__int128>(kOddSize)) % static_cast<__int128>(kOddSize);
	QCOMPARE(ringbuffer::offsetCursor(7, lowest, kOddSize), static_cast<std::size_t>(reference));
	const std::int64_t highest = std::numeric_limits<std::int64_t>::max();
	const auto forward = static_cast<std::size_t>((static_cast<__int128>(7) + highest) % kOddSize);
	QCOMPARE(ringbuffer::offsetCursor(7, highest, kOddSize), forward);
}

void RingBufferCursorTest::splitSpanComparesAgainstTheDistanceToTheEnd()
{
	auto span = ringbuffer::splitSpan(kBig - 4, 256, kBig);
	QCOMPARE(span.first, std::size_t{4});
	QCOMPARE(span.second, std::size_t{252});
	span = ringbuffer::splitSpan(100, 256, kBig);
	QCOMPARE(span.first, std::size_t{256});
	QCOMPARE(span.second, std::size_t{0});
	// position + length would wrap in size_t here
	const std::size_t huge = std::numeric_limits<std::size_t>::max() - 10;
	span = ringbuffer::splitSpan(huge - 3, huge, huge);
	QCOMPARE(span.first, std::size_t{3});
	QCOMPARE(span.second, huge - 3);
}

void RingBufferCursorTest::checkedBufferSizeRejectsOverflowAndEmpty()
{
	using Frames = std::uint64_t;
	const Frames max = std::numeric_limits<Frames>::max();
	QVERIFY_EXCEPTION_THROWN(ringbuffer::checkedBufferSize<Frames>(max, 1, 16), std::length_error);
	QVERIFY_EXCEPTION_THROWN(ringbuffer::checkedBufferSize<Frames>(max - 255, 256, 16), std::length_error);
	// bytes needed exceed the address space
	QVERIFY_EXCEPTION_THROWN(ringbuffer::checkedBufferSize<Frames>(max / 2, 256, 16), std::length_error);
	QVERIFY_EXCEPTION_THROWN(ringbuffer::checkedBufferSize<Frames>(0, 0, 16), std::length_error);
	// 32-bit frame counts
	using Small = std::uint32_t;
	QVERIFY_EXCEPTION_THROWN(
		ringbuffer::checkedBufferSize<Small>(std::numeric_limits<Small>::max() - 10, 256, 16),
		std::length_error);
}

void RingBufferCursorTest::checkedBufferSizeAcceptsNormalSizes()
{
	QCOMPARE(ringbuffer::checkedBufferSize<std::uint64_t>(1000, 256, 16), std::size_t{1256});
	QCOMPARE(ringbuffer::checkedBufferSize<std::uint64_t>(0, 256, 16), std::size_t{256});
}

void RingBufferCursorTest::writeWithOffsetNearFrameCountMaxLandsModuloSize()
{
	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
	RingBuffer rb(static_cast<f_cnt_t>(kOddSize - fpp));
	rb.movePosition(std::int64_t{3});

	SampleFrame marker = frameOf(0.5f);
	const f_cnt_t offset = std::numeric_limits<f_cnt_t>::max();
	rb.write(&marker, offset, 1);

	const auto expected = static_cast<std::int64_t>(
		(static_cast<unsigned __int128>(offset) + 0) % kOddSize);
	SampleFrame out;
	rb.read(&out, expected, 1);
	QVERIFY2(sameFrame(out, 0.5f), "write with a huge offset must land at (position + offset) % size");
}

void RingBufferCursorTest::writeAddingWithHugeOffsetLandsModuloSize()
{
	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
	RingBuffer rb(static_cast<f_cnt_t>(kOddSize - fpp));
	rb.movePosition(std::int64_t{5});

	SampleFrame marker = frameOf(0.25f);
	const f_cnt_t offset = std::numeric_limits<f_cnt_t>::max() - 1;
	rb.writeAdding(&marker, offset, 1);
	rb.writeAdding(&marker, offset, 1);

	const auto expected = static_cast<std::int64_t>(
		(static_cast<unsigned __int128>(offset)) % kOddSize);
	SampleFrame out;
	rb.read(&out, expected, 1);
	QVERIFY2(sameFrame(out, 0.5f), "writeAdding with a huge offset must land at (position + offset) % size");
}

void RingBufferCursorTest::popAcrossTheWrapPointReturnsTheWholePeriod()
{
	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
	QVERIFY(fpp >= 4);
	RingBuffer rb(static_cast<f_cnt_t>(kOddSize - fpp));
	rb.movePosition(static_cast<std::int64_t>(kOddSize - 3)); // 3 frames before the wrap

	std::vector<SampleFrame> in(fpp);
	for (f_cnt_t i = 0; i < fpp; ++i) { in[i] = frameOf(static_cast<float>(i + 1)); }
	rb.write(in.data(), f_cnt_t{0}, fpp);

	std::vector<SampleFrame> out(fpp);
	rb.pop(out.data());
	for (f_cnt_t i = 0; i < fpp; ++i)
	{
		QVERIFY2(sameFrame(out[i], static_cast<float>(i + 1)), "pop lost a frame across the wrap point");
	}
	// popped frames are cleared and the position moved on by one period
	rb.movePosition(-static_cast<std::int64_t>(fpp));
	rb.read(out.data(), std::int64_t{0}, fpp);
	for (f_cnt_t i = 0; i < fpp; ++i) { QVERIFY(sameFrame(out[i], 0.0f)); }
}

void RingBufferCursorTest::rejectedResizeKeepsTheOldData()
{
	RingBuffer rb(static_cast<f_cnt_t>(1000));
	SampleFrame marker = frameOf(0.75f);
	rb.write(&marker, f_cnt_t{10}, 1);

	QVERIFY_EXCEPTION_THROWN(rb.changeSize(std::numeric_limits<f_cnt_t>::max()), std::length_error);
	QVERIFY_EXCEPTION_THROWN(rb.changeSize(std::numeric_limits<float>::infinity()), std::invalid_argument);

	SampleFrame out;
	rb.read(&out, std::int64_t{10}, 1);
	QVERIFY2(sameFrame(out, 0.75f), "a rejected resize must keep the old buffer and its data");
}

QTEST_GUILESS_MAIN(RingBufferCursorTest)

#include "RingBufferCursorTest.moc"
