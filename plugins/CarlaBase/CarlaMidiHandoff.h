/*
 * CarlaMidiHandoff.h - fixed-capacity MIDI hand-off at the Carla process boundary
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef LMMS_CARLA_MIDI_HANDOFF_H
#define LMMS_CARLA_MIDI_HANDOFF_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <CarlaNative.h>

#include "MidiEvent.h"
#include "MidiEventToByteSeq.h"
#include "MidiHandoffQueue.h"

namespace lmms
{

//! Queues MIDI from any caller and stages it for one Carla process call on the render thread.
/*! The process callback is a compile-time seam: the instrument passes Carla's native process function, while the
 *  test fixture passes a stand-in with the same NativeMidiEvent boundary. The queue and native event storage are
 *  fixed-capacity members; enqueue and processPeriod allocate and lock nothing.
 *
 *  An offset is a frame of the period that is being rendered when enqueue() is called, so an event that misses its
 *  period's drain (it is pushed while the period is open, after the drain) has no frame of its own in the period
 *  it reaches. processPeriod() delivers such an event at the first frame of that period instead of at an offset of
 *  a buffer that is already rendered, which would add a period of latency and place it at the wrong time
 *  (cluster new-p14-429).
 */
template<std::size_t Capacity>
class CarlaMidiHandoff
{
public:
	auto enqueue(const MidiEvent& event, std::uint32_t offset) noexcept -> bool
	{
		return pushOrRecord(m_queue, m_overflow, makeQueuedEvent(event, offset));
	}

#ifdef LMMS_TESTING
	//! Deterministic contention seam for the producer and refusal path tests.
	template<typename BeforeQueueCompareExchange, typename BeforeStampCompareExchange>
	auto enqueueWithTestHooks(const MidiEvent& event, std::uint32_t offset, std::uint32_t* pushAttempts,
		std::uint32_t* stampAttempts, BeforeQueueCompareExchange&& beforeQueueCompareExchange,
		BeforeStampCompareExchange&& beforeStampCompareExchange) noexcept -> bool
	{
		return pushOrRecordWithTestHooks(m_queue, m_overflow, makeQueuedEvent(event, offset), pushAttempts,
			stampAttempts, static_cast<BeforeQueueCompareExchange&&>(beforeQueueCompareExchange),
			static_cast<BeforeStampCompareExchange&&>(beforeStampCompareExchange));
	}
	#endif

	//! Events refused by the fixed queue, including those refused after the bounded contention retry budget.
	auto droppedEvents() const noexcept -> std::uint64_t { return m_queue.dropped(); }

	//! Refused events recorded for channel all-notes-off recovery.
	auto recordedOverflows() const noexcept -> std::uint64_t { return m_overflow.recorded(); }

#ifdef LMMS_TESTING
	//! Refusals whose channel cut could not be advanced within its bounded contention budget.
	auto failedOverflowStampUpdates() const noexcept -> std::uint64_t { return m_overflow.failedStampUpdates(); }
#endif

	template<typename Process>
	void processPeriod(Process&& process)
	{
		m_eventCount = 0;
		m_orderFloor = 0;
		m_floorTime = 0;
		m_pushFloor = 0;
		// Positions, not frames: the drain takes events in push order, so at this drain's start the queue head
		// is consumed(). Positions below m_lateFrom were queued before the previous period opened (anything the
		// emitted cap left behind belongs to the previous period and keeps its offset); positions in
		// [m_lateFrom, m_freshFrom) were pushed while that period was open, after its drain, so they missed it
		// and are retimed to this period's first frame; positions at or above m_freshFrom were pushed after it
		// closed and keep their offset. The carry-over count comes first in push order, so the late window is
		// offset by it.
		const std::uint64_t drainedAtOpen = m_queue.enqueued();
		const std::uint64_t consumedAtOpen = m_queue.consumed();
		const std::uint64_t carryOver = m_lateFrom > consumedAtOpen ? m_lateFrom - consumedAtOpen : 0;
		const std::uint64_t lateFrom = std::max(m_lateFrom, consumedAtOpen);
		const std::uint64_t lateCount = m_freshFrom > lateFrom ? m_freshFrom - lateFrom : 0;
		std::uint64_t popped = 0;
		drainMidi(m_queue, m_overflow, Capacity,
			[this, &popped, carryOver, lateCount](const HandoffMidiEvent& queued) -> bool
			{
				const std::uint64_t index = popped++;
				const bool late = index >= carryOver && index < carryOver + lateCount;
				m_pushFloor = m_eventCount;
				stageInTimeOrder(queued, late);
				return true;
			},
			[this](int channel) -> bool
			{
				if (m_eventCount >= Capacity) { return false; }
				stageCut(channel);
				return true;
			}, Capacity);

		process(m_events.data(), static_cast<std::uint32_t>(m_eventCount));
		m_eventCount = 0;
		// Record this period's window for the next drain: everything queued before it opened is its own
		// (m_lateFrom, sampled before the drain), and everything pushed while it was open missed it
		// (m_freshFrom, sampled after the callback returns, so a push from inside the callback counts).
		m_lateFrom = drainedAtOpen;
		m_freshFrom = m_queue.enqueued();
	}

private:
	static auto makeQueuedEvent(const MidiEvent& event, std::uint32_t offset) noexcept -> HandoffMidiEvent
	{
		HandoffMidiEvent queued;
		queued.type = static_cast<std::uint8_t>(event.type());
		queued.channel = event.channel();
		queued.param1 = event.param(0);
		queued.param2 = event.param(1);
		queued.offset = offset;
		return queued;
	}

