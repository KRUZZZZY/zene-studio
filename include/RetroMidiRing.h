/*
 * RetroMidiRing.h - bounded, event-typed ring of the most recent MIDI input
 *                   events (retrospective MIDI capture, owner item 14)
 *
 * Copyright (c) 2026 LMMS developers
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

#ifndef LMMS_RETRO_MIDI_RING_H
#define LMMS_RETRO_MIDI_RING_H

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>

#include "LmmsTypes.h"

namespace lmms
{


//! Which MIDI input path captured an event. Part of the source identity: a raw
//! client has no ALSA address and writes client 0, port 0, which must never be
//! read as the ALSA sequencer's own client 0.
enum class RetroMidiBackend : std::uint8_t
{
	Raw = 0,           //!< a raw-MIDI client (MidiClientRaw and its backends)
	AlsaSequencer = 1, //!< the ALSA sequencer client (MidiAlsaSeq)
};

//! The input source an event came from.
/*!
 * An ALSA source is a (client, port) address (`snd_seq_addr_t`,
 * /usr/include/alsa/seq_event.h), and ports are numbered PER CLIENT: every
 * client may open port 0. The port alone therefore does not name a source
 * (cluster new-p14-243), which is why the snapshot keeps both halves of the
 * address and the backend that produced them, and why the note matcher compares
 * this whole value rather than a port.
 */
struct RetroMidiSource
{
	RetroMidiBackend backend = RetroMidiBackend::Raw;
	std::uint16_t client = 0;  //!< ALSA client id; 0 for the raw clients
	std::uint16_t port = 0;    //!< ALSA port id within that client; 0 raw

	bool operator==(const RetroMidiSource&) const noexcept = default;
};

//! One received MIDI event, snapshotted into POD form.
/*!
 * Deliberately NOT a MidiEvent: that type carries two raw pointers
 * (include/MidiEvent.h:217-218), and on the ALSA-sequencer path the source
 * pointer handed to the event is the address of a field of the sequencer's own
 * event struct (`&ev->source`, src/core/midi/MidiAlsaSeq.cpp:531), so
 * retaining it across a bounded window would retain a dangling pointer.
 *
 * The two seven-bit parameters are lossless for channel messages - MidiEvent's
 * own accessors already mask to seven bits (velocity(), controllerNumber(),
 * include/MidiEvent.h) - and the one 14-bit message, pitch bend, is split by
 * the writer: param1 = value & 0x7F, param2 = (value >> 7) & 0x7F.
 */
struct RetroMidiEvent
{
	tick_t tick;             //!< transport tick the event was stamped with
	RetroMidiSource source;  //!< backend, ALSA client and port it came from
	std::uint8_t type;       //!< MidiEventTypes (include/Midi.h)
	std::uint8_t channel;    //!< widened from MidiEvent's int8_t m_channel
	std::uint8_t param1;     //!< key / controller / program / pressure / bend lo
	std::uint8_t param2;     //!< velocity / value / pitch-bend hi
	std::uint8_t flags;      //!< bits below
	std::uint8_t pad;        //!< keeps the snapshot 16 bytes for every target
};

static_assert(sizeof(RetroMidiEvent) == 16,
		"the slot is the unit of the capacity budget (docs/MIDI-RETRO-CAPTURE.md section 3.2)");

// RetroMidiEvent::flags
constexpr std::uint8_t RetroMidiFlagExternal = 1u << 0;      //!< MidiEvent::Source::External
// SysEx is not recordable by the raw-backend contract; the bit remains reserved
// for compatibility with existing fixed-size snapshots.
constexpr std::uint8_t RetroMidiFlagSysExDropped = 1u << 1;  //!< reserved SysEx marker


//! Bounded ring of the most recent MIDI events; single producer, single consumer.
/*!
 * The properties are copied from RecordRingBuffer, the programme's precedent
 * (include/RecordRingBuffer.h): storage allocated exactly once in the
 * constructor, which must run off the MIDI thread and off the audio thread; one
 * producer-owned index; release/acquire hand-off; a monotonic counter for what
 * was lost; no locks, no syscalls, no allocation and O(1) work per event on the
 * producer path.
 *
 * Three deliberate departures from that precedent, each argued in
 * docs/MIDI-RETRO-CAPTURE.md section 1:
 *
 *  - the element is a 16-byte POD event, not a sample_t frame;
 *  - the policy is drop-OLDEST. The producer owns one monotonically increasing
 *    head and overwrites slot (head & mask), so the ring always holds the most
 *    recent capacity() events; a push that overlaps an older event counts it in
 *    overwrittenCount() and the consumer clamps the window it may read to the
 *    last capacity() events by arithmetic;
 *  - the consumer's copy is guarded by a publication sequence, so a copy is
 *    never torn even while the producer is running (see copyOut()).
 */
