/*
 * MidiOutQueue.h - fixed-capacity MPSC queue for realtime MIDI output.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 or later.
 */

#ifndef LMMS_MIDI_OUT_QUEUE_H
#define LMMS_MIDI_OUT_QUEUE_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "MidiEvent.h"
#include "TimePos.h"

namespace lmms
{

class MidiPort;

/*! A preallocated, lock-free multi-producer/single-consumer MIDI output queue.
 *
 *  The audio path is not its only producer: the note path pushes from the render thread
 *  (InstrumentTrack -> MidiPort::processOutEvent) and a patch change pushes from the main thread
 *  (MidiPort::sendOutputPatch), both into one MidiAlsaSeq output queue. Positions are therefore
 *  claimed with one compare-exchange and every slot carries its own sequence number, so two
 *  producers never write the same slot and the consumer never reads one that is still being
 *  written. push() from any thread, pop() from the one consumer thread. */
class MidiOutQueue
{
public:
	//! How many events the producers may have outstanding before push() refuses an ordinary one. This is
	//! the limit the queue has always had: a producer of note-ons, controllers, clock or sysex sees no change.
	static constexpr std::size_t Capacity = 1024;

	/*! Q3244: slots past Capacity that only a note-off may take. A refused note-off is the one refusal the
	 *  receiver cannot undo by itself: it holds the note until something releases it, and nothing ever sends a
	 *  second note-off for it, so a burst that fills the output queue used to leave that note sounding until
	 *  the device was reset. The reserve is note-off priority: with the ordinary slots full a note-off still
	 *  enters, in the SAME ring and therefore still in production order - a note-off can never overtake an
	 *  event produced after it, nor be overtaken by one produced before it. Only when the reserve is full too
	 *  is a note-off refused, and push() counts that; that needs Capacity pending note-offs, which at any real
	 *  event rate is a stall of seconds rather than a burst. */
	static constexpr std::size_t NoteOffReserve = Capacity;

	//! The ring's real size: the ordinary slots plus the note-off reserve. A power of two, so the slot index
	//! stays a mask on the audio thread.
	static constexpr std::size_t Slots = Capacity + NoteOffReserve;
	static_assert( ( Slots & ( Slots - 1 ) ) == 0, "MidiOutQueue needs a power-of-two ring" );

	struct Command
	{
		MidiEvent event;
		TimePos time;
		const MidiPort* port = nullptr;
		//! Q050-246: the steady-clock instant (ns since its epoch) the event is due, from the frame offset it was
		//! produced at inside its render period; 0 = no frame position (sent the way it always was).
		std::int64_t dueNs = 0;
	};

	static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
		"MidiOutQueue requires lock-free 64-bit atomics");

	MidiOutQueue() noexcept
	{
		// Slot i starts free for ring position i; the consumer stores position + Slots when it frees a slot.
		for (std::size_t i = 0; i < Slots; ++i) { m_slots[i].sequence.store(i, std::memory_order_relaxed); }
	}

#ifdef LMMS_TESTING
	/*! Test seam, never set by the product: push() calls @a hook after it has read the producer position and
	 *  before it claims it, so a test can hold a producer in that window on purpose instead of hoping for a
	 *  race. Null (unset) everywhere outside a test. */
	void setPushHookForTesting(void (*hook)()) noexcept
	{
		m_pushHookForTesting = hook;
	}
#endif