	static auto stageMidiEvent(const HandoffMidiEvent& queued, NativeMidiEvent& native, bool late = false) -> bool
	{
		const MidiEvent event(static_cast<MidiEventTypes>(queued.type), queued.channel, queued.param1, queued.param2);
		std::memset(&native, 0, sizeof(NativeMidiEvent));
		native.port = 0;
		// A late event's offset names a frame of a buffer that is already rendered; it plays at the first frame
		// of the period it does reach instead.
		native.time = late ? 0 : queued.offset;
		const std::size_t written = writeToByteSeq(event, native.data, sizeof(NativeMidiEvent::data));
		if (written) { native.size = static_cast<std::uint8_t>(written); }
		return written != 0;
	}

	//! Inserts one queued event so the staged times never decrease; equal times keep their drain order.
	/*! cluster new-p14-428: Carla's plug-in hosts walk the array in order and play an event whose time is before
	 *  the previous one late, at the previous one's time. Events from concurrent callers arrive in enqueue order,
	 *  so they are ordered here (insertion sort: bounded by Capacity, in place, nothing allocated). An event never
	 *  moves ahead of the latest cut: it was queued after that cut's refusal, so the cut must not end its note;
	 *  an earlier offset is raised to the cut's time instead.
	 *  cluster new-p14-429: a late event (queued before the previous period's callback returned) is retimed to
	 *  frame 0 by stageMidiEvent(), but it is still queued ahead of this period's events, so it must not move
	 *  behind them: retimed to 0 it would otherwise sort to the front, ahead of a fresh offset-0 event queued
	 *  after it. The insertion therefore stops at the position the drain has reached, which keeps the late
	 *  events at the head of the list in push order. */
	void stageInTimeOrder(const HandoffMidiEvent& queued, bool late = false) noexcept
	{
		NativeMidiEvent native;
		if (!stageMidiEvent(queued, native, late)) { return; }
		native.time = std::max(native.time, m_floorTime);
		// An event never moves ahead of the latest cut, and a late event never moves ahead of an event that was
		// queued (and staged) before it: m_pushFloor is the staged count this drain had reached when the event
		// was popped, which is exactly the boundary the late events occupy.
		const std::size_t floor = std::max(m_orderFloor, late ? m_pushFloor : std::size_t{0});
		std::size_t position = m_eventCount;
		while (position > floor && m_events[position - 1].time > native.time)
		{
			m_events[position] = m_events[position - 1];
			--position;
		}
		m_events[position] = native;
		++m_eventCount;
	}

	//! Stages a channel's all-notes-off after everything staged so far, at the latest staged time.
	/*! Events staged before it were queued before its refusal, and the cut must follow them; later events are kept
	 *  behind it by stageInTimeOrder(). */
	void stageCut(int channel) noexcept
	{
		HandoffMidiEvent allNotesOff;
		allNotesOff.type = static_cast<std::uint8_t>(MidiControlChange);
		allNotesOff.channel = static_cast<std::int8_t>(channel);
		allNotesOff.param1 = 123;
		allNotesOff.param2 = 0;
		allNotesOff.offset = m_eventCount > 0 ? m_events[m_eventCount - 1].time : m_floorTime;
		if (!stageMidiEvent(allNotesOff, m_events[m_eventCount])) { return; }
		++m_eventCount;
		m_orderFloor = m_eventCount;
		// A cut advances the staged count for everyone, late events included: it already follows every event
		// staged so far, and those events were queued before the refusal the cut stands in for.
		m_pushFloor = m_eventCount;
		m_floorTime = allNotesOff.offset;
	}

	MidiHandoffQueue<Capacity> m_queue;
	MidiChannelOverflow m_overflow;
	std::array<NativeMidiEvent, Capacity> m_events{};
	std::size_t m_eventCount = 0;
	//! First index a newly staged event may move to: the slot after the latest cut of this period.
	std::size_t m_orderFloor = 0;
	//! Time of the latest cut of this period; later events are not staged before it.
	std::uint32_t m_floorTime = 0;
	//! Queue positions queued before the previous period opened (render thread only): at or above m_lateFrom
	//! and below m_freshFrom a pushed event missed that period's drain.
	std::uint64_t m_lateFrom = 0;
	//! Queue position first pushed after the previous period closed (render thread only).
	std::uint64_t m_freshFrom = 0;
	//! Staged count at the moment the drain popped the current event. A late event is inserted no higher than
	//! this, so retiming it to frame 0 cannot move it ahead of an event queued and staged before it.
	std::size_t m_pushFloor = 0;
};

} // namespace lmms

#endif // LMMS_CARLA_MIDI_HANDOFF_H
