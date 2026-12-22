/*
 * ClapNoteQueue.h - the note-event path between LMMS' MIDI route and a CLAP
 *                   plug-in (SPEC A11-A14, feature row 79 / board task #669)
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

#ifndef LMMS_CLAP_NOTE_QUEUE_H
#define LMMS_CLAP_NOTE_QUEUE_H

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>

#include <QString>

namespace lmms::clap
{

/*!
 * One note input port as clap.note-ports reports it.
 *
 * Deliberately free of CLAP types, like ClapBusMap.h's PortDescriptor: the
 * mapping is data, and the host/control halves read it without a clap.h
 * dependency. `supportedDialects`/`preferredDialect` are the CLAP dialect
 * bitfield values (clap_note_dialect) kept as plain integers for the same
 * reason.
 */
struct NotePortDescriptor
{
	//! plug-in scoped port id (clap_note_port_info_t::id)
	std::uint32_t id = 0;
	QString name;
	//! bitfield of clap_note_dialect values the port accepts
	std::uint32_t supportedDialects = 0;
	//! the one dialect the port would rather be driven with
	std::uint32_t preferredDialect = 0;
	//! true for the port the host delivers its notes to
	bool preferred = false;
};

//! clap_note_dialect values, named here so the note-path code and the control
//! surface do not have to include clap.h to read a dialect out of a report.
enum NoteDialect : std::uint32_t
{
	NoteDialectClap = 1u << 0,     //!< clap_event_note (the host's own dialect)
	NoteDialectMidi = 1u << 1,     //!< clap_event_midi
	NoteDialectMidiMpe = 1u << 2,  //!< clap_event_midi with MPE
	NoteDialectMidi2 = 1u << 3,    //!< clap_event_midi2
};

//! One note event on its way from LMMS' MIDI route to a plug-in's input event
//! list. Plain data by design: the queue between the two is a fixed-size array
//! of these, so a block that carries notes never allocates.
struct NoteEventIn
{
	std::uint8_t type = 0;        //!< CLAP_EVENT_NOTE_ON / _OFF / _CHOKE / _EXPRESSION
	std::uint8_t channel = 0;     //!< 0 .. 15 (LMMS' MIDI channel)
	std::int16_t key = 0;         //!< 0 .. 127; -1 for an expression that applies to the channel
	double velocity = 0.0;         //!< a note-on's CLAP 0 .. 1 velocity, unrounded; 0 for note-off/choke
	std::int32_t frameOffset = 0; //!< frames from the start of the block
	std::uint8_t expressionId = 0; //!< CLAP_NOTE_EXPRESSION_*, for CLAP_EVENT_NOTE_EXPRESSION (E11)
	double value = 0.0;           //!< the expression's value in CLAP's own range; a CLAP_EVENT_PARAM_MOD's amount
	std::uint32_t paramId = 0;    //!< 0.5.0 MX-120: the parameter a CLAP_EVENT_PARAM_MOD modulates for one note
};

//! How many note events one block can carry. Fixed at compile time so the
//! audio thread sizes its CLAP event list once, in prepare(), and never grows
//! it while processing.
inline constexpr int kMaxNoteEventsPerBlock = 256;

//! Bound on the queue between the MIDI route and the audio thread. A power of
//! two: the ring masks its index. A full queue drops the event and counts it
//! (NoteCounters::dropped) instead of growing or blocking - except a release,
//! which NoteQueue defers instead (see NoteQueue::push).
inline constexpr std::size_t kNoteQueueCapacity = 1024;

//! CLAP_EVENT_NOTE_OFF / CLAP_EVENT_NOTE_CHOKE, named here so the queue can tell
//! a release without clap.h (ClapHostNotes.cpp asserts they match).
inline constexpr std::uint8_t kNoteEventOff = 1;
inline constexpr std::uint8_t kNoteEventChoke = 2;

//! frameOffset of a release the queue deferred: its own frame was not kept, so it
//! goes to the last frame of the block it is delivered in (ClapHost.cpp sliceNotes
//! bounds it), after every note that block carries.
inline constexpr std::int32_t kDeferredReleaseFrame = std::numeric_limits<std::int32_t>::max();

//! What the note path has actually done, in relaxed atomics: the audio path
//! increments, `plugin.host_notes` reads. Unsigned and process-lifetime, like
//! the chunking counters (include/PluginHostChunking.h).
struct NoteCounters
{
	std::uint32_t pushed = 0;    //!< events handed to the queue
	std::uint32_t dropped = 0;   //!< events a full queue refused
	std::uint32_t delivered = 0; //!< events put into a plug-in's input list
	std::uint32_t ports = 0;     //!< note INPUT ports the loaded plug-in declares
	std::uint32_t played = 0;    //!< note-on events delivered (voices started)
};

