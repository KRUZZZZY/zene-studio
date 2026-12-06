/*
 * RetroAudioRing.h - bounded ring of the most recent AUDIO frames, off by
 *                    default, single producer / single consumer: the audio
 *                    counterpart of include/RetroMidiRing.h (0.3.0, feature
 *                    row 16 "Retrospective audio capture").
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

#ifndef LMMS_RETRO_AUDIO_RING_H
#define LMMS_RETRO_AUDIO_RING_H

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>

#include "SampleFrame.h"

namespace lmms
{


//! Bounded ring of the most recent AUDIO frames; single producer, single
//! consumer.
/*!
 * The properties are copied from RetroMidiRing, which itself copies them from
 * RecordRingBuffer, the programme's precedent (include/RecordRingBuffer.h):
 * storage allocated exactly once in the constructor, which must run off the
 * audio thread; one producer-owned head; release/acquire hand-off; a monotonic
 * counter for what was lost; no locks, no syscalls, no allocation and O(1) work
 * per frame on the producer path.
 *
 * The two properties that matter for AUDIO, and why they are not the MIDI
 * ring's:
 *
 *  - the element is a SampleFrame (two floats, include/SampleFrame.h), so the
 *    window is 8 bytes per frame and the capacity is a FRAME count. The point
 *    of retrospective capture on the audio side is the seconds you played
 *    before you pressed record, so the default capacity is expressed in
 *    seconds at 48 kHz (see RetroAudioCapture::DefaultCapacityFrames);
 *  - the policy is drop-OLDEST, exactly as the MIDI ring's: the producer owns
 *    one monotonically increasing head and overwrites slot (head & mask), so
 *    the ring always holds the most recent capacity() frames and the consumer
 *    clamps the window it may read to the last capacity() frames by arithmetic.
 *
 * The consumer's copy is guarded by a publication sequence, so a copy is never
 * torn even while the producer is running (see copyOut()).
 */
class RetroAudioRing
{
public:
	//! True when this target serves a \a T atomic lock-free. The producer path
	//! below (push(), dropPeriod(), discardRetained()) touches a 64-bit head, a
	//! 64-bit publication sequence, three 64-bit counters, a 32-bit snapshot
	//! epoch and acknowledgement, and a pending flag; where any of those is not
	//! lock-free, the standard library may serve the operation with an internal
	//! lock - and push() runs on the audio thread (cluster new-p10-333).
	template <typename T>
	static constexpr bool atomicOfTypeIsLockFree() noexcept
	{
		return std::atomic<T>::is_always_lock_free;
	}

	//! True when every atomic the producer path touches is lock-free. Checked by
	//! the static_assert after this class, so a target that would lock on the
	//! audio thread does not build.
	static constexpr bool producerCountersAreLockFree() noexcept
	{
		return atomicOfTypeIsLockFree<std::uint64_t>() && atomicOfTypeIsLockFree<std::uint32_t>()
				&& atomicOfTypeIsLockFree<bool>();
	}

	//! Allocates storage for at least \a minCapacityFrames frames, rounded up
	//! to a power of two. Must run off the audio thread.
	explicit RetroAudioRing(std::size_t minCapacityFrames) :
		m_capacity(nextPowerOfTwo(minCapacityFrames == 0 ? 1 : minCapacityFrames)),
		m_mask(m_capacity - 1),
		m_slots(std::make_unique<SampleFrame[]>(m_capacity))
	{
	}

	RetroAudioRing(const RetroAudioRing&) = delete;
	RetroAudioRing& operator=(const RetroAudioRing&) = delete;

