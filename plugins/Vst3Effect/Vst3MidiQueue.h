/*
 * Vst3MidiQueue.h - the MIDI queue between LMMS' MIDI path and a plug-in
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

#ifndef LMMS_VST3_MIDI_QUEUE_H
#define LMMS_VST3_MIDI_QUEUE_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace lmms::vst3
{

//! One MIDI event on its way from LMMS' MIDI path to a plug-in's input event
//! bus. Plain data by design: the queue between the two is a fixed-size array
//! of these, so an audio block that carries MIDI never allocates.
struct MidiEventIn
{
	std::uint8_t type = 0;        //!< lmms::MidiEventTypes (0x80 .. 0xEF)
	std::uint8_t channel = 0;     //!< 0 .. 15
	std::uint8_t data0 = 0;       //!< note key / controller number
	std::uint8_t data1 = 0;       //!< note velocity / controller value
	std::int32_t frameOffset = 0; //!< frames from the start of the block
	//! 0.5.0 MX-120: the note carries a VST3 note id (see NoteIds) - set for a plug-in with note
	//! expressions, so a NoteExpressionValueEvent can name the voice; -1 (no id) otherwise, as before.
	bool withNoteId = false;
	std::uint32_t expressionType = 0;  //!< type == kNoteExpressionMidiType: the VST3 note-expression type
	double expressionValue = 0.0;      //!< ... and its normalized value
};

//! 0.5.0 MX-120: not a MIDI status (0xF5 is undefined): a per-note expression for the note (channel, data0).
inline constexpr std::uint8_t kNoteExpressionMidiType = 0xF5;

//! How many MIDI events one audio block can carry. Fixed at compile time so
//! the audio thread sizes its VST3 event list once, in prepare(), and never
//! grows it while processing.
inline constexpr int kMaxMidiEventsPerBlock = 256;

//! Bound on the queue between the MIDI path and the audio thread. A power of
//! two: the ring masks its index. A full queue drops the event and counts it
//! (see HostedPlugin::droppedMidiEvents()) instead of growing or blocking.
inline constexpr std::size_t kMidiQueueCapacity = 1024;

/**
 * 0.5.0 MX-120 (round 2): the VST3 note id of each sounding note, one slot per (channel, key).
 *
 * A note-on starts a NEW id from a counter, so a retrigger of a key whose first voice is still in its
 * release tail never shares that voice's id. A note-off, key pressure or note expression names the id
 * its key last started, and the slot survives the note-off, so the release tail stays addressable until
 * the retrigger replaces it. Consumer side only: drainMidiIntoEventList() on the audio thread reaches it
 * through MidiQueue::noteIds(). Fixed-size and allocation free.
 */
class NoteIds
{
public:
	NoteIds() { reset(); }

	//! @returns the id the event carries, or -1 when it carries none: a plug-in without note expressions,
	//! a non-note event, or a note-off, pressure or expression for a key that never started a note.
	//! Call it in the order the plug-in receives the events, so a note-off names its note-on's id.
	auto resolve(const MidiEventIn& midi) -> std::int32_t;

	//! Forgets every sounding note and restarts the counter. Only while the audio thread is not popping.
	void reset()
	{
		m_ids.fill(-1);
		m_next = 0;
	}

private:
	//! The largest id. The counter wraps to 0 after it, never to -1 (which means no id).
	static constexpr std::int32_t kLastId = 0x7fffffff;

	std::array<std::int32_t, 16 * 128> m_ids{};  //!< (channel & 0x0f) * 128 + (key & 0x7f) -> id
	std::int32_t m_next = 0;
};

/**
 * Bounded, lock free thread safe queue of MidiEventIn.
 *
 * The MIDI path pushes from wherever LMMS delivers the event - the audio
 * thread (a NotePlayHandle built during the current period calls
 * InstrumentTrack::processOutEvent at its own sample offset) and the MIDI/GUI
 * thread for live input - while HostedPlugin::process() pops on the audio
 * thread. That is a multi-producer / single-consumer mix, so a
 * single-producer ring would be wrong and a lock is not allowed on the audio
 * path. This is the standard bounded ring with a per-slot sequence number:
 * every operation is one compare-exchange, one plain store and one release
 * store. It allocates nothing, never grows, never blocks and never spins
 * unboundedly - a full queue refuses the event, and the caller counts it.
 *
 * An event the consumer could not take during ITS block - the plug-in's event
 * list was full - is marked carried with carryRemainingToNextBlock(): its
 * frame offset is relative to a block that has passed, so pop() rebases it to
 * the first frame of the block that finally has room for it. The mark counts
 * events, it does not remember a position: the carried events are the first
 * ones popped, so the count is spent exactly by them and a queue that was
 * never marked keeps every offset it is given, however far its positions
 * advance. Same cost, same guarantees, consumer side only.
 */
class MidiQueue
{
	friend struct MidiQueueTestAccess;

public:
	MidiQueue()
	{
		// A cell's sequence number says which lap of the ring it belongs to:
		// cell i starts at i so that the very first push to any slot in the
		// first lap is recognised as "this slot is free for position i".
		// Leaving them all at zero would make every slot after the first
		// report "full" until the ring wrapped once.
		for (std::size_t i = 0; i < m_cells.size(); ++i)
		{
			m_cells[i].sequence.store(static_cast<std::uint32_t>(i),
				std::memory_order_relaxed);
		}
	}

