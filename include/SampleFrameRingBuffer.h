/*
 * SampleFrameRingBuffer.h - lock-free single-producer/single-consumer ring
 *                           buffer of stereo sample frames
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

#ifndef LMMS_SAMPLE_FRAME_RING_BUFFER_H
#define LMMS_SAMPLE_FRAME_RING_BUFFER_H

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include "SampleFrame.h"

namespace lmms
{


//! Lock-free SPSC ring buffer of stereo SampleFrame blocks.
/*!
 * The stereo sibling of RecordRingBuffer.h, for the paths that stage
 * interleaved stereo input rather than one demuxed mono channel.
 *
 * The storage is allocated exactly once, in the constructor, which must run
 * off the audio thread. From then on:
 *
 * - the producer side (writeBlock()) performs **no allocation, no locking and
 *   no syscalls** - it stores sample frames and updates one producer-owned
 *   atomic index;
 * - the consumer side (read()) owns the other atomic index;
 * - both indices are monotonically increasing 64-bit frame counters, masked
 *   to the power-of-two capacity, so wraparound is handled by unsigned
 *   arithmetic.
 *
 * Overflow policy: drop-newest. Frames that do not fit in one call are
 * rejected and counted in overflowCount(); unread data is never overwritten,
 * the producer never blocks and the memory footprint never grows. A producer
 * that must not lose frames retries the rejected tail.
 */
class SampleFrameRingBuffer
{
public:
	//! Allocates storage for at least \a minCapacityFrames frames.
	explicit SampleFrameRingBuffer(std::size_t minCapacityFrames) :
		m_capacity(nextPowerOfTwo(minCapacityFrames)),
		m_mask(m_capacity - 1),
		m_data(m_capacity)
	{
	}

	SampleFrameRingBuffer(const SampleFrameRingBuffer&) = delete;
	SampleFrameRingBuffer& operator=(const SampleFrameRingBuffer&) = delete;

	//! Producer: append \a frames frames from \a src. Returns the number of
	//! frames actually written; the remainder is rejected and counted (see the
	//! class comment). Realtime-safe: no allocation, no locks, no syscalls.
	std::size_t writeBlock(const SampleFrame* src, std::size_t frames) noexcept
	{
		if (src == nullptr || frames == 0) { return 0; }
		const auto writePos = m_writePos.load(std::memory_order_relaxed);
		const auto readPos = m_readPos.load(std::memory_order_acquire);
		const auto freeFrames = m_capacity - static_cast<std::size_t>(writePos - readPos);
		const auto toWrite = std::min(frames, freeFrames);
		for (std::size_t i = 0; i < toWrite; ++i)
		{
			m_data[(writePos + i) & m_mask] = src[i];
		}
		m_writePos.store(writePos + toWrite, std::memory_order_release);
		if (toWrite < frames)
		{
			m_overflow.fetch_add(frames - toWrite, std::memory_order_relaxed);
		}
		return toWrite;
	}

	//! Consumer: read up to \a frames frames into \a dst. Returns the number
	//! of frames read (0 when empty, or when \a dst is null - nothing is
	//! consumed then, so the frames stay queued).
	std::size_t read(SampleFrame* dst, std::size_t frames) noexcept
	{
		if (dst == nullptr || frames == 0) { return 0; }
		const auto readPos = m_readPos.load(std::memory_order_relaxed);
		const auto writePos = m_writePos.load(std::memory_order_acquire);
		const auto available = writePos - readPos;
		const auto toRead = std::min(frames, static_cast<std::size_t>(available));
		for (std::size_t i = 0; i < toRead; ++i)
		{
			dst[i] = m_data[(readPos + i) & m_mask];
		}
		m_readPos.store(readPos + toRead, std::memory_order_release);
		return toRead;
	}

	//! Frames currently available for the consumer.
	std::size_t available() const noexcept { return availableObserving([] {}); }

	//! available(), running \a betweenLoads between its first two index loads: the
	//! deterministic test seam that replays a producer/consumer step landing
	//! there. \a betweenLoads must be realtime-safe when called from the
	//! audio thread; available() passes an empty one.
	//!
	//! The read position is loaded first: both indices only move forward, so
	//! the sampled write position cannot be older than the sampled read
	//! position. The read position is then loaded again; while it is unchanged
	//! the difference is the exact count at the write load. If the consumer
	//! moved, a fresh write position is paired with the newest read position
	//! and the result is clamped to capacity(), so a step landing anywhere in
	//! the snapshot can neither wrap the unsigned subtraction nor report more
	//! than the ring can hold. Bounded work (at most four loads): no allocation,
	//! no locking, no waiting.
	template<typename BetweenLoads>
	std::size_t availableObserving(BetweenLoads&& betweenLoads) const noexcept
	{
		const auto readPos = m_readPos.load(std::memory_order_acquire);
		betweenLoads();
		const auto writePos = m_writePos.load(std::memory_order_acquire);
		const auto rereadPos = m_readPos.load(std::memory_order_acquire);
		if (rereadPos == readPos)
		{
			// The consumer did not move across the snapshot: this difference
			// was the available count when writePos was loaded.
			const auto count = writePos >= readPos ?
				static_cast<std::size_t>(writePos - readPos) : std::size_t{0};
			return std::min(count, m_capacity);
		}
		const auto latestWritePos = m_writePos.load(std::memory_order_acquire);
		const auto count = latestWritePos > rereadPos ?
			static_cast<std::size_t>(latestWritePos - rereadPos) : std::size_t{0};
		return std::min(count, m_capacity);
	}

	std::size_t capacity() const noexcept { return m_capacity; }

	//! Total number of frames dropped by the producer so far.
	std::uint64_t overflowCount() const noexcept
	{
		return m_overflow.load(std::memory_order_relaxed);
	}

	//! Discard all buffered frames, keeping the overflow counter: that count is
	//! the frames dropped over the ring's life (AudioEngine::inputFramesDropped()),
	//! not per capture session. Only valid while neither producer nor consumer is
	//! running.
	void discardStaged() noexcept
	{
		m_readPos.store(m_writePos.load(std::memory_order_acquire), std::memory_order_release);
	}

	//! Discard all buffered frames and clear the overflow counter. Only valid
	//! while neither producer nor consumer is running.
	void reset() noexcept
	{
		const auto writePos = m_writePos.load(std::memory_order_acquire);
		m_readPos.store(writePos, std::memory_order_release);
		m_overflow.store(0, std::memory_order_relaxed);
	}

private:
	static std::size_t nextPowerOfTwo(std::size_t value)
	{
		// Past the largest power of two a size_t holds, `result <<= 1` wraps to 0 and never ends.
		if (value > (std::numeric_limits<std::size_t>::max() >> 1) + 1)
		{
			throw std::length_error("ring capacity cannot be rounded up to a power of two");
		}
		std::size_t result = 1;
		while (result < value) { result <<= 1; }
		return result;
	}

	const std::size_t m_capacity;
	const std::size_t m_mask;

	std::vector<SampleFrame> m_data;

	// One cache line each: the producer and the consumer only ever write
	// their own index.
	alignas(64) std::atomic<std::uint64_t> m_writePos{0};
	alignas(64) std::atomic<std::uint64_t> m_readPos{0};
	alignas(64) std::atomic<std::uint64_t> m_overflow{0};
} ;


} // namespace lmms

#endif // LMMS_SAMPLE_FRAME_RING_BUFFER_H