	//! Producer: record \a count frames. Returns the number of frames stored
	//! (0 when a snapshot is in flight). Realtime-safe: no allocation, no lock,
	//! no syscall, O(frames); one relaxed atomic load on the fast path.
	std::size_t push(const SampleFrame* frames, std::size_t count) noexcept
	{
		if (frames == nullptr || count == 0)
		{
			return 0;
		}
		if (m_snapshotPending.load(std::memory_order_relaxed))
		{
			m_pausedDrops.fetch_add(static_cast<std::uint64_t>(count), std::memory_order_relaxed);
			m_writerAck.store(m_snapshotEpoch.load(std::memory_order_acquire),
				std::memory_order_release);
			return 0;
		}

		const auto head = m_head.load(std::memory_order_relaxed);
		const auto sequence = m_sequence.load(std::memory_order_relaxed);
		m_sequence.store(sequence + 1, std::memory_order_relaxed);  // odd: writing
		// The odd sequence is visible before any slot write (a release store alone
		// lets the slot writes move ahead of it).
		std::atomic_thread_fence(std::memory_order_release);
		for (std::size_t i = 0; i < count; ++i)
		{
			m_slots[(head + i) & m_mask] = frames[i];
		}
		m_head.store(head + count, std::memory_order_release);
		if (head + count > m_capacity)
		{
			// The part of the window that fell out of the past. Counted per
			// frame, because for audio the LOST TIME is the honest unit - and
			// counted BEFORE the even sequence is published, so a reader that
			// accepts the frames this period published is covered by the same
			// boundary as their loss (cluster new-p14-242).
			const auto lost = std::min<std::uint64_t>(count, head + count - m_capacity);
			m_overwritten.fetch_add(lost, std::memory_order_relaxed);
		}
		m_sequence.store(sequence + 2, std::memory_order_release);  // even: consistent
#ifdef LMMS_TESTING
		notifyPublishTestHook();  // a reader can copy this period from here on
#endif
		return count;
	}

#ifdef LMMS_TESTING
	//! Test seam (cluster new-p14-242): called by push() at the instant a period
	//! is published - slots written, head stored, the even sequence visible to a
	//! consumer - so a test can observe exactly what a reader sees at that
	//! moment without a thread, a clock or a race. Compiled out of every product
	//! build; while no hook is installed push() pays one acquire load of a null
	//! pointer, so it stays realtime-safe (no allocation, no lock, no wait, no
	//! log - the same shape as RetroAudioCapture::setPushPauseTestHook).
	using PublishTestHook = void (*)(void*);
	static void setPublishTestHook(PublishTestHook hook, void* context) noexcept
	{
		s_publishTestContext.store(context, std::memory_order_relaxed);
		s_publishTestHook.store(hook, std::memory_order_release);
	}
#endif

	//! Consumer: ask the producer to stop writing while the window is read.
	//! The producer acknowledges inside its next push() - and if it never
	//! pushes again it is idle, which copyOut()'s sequence check also accepts.
	void beginSnapshot() noexcept
	{
		m_snapshotEpoch.fetch_add(1, std::memory_order_relaxed);
		m_snapshotPending.store(true, std::memory_order_release);
	}

	//! Consumer: true once the producer has seen this snapshot request.
	bool writerIdle() const noexcept
	{
		return m_snapshotPending.load(std::memory_order_acquire)
			&& m_writerAck.load(std::memory_order_acquire)
				== m_snapshotEpoch.load(std::memory_order_relaxed);
	}

	//! Producer: true while a consumer has a snapshot in flight, before the
	//! producer's acknowledgement. A producer that must not disturb the window
	//! the consumer is reading defers ring-visible state changes until this
	//! answers false; handing the frames to push() still acknowledges the
	//! request (and the period is dropped, as it always is during a snapshot).
	bool snapshotInFlight() const noexcept
	{
		return m_snapshotPending.load(std::memory_order_acquire);
	}

