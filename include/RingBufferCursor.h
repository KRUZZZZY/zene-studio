// Copyright (c) 2026 Zene Studio contributors
// SPDX-License-Identifier: GPL-2.0-or-later

//! Cluster new-p16-193: the cursor and span arithmetic of RingBuffer as pure,
//! allocation-free functions. Every sum is done in std::size_t against the
//! distance to the wrap point, so none of it can wrap even when the capacity
//! is above UINT_MAX, and it can be tested with synthetic capacities without
//! allocating them.

#ifndef LMMS_RING_BUFFER_CURSOR_H
#define LMMS_RING_BUFFER_CURSOR_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace lmms::ringbuffer
{

//! Moves a cursor (position < size) forwards by `amount` frames modulo `size`.
inline std::size_t advanceCursor(std::size_t position, std::uint64_t amount, std::size_t size)
{
	const auto step = static_cast<std::size_t>(amount % size);
	const std::size_t untilWrap = size - position;
	return step < untilWrap ? position + step : step - untilWrap;
}

//! Moves a cursor (position < size) backwards by `amount` frames modulo `size`.
inline std::size_t rewindCursor(std::size_t position, std::uint64_t amount, std::size_t size)
{
	const auto step = static_cast<std::size_t>(amount % size);
	return position >= step ? position - step : size - (step - position);
}

//! Moves a cursor by a signed offset; the full int64 range is valid.
inline std::size_t offsetCursor(std::size_t position, std::int64_t offset, std::size_t size)
{
	if (offset >= 0) { return advanceCursor(position, static_cast<std::uint64_t>(offset), size); }
	const auto magnitude = static_cast<std::uint64_t>(-(offset + 1)) + 1;
	return rewindCursor(position, magnitude, size);
}

//! A run of `length` frames starting at a cursor, split at the wrap point.
struct Span
{
	std::size_t first;  //!< frames from the cursor up to the end of the buffer
	std::size_t second; //!< frames that continue at the start of the buffer
};

//! Splits a run of `length` frames (length <= size) at the wrap point,
//! comparing against the distance to the end instead of summing.
inline Span splitSpan(std::size_t position, std::size_t length, std::size_t size)
{
	const std::size_t untilWrap = size - position;
	return length <= untilWrap ? Span{length, 0} : Span{untilWrap, length - untilWrap};
}

//! The checked total size in frames: requested + period. Throws
//! std::length_error if the sum overflows the frame-count type, if the bytes
//! needed exceed the address space, or if the result is empty or smaller than
//! one period. Runs before any buffer is freed, so a rejected resize keeps the
//! old data.
template<typename FrameCount>
std::size_t checkedBufferSize(FrameCount requested, FrameCount period, std::size_t frameBytes)
{
	if (requested > std::numeric_limits<FrameCount>::max() - period)
	{
		throw std::length_error("RingBuffer size plus period exceeds the frame-count range");
	}

	const FrameCount total = requested + period;
	if (frameBytes != 0 && total > std::numeric_limits<std::size_t>::max() / frameBytes)
	{
		throw std::length_error("RingBuffer allocation size exceeds the addressable range");
	}
	if (total == 0 || total < period)
	{
		throw std::length_error("RingBuffer must hold at least one period");
	}
	return static_cast<std::size_t>(total);
}

} // namespace lmms::ringbuffer

#endif // LMMS_RING_BUFFER_CURSOR_H