	//! @returns false when the queue is full (the event is dropped)
	auto push(const MidiEventIn& event) -> bool
	{
		auto position = m_enqueue.load(std::memory_order_relaxed);
		while (true)
		{
			auto& cell = m_cells[position & kMask];
			const auto sequence = cell.sequence.load(std::memory_order_acquire);
			// Subtract as uint32 (wraps, defined), then reinterpret: no signed overflow
			// when the counters sit at the 0x7fffffff / 0x80000000 boundary.
			const auto difference = static_cast<std::int32_t>(sequence - position);
			if (difference == 0)
			{
				if (m_enqueue.compare_exchange_weak(position, position + 1,
						std::memory_order_relaxed))
				{
					cell.event = event;
					cell.sequence.store(position + 1, std::memory_order_release);
					return true;
				}
			}
			else if (difference < 0)
			{
				return false;
			}
			else
			{
				position = m_enqueue.load(std::memory_order_relaxed);
			}
		}
	}

	//! @returns false when the queue is empty
	auto pop(MidiEventIn* event) -> bool
	{
		auto position = m_dequeue.load(std::memory_order_relaxed);
		while (true)
		{
			auto& cell = m_cells[position & kMask];
			const auto sequence = cell.sequence.load(std::memory_order_acquire);
			// Same unsigned subtraction as push(): defined at the 0x7fffffff / 0x80000000 boundary.
			const auto difference = static_cast<std::int32_t>(sequence - (position + 1));
			if (difference == 0)
			{
				if (m_dequeue.compare_exchange_weak(position, position + 1,
						std::memory_order_relaxed))
				{
					*event = cell.event;
					cell.sequence.store(position + kMidiQueueCapacity,
						std::memory_order_release);
					// Carried from an earlier block: its offset names no instant in this one.
					if (consumeCarried()) { event->frameOffset = 0; }
					return true;
				}
			}
			else if (difference < 0)
			{
				return false;
			}
			else
			{
				position = m_dequeue.load(std::memory_order_relaxed);
			}
		}
	}

	//! Marks every event still queued as carried into the next block.
	//!
	//! The consumer calls this when it could not take everything that was queued: the frame
	//! offsets those events carry are relative to the block that has just ended, so in the next
	//! block they name a different instant - a note-on left at 200 would sound 200 frames into
	//! the NEXT block, and the note-off that block pushes for the same key at 100 would sort
	//! before it and never release the note. A carried event is popped with frameOffset 0
	//! instead, so it reaches the plug-in at the first frame of the block that finally has room
	//! for it.
	//!
	//! What is recorded is how many events are carried, not which positions they sit at: pops are
	//! FIFO, so the carried ones are exactly the next pops, and the count is spent by them. It is
	//! bounded by kMidiQueueCapacity, it cannot outlive its events, and there is no position
	//! comparison to wrap - a queue that is never marked carries nothing, forever.
	//! Consumer side only, allocation free, no lock, no wait.
	void carryRemainingToNextBlock()
	{
		m_carried.store(m_enqueue.load(std::memory_order_relaxed) -
			m_dequeue.load(std::memory_order_relaxed), std::memory_order_relaxed);
	}

	//! The consumer's note ids (NoteIds). Only the audio thread's drain may use it, and only while it pops.
	auto noteIds() -> NoteIds& { return m_noteIds; }

	//! GUI thread only, and only while the audio thread cannot be popping and
	//! no producer can be pushing - HostedPlugin::release() turns the producers
	//! off and waits for the pushes in flight first: forget everything queued.
	void reset()
	{
		// Same initial state as the constructor: cell i's sequence is i.
		for (std::size_t i = 0; i < m_cells.size(); ++i)
		{
			m_cells[i].sequence.store(static_cast<std::uint32_t>(i),
				std::memory_order_relaxed);
		}
		m_enqueue.store(0, std::memory_order_relaxed);
		m_dequeue.store(0, std::memory_order_relaxed);
		m_carried.store(0, std::memory_order_relaxed);
		m_noteIds.reset();
	}

private:
	//! @returns true for an event that was still queued when carryRemainingToNextBlock() marked
	//! the queue, and spends one of that mark. The carried events are the first ones popped, so
	//! the count reaches 0 exactly when the last of them is taken - and stays 0 afterwards.
	auto consumeCarried() -> bool
	{
		const auto remaining = m_carried.load(std::memory_order_relaxed);
		if (remaining == 0) { return false; }
		m_carried.store(remaining - 1, std::memory_order_relaxed);
		return true;
	}

	static constexpr std::uint32_t kMask =
		static_cast<std::uint32_t>(kMidiQueueCapacity) - 1;

	struct Cell
	{
		std::atomic<std::uint32_t> sequence{0};
		MidiEventIn event{};
	};

	std::array<Cell, kMidiQueueCapacity> m_cells;
	std::atomic<std::uint32_t> m_enqueue{0};
	std::atomic<std::uint32_t> m_dequeue{0};
	//! How many of the events still queued were queued when the last drain ran out of room (see
	//! carryRemainingToNextBlock()): their offset is an earlier block's, so pop() delivers them
	//! at 0. Bounded by kMidiQueueCapacity and spent one pop at a time, so it cannot go stale and
	//! there is no position to wrap. Written by the consumer, cleared by reset().
	std::atomic<std::uint32_t> m_carried{0};
	NoteIds m_noteIds;
};

} // namespace lmms::vst3

#endif // LMMS_VST3_MIDI_QUEUE_H