class RetroMidiRing
{
public:
	//! True when this target serves a \a T atomic lock-free. The producer path
	//! below (push()) touches a 64-bit head, a 64-bit publication sequence, three
	//! 64-bit counters, two 64-bit slot words, a 32-bit snapshot epoch and
	//! acknowledgement, a pending flag and a push-in-flight flag; where any of
	//! those is not lock-free, the standard library may serve the operation with
	//! an internal lock - and push() runs on the MIDI thread (cluster new-p10-333).
	template <typename T>
	static constexpr bool atomicOfTypeIsLockFree() noexcept
	{
		return std::atomic<T>::is_always_lock_free;
	}

	//! True when every atomic the producer path touches is lock-free. Checked by
	//! the static_assert after this class, so a target that would lock on the
	//! MIDI thread does not build.
	static constexpr bool producerCountersAreLockFree() noexcept
	{
		return atomicOfTypeIsLockFree<std::uint64_t>() && atomicOfTypeIsLockFree<std::uint32_t>()
				&& atomicOfTypeIsLockFree<bool>();
	}

	//! Allocates storage for at least \a minCapacityEvents events, rounded up
	//! to a power of two. Must run off the MIDI thread and off the audio thread.
	explicit RetroMidiRing(std::size_t minCapacityEvents) :
		m_capacity(nextPowerOfTwo(minCapacityEvents == 0 ? 1 : minCapacityEvents)),
		m_mask(m_capacity - 1),
		m_slots(std::make_unique<SlotWords[]>(m_capacity))
	{
	}

	RetroMidiRing(const RetroMidiRing&) = delete;
	RetroMidiRing& operator=(const RetroMidiRing&) = delete;

	//! Producer: record one event. Returns false when the event was dropped
	//! because a snapshot was in flight. Realtime-safe: no allocation, no lock,
	//! no syscall, O(1); two sequentially consistent atomics and one relaxed
	//! load on the fast path.
	bool push(const RetroMidiEvent& event) noexcept
	{
		// Publish that this push is under way BEFORE looking at the request, in
		// the same total order beginSnapshot() publishes its request and
		// writerIdle() reads this flag (cluster new-p16-188): a writerIdle() that
		// finds it clear is one this load is guaranteed to see, so every request
		// is either acknowledged here or waited out there.
		m_pushInFlight.store(true, std::memory_order_seq_cst);
		if (m_snapshotPending.load(std::memory_order_seq_cst))
		{
			m_pausedDrops.fetch_add(1, std::memory_order_relaxed);
			m_writerAck.store(m_snapshotEpoch.load(std::memory_order_acquire),
					std::memory_order_release);
			m_pushInFlight.store(false, std::memory_order_release);
			// Completion evidence, counted AFTER the in-flight clear (see below).
			m_pushesFinished.fetch_add(1, std::memory_order_release);
			return false;
		}

#ifdef LMMS_TESTING
		runPushTestHook();
#endif

		const auto head = m_head.load(std::memory_order_relaxed);
		const auto sequence = m_sequence.fetch_add(1, std::memory_order_acq_rel);
		const auto index = head & m_mask;
		std::uint64_t words[2]{};
		std::memcpy(words, &event, sizeof(event));
		m_slots[index].lo.store(words[0], std::memory_order_relaxed);
		m_slots[index].hi.store(words[1], std::memory_order_release);
		m_head.store(head + 1, std::memory_order_release);
		m_sequence.store(sequence + 2, std::memory_order_release);
#ifdef LMMS_TESTING
		runPushTailTestHook();
#endif
		m_pushInFlight.store(false, std::memory_order_release);
#ifdef LMMS_TESTING
		runPushEndTestHook();
#endif
		// The completion count comes AFTER the in-flight clear, so the clear can
		// never be the later of the two (cluster new-p16-188 round 4): a request
		// that samples the counter while this push is anywhere before this line
		// - tail, clear, or the window between - samples a value this increment
		// is still going to move. Counted before the clear, a request sampled
		// between the two saw the final value, the flag then cleared, and nothing
		// moved again. A writerIdle() that reads the counter before this line
		// answers false only until the producer executes this one instruction;
		// it is a bounded wait for a running push, not a wait for a later event.
		m_pushesFinished.fetch_add(1, std::memory_order_release);

		if (head >= m_capacity)
		{
			m_overwritten.fetch_add(1, std::memory_order_relaxed);
		}
		return true;
	}