/*!
 * Bounded, lock free, thread safe queue of NoteEventIn.
 *
 * The producers are LMMS' MIDI route - the audio thread when a NotePlayHandle
 * built during the current period delivers an event, the MIDI/GUI thread for
 * live input - and the consumer is HostedPlugin::process() on the audio
 * thread. That is a multi-producer / single-consumer mix, so a
 * single-producer ring would be wrong and a lock is not allowed on the audio
 * path. This is the same bounded ring with a per-slot sequence number the VST3
 * lane uses (plugins/Vst3Effect/Vst3MidiQueue.h): every operation is one
 * compare-exchange, one plain store and one release store. It allocates
 * nothing, never grows, never blocks and never spins unboundedly - a full
 * queue refuses the event, and the caller counts it. A release is the one
 * exception: it is deferred, not refused (push()), at the cost of a few atomic
 * read-modify-writes on that overflow path only.
 */
class NoteQueue
{
public:
	NoteQueue()
	{
		// A cell's sequence number says which lap of the ring it belongs to:
		// cell i starts at i so that the very first push to any slot in the
		// first lap is recognised as "this slot is free for position i".
		for (std::size_t i = 0; i < m_cells.size(); ++i)
		{
			m_cells[i].sequence.store(static_cast<std::uint32_t>(i),
				std::memory_order_relaxed);
		}
	}

	/*!
	 * @returns false when the event is dropped: the ring is full, or a deferred
	 * release is still outstanding and the event is not a release.
	 *
	 * A note-off or choke is never dropped: one the full ring refuses is kept
	 * per channel and key and pop() hands it out once everything queued before
	 * it is out (BUG new-p12-348: a dropped release left the voice sounding).
	 * Until then every other event is refused, so nothing queued after the
	 * lost release can overtake it and the ring drains within a few blocks;
	 * later releases join the deferred set for the same reason.
	 */
	auto push(const NoteEventIn& event) -> bool
	{
		const bool release = isRelease(event);
		if (m_outstandingReleases.load(std::memory_order_acquire) != 0)
		{
			return release && deferRelease(event);
		}
		return enqueue(event) || (release && deferRelease(event));
	}

	//! Consumer only. @returns false when the queue is empty
	//!
	//! Slots claimed before the last reset() are forgotten as they come out:
	//! one producer may still have been filling its slot when reset() ran, so
	//! reset() cannot drain past it and leaves the rest to the consumer here.
	//! Bounded: at most a ring's worth of positions lie behind the horizon.
	auto pop(NoteEventIn* event) -> bool
	{
		while (dequeue(event))
		{
			if (!m_discarding) { return true; }
			m_discarding = m_dequeue.load(std::memory_order_relaxed) != m_discardEnd;
		}
		return popDeferredRelease(event);
	}

	//! Main thread only, and only while the audio thread cannot be popping
	//! (prepare() calls it): forget everything queued.
	//!
	//! The PRODUCERS may still be running: live MIDI input reaches push() from
	//! its own thread without the engine's change lock (InstrumentTrack::
	//! processInEvent). So nothing here rewrites a slot's sequence or the
	//! indices under a producer (cluster 1894: a push that claimed its slot
	//! before such a rewrite published it after, a lap out of step with the
	//! indices). Instead every position claimed so far - m_enqueue now - is the
	//! horizon: pop() discards each slot before it as it is published, so a
	//! push that completed behind a slot another producer has reserved but not
	//! yet filled is forgotten too, and so is that reserved slot's late event.
	//! A push that claims after this point is not held back by the horizon
	//! (one that lands while the drain runs may go with it). The drain takes
	//! what is already published, and the deferred releases, now; it is bounded
	//! even if a producer keeps pushing: one pass of the ring, every
	//! deferred-release flag, and the pop that settles them.
	void reset()
	{
		m_discardEnd = m_enqueue.load(std::memory_order_acquire);
		m_discarding = m_dequeue.load(std::memory_order_relaxed) != m_discardEnd;
		NoteEventIn discarded;
		for (std::size_t i = 0; i < kResetDrainBound && pop(&discarded); ++i) {}
	}

private:
	//! Test seam (ClapNoteQueueTest): drives claim() and publish() one at a time, so a reset() can be put
	//! between a producer's two halves deterministically, without threads.
	friend struct NoteQueueTestAccess;

	static constexpr std::uint32_t kMask =
		static_cast<std::uint32_t>(kNoteQueueCapacity) - 1;
	//! one deferred-release flag per (kind, channel, key): off and choke, 16 x 128
	static constexpr std::size_t kKeysPerKind = 16 * 128;
	static constexpr std::size_t kDeferredWords = 2 * kKeysPerKind / 32;
	//! reset()'s pops: a full ring, then every deferred release, then the settling pop
	static constexpr std::size_t kResetDrainBound = kNoteQueueCapacity + 2 * kKeysPerKind + 1;
	static_assert(std::atomic<std::uint32_t>::is_always_lock_free);

	static auto isRelease(const NoteEventIn& event) -> bool
	{
		return event.type == kNoteEventOff || event.type == kNoteEventChoke;
	}

