/*
 * InputChannelRing.h - lock-free SPSC ring buffer of INTERLEAVED input frames
 *                      whose channel count is part of the ring (0.3.0, feature
 *                      row 64 "Arbitrary input count / multiple simultaneous
 *                      inputs").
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

#ifndef LMMS_INPUT_CHANNEL_RING_H
#define LMMS_INPUT_CHANNEL_RING_H

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace lmms
{


//! Lock-free SPSC ring buffer of interleaved input frames, N channels wide.
/*!
 * WHY THIS EXISTS. The engine's capture staging ring
 * (include/SampleFrameRingBuffer.h) stores SampleFrame - which is exactly two
 * floats (include/SampleFrame.h's m_samples is std::array<sample_t, 2>), so the
 * whole engine input path is stereo by construction. Feature row 64 asks for an
 * ARBITRARY input count: an interface with eight inputs must be able to feed
 * eight record routes. The width therefore has to travel with the samples, and
 * it cannot travel in a SampleFrame; this ring is where it does.
 *
 * THE PROPERTIES ARE THE PROGRAMME'S PRECEDENT (include/SampleFrameRingBuffer.h,
 * include/RecordRingBuffer.h), not a new contract:
 *  - the storage is allocated exactly once, in the constructor, which must run
 *    off the audio thread and off the capture thread;
 *  - the producer side (writeBlock) performs no allocation, no locking and no
 *    syscalls - it copies samples and updates one producer-owned atomic index;
 *  - the consumer side (read) owns the other atomic index;
 *  - both indices are monotonically increasing 64-bit FRAME counters masked to
 *    the power-of-two capacity, so wraparound is unsigned arithmetic;
 *  - overflow policy is drop-newest: frames that do not fit are discarded and
 *    counted in overflowCount(); unread data is never overwritten and the
 *    producer never blocks.
 *
 * The one difference from SampleFrameRingBuffer is that the element is
 * `channels()` floats rather than one SampleFrame. The STORAGE is sized for
 * `maxChannels`; the WIDTH is the producer's, adopted by adoptWidth() only while
 * the ring is empty (BUGS_FOUND 11.9: the width used to be fixed at the storage's
 * 128 channels, so every real device's 1..32-channel block was refused). The
 * consumer reads the width after the write index, so it never reads frames of
 * one width as another.
 */
class InputChannelRing
{
public:
	//! Allocates storage for at least \a minCapacityFrames frames of
	//! \a channels channels each. Must run off the audio thread.
	//! \a maxChannels (default: \a channels) sizes the storage for the widest block the
	//! ring can ever carry.
	InputChannelRing(std::size_t minCapacityFrames, int channels, int maxChannels = 0) :
		m_capacity(nextPowerOfTwo(minCapacityFrames == 0 ? 1 : minCapacityFrames)),
		m_mask(m_capacity - 1),
		m_maxChannels(std::max(channels < 1 ? 1 : channels, maxChannels)),
		m_channels(channels < 1 ? 1 : channels),
		m_data(storageSize(m_capacity, std::max(channels < 1 ? 1 : channels, maxChannels)))
	{
	}

	/*! Producer: make \a channels the ring's width. True when it already is, or when the
	 *  ring is EMPTY and \a channels fits the storage - a width change between blocks that
	 *  are still unread would rotate the channels of the unread ones, so it is refused.
	 *  The width is stored before any frame of that width is published (writeBlock's
	 *  release), and read() loads it after the write index. Realtime-safe. */
	bool adoptWidth(int channels) noexcept
	{
		if (channels == m_channels.load(std::memory_order_relaxed)) { return true; }
		if (channels < 1 || channels > m_maxChannels || available() != 0) { return false; }
		m_channels.store(channels, std::memory_order_relaxed);
		return true;
	}

	InputChannelRing(const InputChannelRing&) = delete;
	InputChannelRing& operator=(const InputChannelRing&) = delete;