	//! Consumer: ask the producer to stop writing while the window is read.
	//! The producer acknowledges inside its next push(); a push that was already
	//! under way when this request is published cannot see it, so the request
	//! samples the producer's progress BEFORE publishing and writerIdle()
	//! accepts the request once that progress has moved (cluster new-p16-188).
	void beginSnapshot() noexcept
	{
		m_snapshotEpoch.fetch_add(1, std::memory_order_relaxed);
		// Sampled before the request is published, and that order is the whole
		// point: a push that is already under way reads the request as clear,
		// cannot acknowledge it, and may finish even before anything after the
		// publish looks at the producer. Every push - written or dropped -
		// increments m_pushesFinished as its LAST step - after it has cleared the
		// in-flight flag - so a push still running at this sample, wherever it is,
		// has not counted itself yet and must move the counter when it ends
		// (cluster new-p16-188 rounds 3-4: m_sequence, then a count taken before
		// the clear, each lost a push in the window just after the evidence).
		m_finishedAtRequest.store(m_pushesFinished.load(std::memory_order_acquire),
				std::memory_order_relaxed);
		// Sequentially consistent, paired with the producer's in-flight store
		// followed by its pending-flag load in push(): a writerIdle() that finds
		// no push in flight is then one the producer's next push sees, and a
		// push that is writing is never invisible to it. Weaker ordering leaves
		// a window in which both sides read the other's old value.
		m_snapshotPending.store(true, std::memory_order_seq_cst);
#ifdef LMMS_TESTING
		runSnapshotTestHook();
#endif
	}

	//! Consumer: true once the producer has stopped writing for this request -
	//! either it has seen the request, or the push that was already under way
	//! when the request was published has finished (cluster new-p16-188).
	bool writerIdle() const noexcept
	{
		if (!m_snapshotPending.load(std::memory_order_acquire)) { return false; }
		const auto epoch = m_snapshotEpoch.load(std::memory_order_relaxed);
		if (m_writerAck.load(std::memory_order_acquire) == epoch) { return true; }
		if (m_pushInFlight.load(std::memory_order_seq_cst)) { return false; }
		// No push is in flight. A producer that has finished a push since the
		// sample was taken is one whose racing push is over: it cannot be asked
		// for an acknowledgement it never saw, and the next push will observe the
		// pending flag instead of writing. A ring with no push since the sample
		// still waits for the acknowledgement, as before.
		return m_pushesFinished.load(std::memory_order_acquire)
				!= m_finishedAtRequest.load(std::memory_order_relaxed);
	}

	//! Consumer: copy the retained window, oldest first in arrival order, into
	//! \a dst - at most \a maxEvents of the oldest retained events. Returns the
	//! number copied; 0 when the ring is empty or no consistent window could be
	//! read within the retry budget (counted in refusedSnapshots()). Safe to
	//! call with or without a snapshot in flight.
	std::size_t copyOut(RetroMidiEvent* dst, std::size_t maxEvents) noexcept
	{
		if (dst == nullptr || maxEvents == 0) { return 0; }

		for (int attempt = 0; attempt < kSnapshotAttempts; ++attempt)
		{
			const auto sequence = m_sequence.load(std::memory_order_acquire);
			if ((sequence & 1u) != 0u) { continue; }

			const auto head = m_head.load(std::memory_order_acquire);
			const auto first = head > m_capacity ? head - m_capacity : 0;
			const auto retained = static_cast<std::size_t>(head - first);
			const auto count = std::min(retained, maxEvents);
			for (std::size_t i = 0; i < count; ++i)
			{
				const auto& slot = m_slots[(first + i) & m_mask];
				std::uint64_t words[2]{};
				words[1] = slot.hi.load(std::memory_order_acquire);
				words[0] = slot.lo.load(std::memory_order_relaxed);
				std::memcpy(&dst[i], words, sizeof(RetroMidiEvent));
			}

			if (m_sequence.load(std::memory_order_acquire) == sequence)
			{
				return count;
			}
		}

		m_refused.fetch_add(1, std::memory_order_relaxed);
		return 0;
	}