	//! Consumer: copy the retained window, oldest first, into \a dst - at most
	//! \a maxFrames of the oldest retained frames. Returns the number copied; 0
	//! when the ring is empty or no consistent window could be read within the
	//! retry budget (counted in refusedSnapshots()). Safe to call with or
	//! without a snapshot in flight.
	//!
	//! When \a overwrittenOut is not null it receives the overwrite count of the
	//! window this call returns, read inside the same validated region as the
	//! frames: a period that publishes between the count and the frames changes
	//! the sequence, the attempt is refused, and the retry reads both again. The
	//! caller therefore never has to read the counter separately (Luna cluster
	//! new-p14-242).
	std::size_t copyOut(SampleFrame* dst, std::size_t maxFrames,
		std::uint64_t* overwrittenOut = nullptr) noexcept
	{
		if (dst == nullptr || maxFrames == 0)
		{
			return 0;
		}

		for (int attempt = 0; attempt < kSnapshotAttempts; ++attempt)
		{
			const auto sequence = m_sequence.load(std::memory_order_acquire);
			if ((sequence & 1u) != 0u) { continue; }  // the producer is writing

			// The count belongs to the window THIS attempt copies, so it is read
			// after the odd check and before the head: a period that publishes
			// here is caught by the sequence re-check below, and the retry reads
			// the count and the frames again. Reading it before the loop pairs a
			// newer window with an older count (Luna cluster new-p14-242).
			const auto overwritten = m_overwritten.load(std::memory_order_relaxed);
			if (overwrittenOut != nullptr)
			{
				*overwrittenOut = overwritten;
			}
#ifdef LMMS_TESTING
			notifyCopyTestHook();  // a test may publish here, between count and frames
#endif

			const auto head = m_head.load(std::memory_order_acquire);
			const auto first = head > m_capacity ? head - m_capacity : 0;
			const auto retained = static_cast<std::size_t>(head - first);
			const auto count = std::min(retained, maxFrames);
			for (std::size_t i = 0; i < count; ++i)
			{
				dst[i] = m_slots[(first + i) & m_mask];
			}

			// The copy's reads complete before the sequence is read again.
			std::atomic_thread_fence(std::memory_order_acquire);
			if (m_sequence.load(std::memory_order_relaxed) == sequence)
			{
				return count;  // no producer write overlapped the copy
			}
		}

		m_refused.fetch_add(1, std::memory_order_relaxed);
		return 0;
	}

#ifdef LMMS_TESTING
	//! Test seam (cluster new-p14-242, round 2): called by copyOut() once per
	//! attempt, after the attempt has accepted the sequence and read the
	//! overwrite count, and before it reads the head and the frames. A test can
	//! publish a period exactly between the count and the frames - the interleaving
	//! a timed-out snapshot is exposed to - without a thread, a clock or a race.
	//! Compiled out of every product build, and on the consumer side, so nothing
	//! here is on the audio thread.
	using CopyTestHook = void (*)(void*);
	static void setCopyTestHook(CopyTestHook hook, void* context) noexcept
	{
		s_copyTestContext.store(context, std::memory_order_relaxed);
		s_copyTestHook.store(hook, std::memory_order_release);
	}
#endif

	//! Consumer: release the producer. Must follow beginSnapshot(), even when
	//! copyOut() was not reached - otherwise the producer drops every frame.
	void endSnapshot() noexcept
	{
		m_snapshotPending.store(false, std::memory_order_release);
	}

	//! Producer: drop a period that was deferred because a snapshot was in
	//! flight, WITHOUT admitting its frames to the ring. If a snapshot is
	//! still pending the period is counted as paused and the snapshot is
	//! acknowledged; if the snapshot has since been released the period is
	//! simply discarded. Realtime-safe: no allocation, no lock, O(1).
	void dropPeriod(std::size_t count) noexcept
	{
		if (count == 0) { return; }
		if (m_snapshotPending.load(std::memory_order_acquire))
		{
			m_pausedDrops.fetch_add(static_cast<std::uint64_t>(count), std::memory_order_relaxed);
			m_writerAck.store(m_snapshotEpoch.load(std::memory_order_acquire), std::memory_order_release);
		}
	}

	//! Producer: drop the retained frames. Unlike reset() this runs ON the
	//! producer thread while a consumer may be mid-snapshot: it moves the head
	//! through the same publication sequence push() writes under, so a
	//! consumer's copyOut() sees the sequence change, re-reads, and can never
	//! pair a pre-discard head with post-discard slots. The cumulative counters
	//! are left alone - they describe the capture, not one segment, and
	//! rewriting them from the producer would race the consumer's reads.
	//! Realtime-safe: three atomic stores, no lock, no allocation, O(1).
	void discardRetained() noexcept
	{
		const auto sequence = m_sequence.load(std::memory_order_relaxed);
		m_sequence.store(sequence + 1, std::memory_order_relaxed);  // odd: rewriting
		// The odd sequence is visible before the head moves (a release store
		// alone lets the head store move ahead of it).
		std::atomic_thread_fence(std::memory_order_release);
		m_head.store(0, std::memory_order_release);
		m_sequence.store(sequence + 2, std::memory_order_release);  // even: consistent
	}