	//! Producer side: any thread. Never waits, allocates, or locks.
	bool push(const MidiEvent& event, const TimePos& time, const MidiPort* port, std::int64_t dueNs = 0) noexcept
	{
		// Q3244: a note-off may also use the reserve, so a full queue (and the burst behind it) costs no note
		// its release. Every other event stops at Capacity, exactly as before.
		const std::size_t limit = event.type() == MidiNoteOff ? Slots : Capacity;
		std::uint64_t position = m_write.load(std::memory_order_relaxed);
		for (;;)
		{
			runPushHookForTesting();
			const std::uint64_t read = m_read.load(std::memory_order_acquire);
			if (read > position)
			{
				// Round 3: this producer's position is stale. Another producer claimed it and the consumer
				// has already delivered that event, so the head is PAST the position read above and the
				// unsigned distance below would wrap to a huge number, refusing an event while the queue is
				// empty. Re-read the claim position - the consumer is never past it - and decide on that.
				// (When read <= position the distance is exact, so a refusal there is a real full queue.)
				position = m_write.load(std::memory_order_relaxed);
				continue;
			}
			if (position - read >= limit)
			{
				m_overflow.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			// The slot at this position is free only when it still carries the previous lap's event: its
			// sequence then equals this position. Another producer's claim bumps m_write, so the compare-
			// exchange gives exactly one producer the position.
			Slot& slot = m_slots[position & ( Slots - 1 )];
			const auto sequence = slot.sequence.load(std::memory_order_acquire);
			const auto difference = static_cast<std::ptrdiff_t>(sequence) - static_cast<std::ptrdiff_t>(position);
			if (difference == 0)
			{
				if (m_write.compare_exchange_weak(position, position + 1, std::memory_order_relaxed))
				{
					slot.value = Command{event, time, port, dueNs};
					// Publish the slot itself, then let the consumer and the other producers see it.
					slot.sequence.store(position + 1, std::memory_order_release);
					return true;
				}
			}
			else if (difference < 0)
			{
				// Still holding the previous lap's event (the consumer has not freed it): full, exactly as a
				// producer that found no room. Counted so a refusal is never silent.
				m_overflow.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			else
			{
				position = m_write.load(std::memory_order_relaxed);
			}
		}
	}

	//! Producer side, for a consumer that sleeps in poll() (cluster 5129). Pushes exactly as push() does and
	//! returns true when the producer must wake the consumer: the push was accepted and no wake has been
	//! requested since the consumer's last acknowledgeWake(). One wake per drain, not one per event, whichever
	//! producer's push is the first after the acknowledge. Never waits, allocates, or locks.
	bool pushAndRequestWake(const MidiEvent& event, const TimePos& time, const MidiPort* port,
		std::int64_t dueNs = 0) noexcept
	{
		if (!push(event, time, port, dueNs)) { return false; }
		return !m_wakePending.exchange(true, std::memory_order_seq_cst);
	}

	//! Consumer side: call before draining, so the next accepted push requests a wake again.
	void acknowledgeWake() noexcept
	{
		m_wakePending.store(false, std::memory_order_seq_cst);
	}

	//! Consumer side (the MIDI/sequencer thread). Never allocates or locks. False when the head slot holds no
	//! event yet: empty, or a producer has claimed it and is still writing it, so the caller drains the rest
	//! on its next call.
	bool pop(Command& command) noexcept
	{
		const std::uint64_t read = m_read.load(std::memory_order_relaxed);
		Slot& slot = m_slots[read & ( Slots - 1 )];
		const auto sequence = slot.sequence.load(std::memory_order_acquire);
		if (static_cast<std::ptrdiff_t>(sequence) - static_cast<std::ptrdiff_t>(read + 1) < 0) { return false; }
		command = slot.value;
		// Free the slot for ring position read + Slots before publishing the head that new producers read.
		slot.sequence.store(read + Slots, std::memory_order_release);
		m_read.store(read + 1, std::memory_order_release);
		return true;
	}

	//! How many events the queue refused: an ordinary event past Capacity, a note-off past Capacity plus the
	//! note-off reserve. A refusal is the only event the queue cannot deliver.
	std::uint64_t overflowCount() const noexcept
	{
		return m_overflow.load(std::memory_order_relaxed);
	}

private:
	//! Runs the test hook if one is set; an empty body in a product build.
	void runPushHookForTesting() noexcept
	{
#ifdef LMMS_TESTING
		if (m_pushHookForTesting != nullptr) { m_pushHookForTesting(); }
#endif
	}

	//! One ring cell: its sequence number says which position it holds. A producer claims the position by
	//! advancing m_write and then stores position + 1 here with a release store; the consumer stores
	//! position + Slots here when it has copied the event out. Sequence and value are separate members so the
	//! publish is a single atomic store and the value is never read half-written.
	struct Slot
	{
		std::atomic<std::uint64_t> sequence{0};
		Command value{};
	};

	std::array<Slot, Slots> m_slots{};
	//! The next free ring position, claimed by one compare-exchange per push; written by producers only.
	alignas(64) std::atomic<std::uint64_t> m_write{0};
	//! The consumer's next ring position, published so the producers can tell how many events are pending.
	alignas(64) std::atomic<std::uint64_t> m_read{0};
	std::atomic<std::uint64_t> m_overflow{0};
	//! Set by the first accepted push after an acknowledgeWake(); see pushAndRequestWake().
	std::atomic<bool> m_wakePending{false};
#ifdef LMMS_TESTING
	//! The setPushHookForTesting() callback; only a test sets it.
	void (*m_pushHookForTesting)() = nullptr;
#endif
};

} // namespace lmms

#endif // LMMS_MIDI_OUT_QUEUE_H