	//! Consumer: release the producer. Must follow beginSnapshot(), even when
	//! copyOut() was not reached - otherwise the producer drops every event.
	void endSnapshot() noexcept
	{
		m_snapshotPending.store(false, std::memory_order_release);
	}

#ifdef LMMS_TESTING
	//! Test seam: a function called by push() once its snapshot check has
	//! answered "go" and before the first slot is written. A test uses it to
	//! publish a snapshot request inside exactly that window, on the same
	//! thread, so the interleaving is driven rather than raced (cluster
	//! new-p16-188). Compiled out when LMMS_TESTING is not defined.
	using PushTestHook = void (*)(void*);
	static void setPushTestHook(PushTestHook hook, void* context) noexcept
	{
		s_pushTestHookContext.store(context, std::memory_order_relaxed);
		s_pushTestHook.store(hook, std::memory_order_release);
	}

	//! Test seam: a function called by beginSnapshot() after the request has
	//! been published and before it returns. A test uses it to finish a push
	//! that was already under way inside that window, which is the ordering
	//! where a push can complete between the publication of the request and
	//! anything the request records about the writer (cluster new-p16-188
	//! round 2). Compiled out when LMMS_TESTING is not defined.
	using SnapshotTestHook = void (*)(void*);
	static void setSnapshotTestHook(SnapshotTestHook hook, void* context) noexcept
	{
		s_snapshotTestHookContext.store(context, std::memory_order_relaxed);
		s_snapshotTestHook.store(hook, std::memory_order_release);
	}

	//! Test seam: a function called by push() after the write is published
	//! (m_sequence is even again) and before the in-flight flag is cleared. A
	//! test uses it to publish a snapshot request while a push that read the old
	//! pending flag is complete in every way but one (cluster new-p16-188
	//! round 3). Compiled out when LMMS_TESTING is not defined.
	using PushTailTestHook = void (*)(void*);
	static void setPushTailTestHook(PushTailTestHook hook, void* context) noexcept
	{
		s_pushTailTestHookContext.store(context, std::memory_order_relaxed);
		s_pushTailTestHook.store(hook, std::memory_order_release);
	}

	//! Test seam: a function called by push() right after the in-flight flag is
	//! cleared on the write path and before the completion count. A test uses
	//! it to publish a request in the last window of a push that read the old
	//! pending flag (cluster new-p16-188 round 4). Compiled out when LMMS_TESTING is not defined.
	using PushEndTestHook = void (*)(void*);
	static void setPushEndTestHook(PushEndTestHook hook, void* context) noexcept
	{
		s_pushEndTestHookContext.store(context, std::memory_order_relaxed);
		s_pushEndTestHook.store(hook, std::memory_order_release);
	}
#endif // LMMS_TESTING

	//! Events retained right now, clamped to capacity().
	std::size_t bufferedCount() const noexcept
	{
		const auto head = m_head.load(std::memory_order_acquire);
		return static_cast<std::size_t>(std::min<std::uint64_t>(head, m_capacity));
	}

	std::size_t capacity() const noexcept { return m_capacity; }

	//! Events a later push() overlapped: the part of the past that fell out of
	//! the window.
	std::uint64_t overwrittenCount() const noexcept
	{
		return m_overwritten.load(std::memory_order_relaxed);
	}

	//! Events dropped because a snapshot was in flight.
	std::uint64_t pausedDropCount() const noexcept
	{
		return m_pausedDrops.load(std::memory_order_relaxed);
	}