	//! Frames retained right now, clamped to capacity().
	std::size_t bufferedCount() const noexcept
	{
		const auto head = m_head.load(std::memory_order_acquire);
		return static_cast<std::size_t>(std::min<std::uint64_t>(head, m_capacity));
	}

	std::size_t capacity() const noexcept { return m_capacity; }

	//! Frames a later push() overwrote: the part of the past that fell out of
	//! the window. This is the number that says "your window is shorter than
	//! the time you have been playing". push() counts the loss before it
	//! publishes the even sequence of the period that caused it, so a copy that
	//! accepts those frames reads a count that already includes them.
	std::uint64_t overwrittenCount() const noexcept
	{
		return m_overwritten.load(std::memory_order_relaxed);
	}

	//! Frames dropped because a snapshot was in flight.
	std::uint64_t pausedDropCount() const noexcept
	{
		return m_pausedDrops.load(std::memory_order_relaxed);
	}

	//! Copies that could not obtain a consistent window within the retry budget.
	std::uint64_t refusedSnapshots() const noexcept
	{
		return m_refused.load(std::memory_order_relaxed);
	}

	//! Consumer, with neither side running: discard the window.
	void reset() noexcept
	{
		m_head.store(0, std::memory_order_release);
		m_sequence.store(0, std::memory_order_release);
		m_overwritten.store(0, std::memory_order_relaxed);
		m_pausedDrops.store(0, std::memory_order_relaxed);
		m_refused.store(0, std::memory_order_relaxed);
	}

private:
	//! Bounded attempts, so a consumer can never spin on a producer that is
	//! writing every slot faster than it can copy the window.
	static constexpr int kSnapshotAttempts = 64;

#ifdef LMMS_TESTING
	static void notifyPublishTestHook() noexcept
	{
		const auto hook = s_publishTestHook.load(std::memory_order_acquire);
		if (hook != nullptr)
		{
			hook(s_publishTestContext.load(std::memory_order_relaxed));
		}
	}

	static void notifyCopyTestHook() noexcept
	{
		const auto hook = s_copyTestHook.load(std::memory_order_acquire);
		if (hook != nullptr)
		{
			hook(s_copyTestContext.load(std::memory_order_relaxed));
		}
	}
#endif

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

	std::unique_ptr<SampleFrame[]> m_slots;

	// One cache line each for the indices the two sides own, and one for the
	// counters, so a producer write never invalidates the consumer's.
	alignas(64) std::atomic<std::uint64_t> m_head{0};
	alignas(64) std::atomic<std::uint64_t> m_sequence{0};
	alignas(64) std::atomic<std::uint64_t> m_overwritten{0};
	std::atomic<std::uint64_t> m_pausedDrops{0};
	std::atomic<std::uint64_t> m_refused{0};

	// The snapshot handshake: the consumer owns the epoch and the pending flag,
	// the producer owns the acknowledgement.
	alignas(64) std::atomic<std::uint32_t> m_snapshotEpoch{0};
	std::atomic<std::uint32_t> m_writerAck{0};
	std::atomic<bool> m_snapshotPending{false};

#ifdef LMMS_TESTING
	// The publish seam's state: one inline atomic per hook, so every
	// translation unit that instantiates push() shares the same one.
	static inline std::atomic<PublishTestHook> s_publishTestHook{nullptr};
	static inline std::atomic<void*> s_publishTestContext{nullptr};
	// The copy seam's state, likewise shared by every instantiation of copyOut().
	static inline std::atomic<CopyTestHook> s_copyTestHook{nullptr};
	static inline std::atomic<void*> s_copyTestContext{nullptr};
#endif
} ;


//! cluster new-p10-333: the ring's realtime guarantee, machine-checked. A target
//! that serves one of the producer path's atomics with an internal lock would
//! put that lock on the audio thread inside push(), so refuse to build there
//! rather than ship dropouts. A class-scope static_assert cannot call a member
//! function (GCC: "called in a constant expression before its definition is
//! complete"), which is why the check sits after the class.
static_assert(RetroAudioRing::producerCountersAreLockFree(),
		"RetroAudioRing: this target does not serve a producer-path atomic lock-free, so push() "
		"would take an internal lock on the audio thread (cluster new-p10-333)");


} // namespace lmms

#endif // LMMS_RETRO_AUDIO_RING_H