	//! Any producer: remember a release the ring could not take. Coalesces a
	//! second release of the same key and kind (one release ends the voice).
	auto deferRelease(const NoteEventIn& event) -> bool
	{
		if (event.channel > 15 || event.key < 0 || event.key > 127) { return false; }
		const auto index = (event.type == kNoteEventChoke ? kKeysPerKind : 0) +
			static_cast<std::size_t>(event.channel) * 128 + static_cast<std::size_t>(event.key);
		const auto mask = std::uint32_t{1} << (index % 32);
		// Counted before the flag is set, so the consumer cannot settle the count
		// to zero while this release is between the two steps.
		m_outstandingReleases.fetch_add(1, std::memory_order_acq_rel);
		if ((m_deferred[index / 32].fetch_or(mask, std::memory_order_acq_rel) & mask) != 0)
		{
			m_outstandingReleases.fetch_sub(1, std::memory_order_acq_rel);
		}
		return true;
	}

	//! Consumer only, with the ring empty: hand out one deferred release, at the
	//! end of the block so it sorts after every note popped before it. With none
	//! left, settle the ones handed out so producers are accepted again - in a
	//! pop that returns false, so nothing pushed after that is in this block.
	auto popDeferredRelease(NoteEventIn* event) -> bool
	{
		if (m_outstandingReleases.load(std::memory_order_acquire) == 0) { return false; }
		for (std::size_t w = 0; w < kDeferredWords; ++w)
		{
			const auto bits = m_deferred[w].load(std::memory_order_acquire);
			if (bits == 0) { continue; }
			const auto bit = static_cast<std::size_t>(std::countr_zero(bits));
			m_deferred[w].fetch_and(~(std::uint32_t{1} << bit), std::memory_order_acq_rel);
			++m_handedOut;
			const auto index = w * 32 + bit;
			*event = NoteEventIn{};
			event->type = index >= kKeysPerKind ? kNoteEventChoke : kNoteEventOff;
			event->channel = static_cast<std::uint8_t>((index % kKeysPerKind) / 128);
			event->key = static_cast<std::int16_t>(index % 128);
			event->frameOffset = kDeferredReleaseFrame;
			return true;
		}
		m_outstandingReleases.fetch_sub(m_handedOut, std::memory_order_acq_rel);
		m_handedOut = 0;
		return false;
	}

	auto enqueue(const NoteEventIn& event) -> bool
	{
		std::uint32_t position = 0;
		if (!claim(&position)) { return false; }
		publish(position, event);
		return true;
	}

	//! Any producer, first half of a push: reserve the next slot. @returns false when the ring is full.
	auto claim(std::uint32_t* claimed) -> bool
	{
		auto position = m_enqueue.load(std::memory_order_relaxed);
		while (true)
		{
			auto& cell = m_cells[position & kMask];
			const auto sequence = cell.sequence.load(std::memory_order_acquire);
			const auto difference = static_cast<std::int32_t>(sequence) -
				static_cast<std::int32_t>(position);
			if (difference == 0)
			{
				if (m_enqueue.compare_exchange_weak(position, position + 1,
						std::memory_order_relaxed))
				{
					*claimed = position;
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

	//! The producer that claimed @a position, second half of a push: store the event and hand the
	//! slot to the consumer.
	void publish(std::uint32_t position, const NoteEventIn& event)
	{
		auto& cell = m_cells[position & kMask];
		cell.event = event;
		cell.sequence.store(position + 1, std::memory_order_release);
	}

	auto dequeue(NoteEventIn* event) -> bool
	{
		auto position = m_dequeue.load(std::memory_order_relaxed);
		while (true)
		{
			auto& cell = m_cells[position & kMask];
			const auto sequence = cell.sequence.load(std::memory_order_acquire);
			const auto difference = static_cast<std::int32_t>(sequence) -
				static_cast<std::int32_t>(position + 1);
			if (difference == 0)
			{
				if (m_dequeue.compare_exchange_weak(position, position + 1,
						std::memory_order_relaxed))
				{
					*event = cell.event;
					cell.sequence.store(position + kNoteQueueCapacity,
						std::memory_order_release);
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

	struct Cell
	{
		std::atomic<std::uint32_t> sequence{0};
		NoteEventIn event{};
	};

	std::array<Cell, kNoteQueueCapacity> m_cells;
	std::atomic<std::uint32_t> m_enqueue{0};
	std::atomic<std::uint32_t> m_dequeue{0};
	//! releases a full ring refused, one flag per kind, channel and key
	std::array<std::atomic<std::uint32_t>, kDeferredWords> m_deferred{};
	//! deferred releases not yet settled by the consumer; non-zero refuses non-releases
	std::atomic<std::uint32_t> m_outstandingReleases{0};
	//! consumer only: deferred releases popped since the last settle
	std::uint32_t m_handedOut = 0;
	//! consumer only: m_enqueue when reset() last ran - slots before it are forgotten
	std::uint32_t m_discardEnd = 0;
	//! consumer only: m_dequeue has not yet reached m_discardEnd
	bool m_discarding = false;
};

} // namespace lmms::clap

#endif // LMMS_CLAP_NOTE_QUEUE_H