	//! Copies that could not obtain a consistent window within the retry budget.
	//! Reported rather than hidden: 0 in practice at MIDI event rates.
	std::uint64_t refusedSnapshots() const noexcept
	{
		return m_refused.load(std::memory_order_relaxed);
	}

private:
	//! Bounded attempts, so a consumer can never spin on a producer that is
	//! writing every slot faster than it can copy the window.
	static constexpr int kSnapshotAttempts = 64;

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

#ifdef LMMS_TESTING
	static void runPushTestHook() noexcept
	{
		const auto hook = s_pushTestHook.load(std::memory_order_acquire);
		if (hook != nullptr) { hook(s_pushTestHookContext.load(std::memory_order_relaxed)); }
	}

	static void runSnapshotTestHook() noexcept
	{
		const auto hook = s_snapshotTestHook.load(std::memory_order_acquire);
		if (hook != nullptr) { hook(s_snapshotTestHookContext.load(std::memory_order_relaxed)); }
	}

	static void runPushTailTestHook() noexcept
	{
		const auto hook = s_pushTailTestHook.load(std::memory_order_acquire);
		if (hook != nullptr) { hook(s_pushTailTestHookContext.load(std::memory_order_relaxed)); }
	}

	static void runPushEndTestHook() noexcept
	{
		const auto hook = s_pushEndTestHook.load(std::memory_order_acquire);
		if (hook != nullptr) { hook(s_pushEndTestHookContext.load(std::memory_order_relaxed)); }
	}

	inline static std::atomic<PushEndTestHook> s_pushEndTestHook{nullptr};
	inline static std::atomic<void*> s_pushEndTestHookContext{nullptr};
	inline static std::atomic<PushTailTestHook> s_pushTailTestHook{nullptr};
	inline static std::atomic<void*> s_pushTailTestHookContext{nullptr};
	inline static std::atomic<PushTestHook> s_pushTestHook{nullptr};
	inline static std::atomic<void*> s_pushTestHookContext{nullptr};
	inline static std::atomic<SnapshotTestHook> s_snapshotTestHook{nullptr};
	inline static std::atomic<void*> s_snapshotTestHookContext{nullptr};
#endif // LMMS_TESTING

	const std::size_t m_capacity;
	const std::size_t m_mask;

	struct SlotWords
	{
		std::atomic<std::uint64_t> lo{0};
		std::atomic<std::uint64_t> hi{0};
	};
	std::unique_ptr<SlotWords[]> m_slots;

	// One cache line each for the indices the two sides own, and one for the
	// three counters, so a producer write never invalidates the consumer's.
	alignas(64) std::atomic<std::uint64_t> m_head{0};
	alignas(64) std::atomic<std::uint64_t> m_sequence{0};
	alignas(64) std::atomic<std::uint64_t> m_overwritten{0};
	std::atomic<std::uint64_t> m_pausedDrops{0};
	std::atomic<std::uint64_t> m_refused{0};

	// The snapshot handshake: the consumer owns the epoch, the pending flag and
	// the writer progress it sampled when it published them; the producer owns
	// the acknowledgement and the in-flight flag.
	alignas(64) std::atomic<std::uint32_t> m_snapshotEpoch{0};
	std::atomic<std::uint32_t> m_writerAck{0};
	std::atomic<bool> m_snapshotPending{false};
	std::atomic<std::uint64_t> m_finishedAtRequest{0};
	//! Producer-owned and on its own line: every push writes it, and the
	//! handshake line above must not be invalidated per event (cluster
	//! new-p16-188).
	alignas(64) std::atomic<bool> m_pushInFlight{false};
	//! Pushes that have run to their end, written or dropped; incremented
	//! (release) as the last step of every push, before the in-flight clear.
	std::atomic<std::uint64_t> m_pushesFinished{0};
};


//! cluster new-p10-333: the ring's realtime guarantee, machine-checked. A target
//! that serves one of the producer path's atomics with an internal lock would
//! put that lock on the MIDI thread inside push(), so refuse to build there
//! rather than ship dropouts. A class-scope static_assert cannot call a member
//! function (GCC: "called in a constant expression before its definition is
//! complete"), which is why the check sits after the class.
static_assert(RetroMidiRing::producerCountersAreLockFree(),
		"RetroMidiRing: this target does not serve a producer-path atomic lock-free, so push() "
		"would take an internal lock on the MIDI thread (cluster new-p10-333)");


} // namespace lmms

#endif // LMMS_RETRO_MIDI_RING_H