	//! Producer: append \a frames interleaved frames. Returns the number of
	//! frames actually written; the rest are dropped and counted. The ring's
	//! own channel count wins: a block with a different width is REFUSED
	//! whole (0 returned), because re-interpreting it would silently rotate
	//! the channels. Realtime-safe.
	std::size_t writeBlock(const float* interleaved, int channels, std::size_t frames) noexcept
	{
		if (interleaved == nullptr || frames == 0) { return 0; }
		if (channels != m_channels.load(std::memory_order_relaxed)) { return 0; }

		const auto writePos = m_writePos.load(std::memory_order_relaxed);
		const auto readPos = m_readPos.load(std::memory_order_acquire);
		const auto freeFrames = m_capacity - static_cast<std::size_t>(writePos - readPos);
		const auto toWrite = std::min(frames, freeFrames);
		const auto width = static_cast<std::size_t>(channels);
		for (std::size_t frame = 0; frame < toWrite; ++frame)
		{
			const auto dstBase = ((writePos + frame) & m_mask) * width;
			const auto srcBase = frame * width;
			for (std::size_t channel = 0; channel < width; ++channel)
			{
				m_data[dstBase + channel] = interleaved[srcBase + channel];
			}
		}
		m_writePos.store(writePos + toWrite, std::memory_order_release);
		if (toWrite < frames)
		{
			m_overflow.fetch_add(frames - toWrite, std::memory_order_relaxed);
		}
		return toWrite;
	}

	//! Consumer: read up to \a frames frames into \a dst, which holds \a dstFloats
	//! floats. Returns the number of frames read: only whole frames that fit in
	//! \a dstFloats are read, and the rest stay in the ring. The width is the
	//! ring's at the time of the read, which the caller cannot know beforehand (the
	//! producer may adoptWidth() a wider one between the caller's channels() and this
	//! call), so the bound is the destination's size, not channels() (cluster
	//! new-p18-35). Realtime-safe (it runs on the render thread, where the same rule
	//! holds). \a width, when given, receives the width the frames were read at.
	std::size_t read(float* dst, std::size_t dstFloats, std::size_t frames, int* width = nullptr) noexcept
	{
		if (dst == nullptr) { return 0; }
		const auto readPos = m_readPos.load(std::memory_order_relaxed);
		const auto writePos = m_writePos.load(std::memory_order_acquire);
		// AFTER the write index: the width that was stored before these frames were
		// published (adoptWidth only changes it while the ring is empty).
		const int channels = m_channels.load(std::memory_order_relaxed);
		if (width != nullptr) { *width = channels; }
		const auto available = writePos - readPos;
		const auto widthFloats = static_cast<std::size_t>(channels);
		const auto toRead = std::min({ frames, static_cast<std::size_t>(available), dstFloats / widthFloats });
		for (std::size_t frame = 0; frame < toRead; ++frame)
		{
			const auto srcBase = ((readPos + frame) & m_mask) * widthFloats;
			const auto dstBase = frame * widthFloats;
			for (std::size_t channel = 0; channel < widthFloats; ++channel)
			{
				dst[dstBase + channel] = m_data[srcBase + channel];
			}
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

	int channels() const noexcept { return m_channels.load(std::memory_order_relaxed); }
	int maxChannels() const noexcept { return m_maxChannels; }
	std::size_t capacity() const noexcept { return m_capacity; }

	//! Total number of frames dropped by the producer so far.
	std::uint64_t overflowCount() const noexcept
	{
		return m_overflow.load(std::memory_order_relaxed);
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

	//! Frames x channels; a product that wraps would size the storage too small,
	//! so every later write landed out of bounds. SampleFrameRingBuffer's
	//! storage is one element per frame, which is why only this ring needs it.
	static std::size_t storageSize(std::size_t capacity, int maxChannels)
	{
		const auto width = static_cast<std::size_t>(maxChannels);
		if (width != 0 && capacity > std::numeric_limits<std::size_t>::max() / width)
		{
			throw std::length_error("ring storage size overflows size_t");
		}
		return capacity * width;
	}

	const std::size_t m_capacity;
	const std::size_t m_mask;
	const int m_maxChannels;
	std::atomic<int> m_channels;

	std::vector<float> m_data;

	// One cache line each: the producer and the consumer only ever write
	// their own index.
	alignas(64) std::atomic<std::uint64_t> m_writePos{0};
	alignas(64) std::atomic<std::uint64_t> m_readPos{0};
	alignas(64) std::atomic<std::uint64_t> m_overflow{0};
} ;


} // namespace lmms

#endif // LMMS_INPUT_CHANNEL_RING_H
