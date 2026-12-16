/*
 * MidiHandoffQueue.h - bounded, lock-free hand-off of MIDI events between the
 *                      threads that send them and the audio thread that plays them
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

#ifndef LMMS_MIDI_HANDOFF_QUEUE_H
#define LMMS_MIDI_HANDOFF_QUEUE_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace lmms
{

//! One MIDI event as plain data, so it can cross a thread boundary without pointers or allocation.
/*!
 * It carries what the instrument hosts forward to their plugins: the type, the
 * channel, the two data bytes (MidiEvent::param()) and the frame offset within
 * the period. The source pointer and the SysEx payload are not kept.
 */
struct HandoffMidiEvent
{
	std::uint8_t type = 0;
	std::int8_t channel = 0;
	std::int16_t param1 = 0;
	std::int16_t param2 = 0;
	std::uint32_t offset = 0;
};

// The queue and its overflow recovery run on the render path. std::atomic is allowed to use an internal
// lock, so a target where these types are not always lock-free would put a mutex on the audio thread.
// Refuse that target at build time instead of assuming the implementation's choice.
static_assert(std::atomic<std::size_t>::is_always_lock_free,
	"the MIDI handoff queue positions must be always lock-free for the audio thread");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
	"the MIDI overflow stamps must be always lock-free for the audio thread");
static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
	"the MIDI overflow flags must be always lock-free for the audio thread");

/*!
 * Bounded multi-producer queue (Vyukov's bounded queue; each cell carries its own
 * sequence number, so producers and the consumer never wait for each other).
 *
 * The contract, which is what makes it safe to use from the audio thread:
 *  - storage is the fixed array inside the object: nothing allocates, nothing locks;
 *  - push() makes at most MaxPushAttempts reservation attempts. A full queue or
 *    exhausted contention budget refuses the event, counts it in dropped() and
 *    returns false, so a producer that cannot be served is never blocked;
 *  - pop() never waits, never loops and returns false when the queue is empty.
 *
 * Events come out in the order their pushes completed. Any number of threads may
 * push; exactly ONE thread may pop (single consumer: pop() is wait-free and has no retry loop).
 *
 * @tparam Capacity number of events; must be a power of two
 * @tparam Event the event type the queue carries. It must be a plain data
 *         type: the queue copies it in and out, and never allocates.
 */
template<std::size_t Capacity, typename Event = HandoffMidiEvent>
class MidiHandoffQueue
{
	static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
		"the capacity must be a power of two, at least 2");

public:
	//! Maximum reservation attempts made by one push(), including the first attempt.
	static constexpr std::uint32_t MaxPushAttempts = 8;
	//! The event type this queue carries.
	using EventType = Event;

	MidiHandoffQueue()
	{
		for (std::size_t i = 0; i < Capacity; ++i)
		{
			m_cells[i].sequence.store(i, std::memory_order_relaxed);
		}
	}

	MidiHandoffQueue(const MidiHandoffQueue&) = delete;
	MidiHandoffQueue& operator=(const MidiHandoffQueue&) = delete;

	//! Queues \a event. @return false when the queue was full or contention exhausted the retry budget
	auto push(const Event& event, std::uint64_t* refusedAt = nullptr) noexcept -> bool
	{
		return pushImpl(event, refusedAt, nullptr, [](std::uint32_t) noexcept {});
	}

#ifdef LMMS_TESTING
	//! Test seam that lets a queue test schedule a competing reservation before a producer's compare-exchange.
	template<typename BeforeCompareExchange>
	auto pushWithTestHook(const Event& event, std::uint64_t* refusedAt,
		std::uint32_t* attemptsUsed, BeforeCompareExchange&& beforeCompareExchange) noexcept -> bool
	{
		return pushImpl(event, refusedAt, attemptsUsed, static_cast<BeforeCompareExchange&&>(beforeCompareExchange));
	}
	#endif

private:
	template<typename BeforeCompareExchange>
	auto pushImpl(const Event& event, std::uint64_t* refusedAt, std::uint32_t* attemptsUsed,
		BeforeCompareExchange&& beforeCompareExchange) noexcept -> bool
	{
		std::size_t position = m_enqueue.load(std::memory_order_relaxed);
		for (std::uint32_t attempt = 1; attempt <= MaxPushAttempts; ++attempt)
		{
			if (attemptsUsed) { *attemptsUsed = attempt; }
			Cell& cell = m_cells[position & Mask];
			const std::size_t sequence = cell.sequence.load(std::memory_order_acquire);
			const auto difference = static_cast<std::intptr_t>(sequence)
				- static_cast<std::intptr_t>(position);
			if (difference == 0)
			{
				beforeCompareExchange(attempt);
				if (m_enqueue.compare_exchange_weak(position, position + 1, std::memory_order_relaxed))
				{
					cell.event = event;
					cell.sequence.store(position + 1, std::memory_order_release);
					return true;
				}
			}
			else if (difference < 0)
			{
				// The cell still holds an event that has not been popped: the queue is full. The position is the number
				// of events queued before this refusal, exactly.
				if (refusedAt) { *refusedAt = position; }
				m_dropped.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			else
			{
				position = m_enqueue.load(std::memory_order_relaxed);
			}
		}

		// Contention used the entire retry budget. Count this refusal just like a full-queue refusal and return
		// the latest reservation position so pushOrRecord() can preserve the overflow cut.
		if (refusedAt) { *refusedAt = m_enqueue.load(std::memory_order_relaxed); }
		m_dropped.fetch_add(1, std::memory_order_relaxed);
		return false;
	}

public:
	//! Takes the oldest queued event into \a event. @return false when the queue is empty
	/*! Single consumer only: there is no retry loop and no compare-exchange. The consumer loads the cell at the
	 *  dequeue position, checks its sequence, copies the event, publishes the cell as free for the next lap and
	 *  advances the position: a constant number of steps on every path (wait-free). Calling pop() from two threads
	 *  is not supported; drainMidi() is the only caller and each host drains from its one render thread. */
	auto pop(Event& event) noexcept -> bool
	{
		const std::size_t position = m_dequeue.load(std::memory_order_relaxed);
		Cell& cell = m_cells[position & Mask];
		const std::size_t sequence = cell.sequence.load(std::memory_order_acquire);
		if (sequence != position + 1) { return false; } // the producer has not published this cell yet: empty
		event = cell.event;
		cell.sequence.store(position + Capacity, std::memory_order_release);
		m_dequeue.store(position + 1, std::memory_order_release);
		return true;
	}

	//! The number of events the queue holds at most.
	static constexpr std::size_t capacity() noexcept { return Capacity; }

	//! Events pushed successfully so far. A position in the stream: events are numbered in push order.
	auto enqueued() const noexcept -> std::uint64_t
	{
		return m_enqueue.load(std::memory_order_acquire);
	}

	//! Events popped so far (written by the single consumer).
	auto consumed() const noexcept -> std::uint64_t
	{
		return m_dequeue.load(std::memory_order_acquire);
	}

	//! Events refused by push() because the queue was full or contention exhausted its retry budget.
	auto dropped() const noexcept -> std::uint64_t
	{
		return m_dropped.load(std::memory_order_relaxed);
	}

private:
	static constexpr std::size_t Mask = Capacity - 1;

	struct Cell
	{
		std::atomic<std::size_t> sequence{0};
		Event event{};
	};

	std::array<Cell, Capacity> m_cells{};
	alignas(64) std::atomic<std::size_t> m_enqueue{0};
	alignas(64) std::atomic<std::size_t> m_dequeue{0};
	std::atomic<std::uint64_t> m_dropped{0};
};

//! Channels whose MIDI the full queue refused, with bounded storage for each pending recovery cut.
/*!
 * When push() refuses an event, the event's channel is recorded together with the number of events queued
 * before the refusal. A cut (all-notes-off for the channel) is due once the consumer has taken that many
 * events, so it lands where the refused event would have been: after the events queued before it, and before
 * any queued after it. Each distinct pending position is kept in a fixed slot; the consumer always selects the
 * earliest one, so a later refusal cannot replace an unserved intermediate cut. Repeated refusals at the same
 * position share one cut.
 *
 * All operations are lock-free and allocate nothing. The per-channel slots cover the largest queue in use (512)
 * positions plus one cut boundary. Slot scans have a fixed bound, and each cut-stamp update makes at most
 * MaxStampUpdateAttempts compare-exchange attempts. A per-channel occupancy count is raised before a slot is
 * published and lowered only after the consumer clears that slot, so the consumer can skip the slot scan when
 * the count is 0 without hiding a slot that a producer published while a clear was resetting the cached stamps.
 * When contention exhausts that budget or the slots are full,
 * the refusal is counted and the channel is flagged "deferred" with one wait-free fetch_or (release), after
 * queuedBefore was read. The single consumer (drainMidi) clears the flags (acquire) and keeps a consumer-private
 * deferred stamp = enqueued() read after the flag + 1. enqueued() only grows, so that stamp is never earlier than
 * the refused event's position. Producers record; the single consumer takes the due cuts with drainMidi().
 */
class MidiChannelOverflow
{
public:
	//! Bit 16 stands for "no channel" (an event with a negative channel): all channels are affected.
	static constexpr std::uint32_t AllChannels = 1u << 16;
	//! Maximum compare-exchange attempts used to advance one channel's cut stamp.
	static constexpr std::uint32_t MaxStampUpdateAttempts = 8;

	//! Records a refused event on \a channel. \a queuedBefore is the queue's enqueued() count at the refusal.
	void record(int channel, std::uint64_t queuedBefore) noexcept
	{
		recordImpl(channel, queuedBefore, nullptr,
			[](std::atomic<std::uint64_t>&, std::uint64_t, std::uint64_t, std::uint32_t) noexcept {},
			[]() noexcept {}, []() noexcept {}, []() noexcept {});
	}

#ifdef LMMS_TESTING
	//! Test seam that creates deterministic stamp contention while using the normal refusal accounting path.
	template<typename BeforeCompareExchange>
	void recordWithTestHook(int channel, std::uint64_t queuedBefore, std::uint32_t* attemptsUsed,
		BeforeCompareExchange&& beforeCompareExchange) noexcept
	{
		recordImpl(channel, queuedBefore, attemptsUsed,
			static_cast<BeforeCompareExchange&&>(beforeCompareExchange), []() noexcept {}, []() noexcept {}, []() noexcept {});
	}

	//! Test seam that pauses the producer after the channel's stamp is raised, after the slot occupancy is announced
	//! (before the slot is published) and after a slot holding the stamp is published (before the earliest-cut cache is
	//! updated). A test runs the consumer from these pause points, which are the windows in which a cut is visible
	//! only in part.
	template<typename AfterRaise, typename AfterAnnounce, typename AfterRemember>
	void recordWithPublicationHooks(int channel, std::uint64_t queuedBefore,
		AfterRaise&& afterRaise, AfterAnnounce&& afterAnnounce, AfterRemember&& afterRemember) noexcept
	{
		recordImpl(channel, queuedBefore, nullptr,
			[](std::atomic<std::uint64_t>&, std::uint64_t, std::uint64_t, std::uint32_t) noexcept {},
			static_cast<AfterRaise&&>(afterRaise), static_cast<AfterAnnounce&&>(afterAnnounce),
			static_cast<AfterRemember&&>(afterRemember));
	}
#endif

	//! The stamp of the channel's pending cut, or 0. A cut is due when consumed() reaches stamp - 1.
	auto stamp(int channel) const noexcept -> std::uint64_t
	{
		return sharedStamp(static_cast<std::size_t>(channel));
	}

	//! Whether the channel's cut is due, given that \a consumed events have been taken from the queue.
	auto due(int channel, std::uint64_t consumed) const noexcept -> bool
	{
		const auto value = stamp(channel);
		return value != 0 && value - 1 <= consumed;
	}

	//! A channel's earliest pending cut as seen by the consumer, from its shared or consumer-private deferred stamp.
	//! Convertible to bool: whether the cut is due.
	struct DueCut
	{
		std::uint64_t shared = 0; //!< the earliest shared stamp that was read (0 if none)
		std::uint64_t effective = 0; //!< the earliest pending shared or deferred stamp
		bool deferred = false;    //!< whether a deferred stamp contributed
		bool due = false;
		explicit operator bool() const noexcept { return due; }
	};

	//! Consumer only. Picks up channels whose stamp update was refused by contention (see class comment).
	//! \a queue is read for enqueued() only after the flags were taken, so the stamp is not before the refusal.
	template<typename Queue>
	void collectDeferred(const Queue& queue) noexcept
	{
		if (m_deferredFlags.load(std::memory_order_relaxed) == 0) { return; }
		const auto flags = m_deferredFlags.exchange(0, std::memory_order_acquire);
		if (flags == 0) { return; }
		const std::uint64_t deferredStamp = queue.enqueued() + 1;
		for (std::size_t channel = 0; channel < 16; ++channel)
		{
			if ((flags & (1u << channel)) != 0 && m_deferredStamp[channel] < deferredStamp)
			{
				m_deferredStamp[channel] = deferredStamp;
			}
		}
	}

	//! Consumer only. Picks the earliest shared or deferred cut, due when consumed() reaches effective - 1.
	auto dueCut(int channel, std::uint64_t consumed) const noexcept -> DueCut
	{
		return dueCutImpl(channel, consumed, []() noexcept {});
	}

#ifdef LMMS_TESTING
	//! Consumer test seam: dueCut() that runs \a betweenReads after the slot occupancy was read and before the latest
	//! raised stamp is read, so a producer can publish a refusal in exactly that window.
	template<typename BetweenReads>
	auto dueCutWithTestHook(int channel, std::uint64_t consumed, BetweenReads&& betweenReads) const noexcept -> DueCut
	{
		return dueCutImpl(channel, consumed, static_cast<BetweenReads&&>(betweenReads));
	}
#endif

	//! Consumer only. Clears a cut that was sent at sent.effective: the deferred stamp and shared stamps covered by it
	//! (<= effective), in at most MaxStampUpdateAttempts compare-exchanges per shared stamp. A value above effective is
	//! a later refusal and keeps its own cut. If the attempts run out under contention the covered stamp stays pending
	//! and one redundant cut at the same point may follow (counted in testing builds).
	void clear(int channel, const DueCut& sent) noexcept
	{
		if (sent.deferred && m_deferredStamp[static_cast<std::size_t>(channel)] <= sent.effective)
		{
			m_deferredStamp[static_cast<std::size_t>(channel)] = 0;
		}
		const auto index = static_cast<std::size_t>(channel);
		for (auto& pending : m_pendingCutAt[index])
		{
			if (clearCovered(pending, sent.effective)) { m_pendingUsed[index].fetch_sub(1, std::memory_order_seq_cst); }
		}
		clearCovered(m_earliestCutAt[index], sent.effective);
		clearCovered(m_cutAt[index], sent.effective);
		refreshEarliest(index);
	}

	//! Clears the matching shared stamps once a cut has been sent. Later refusals are kept.
	void clear(int channel, std::uint64_t sentStamp) noexcept
	{
		DueCut sent;
		sent.shared = sentStamp;
		sent.effective = sentStamp;
		clear(channel, sent);
	}

	//! Events refused by a full queue, since construction.
	auto recorded() const noexcept -> std::uint64_t
	{
		return m_recorded.load(std::memory_order_relaxed);
	}

#ifdef LMMS_TESTING
	//! Slot probes the pending-cut fallback scan made. A drain with no cut pending must make none: the
	//! fallback scans the 513 slots of a channel, so repeating it per event would cost over a million loads.
	auto pendingSlotReads() const noexcept -> std::uint64_t
	{
		return m_pendingSlotReads.load(std::memory_order_relaxed);
	}

	//! Cuts after which a covered shared stamp could not be cleared within the bounded budget (a redundant cut may follow).
	auto unclearedCoveredStamps() const noexcept -> std::uint64_t
	{
		return m_unclearedCoveredStamps.load(std::memory_order_relaxed);
	}

	//! Refused events for which stamp contention exhausted the bounded update budget.
	auto failedStampUpdates() const noexcept -> std::uint64_t
	{
		return m_failedStampUpdates.load(std::memory_order_relaxed);
	}
#endif

private:
	static constexpr std::size_t MaxPendingCuts = 513;
	struct SharedStamp
	{
		std::uint64_t stamp = 0;
		bool ordered = false;
	};

	template<typename BetweenReads>
	auto dueCutImpl(int channel, std::uint64_t consumed, BetweenReads&& betweenReads) const noexcept -> DueCut
	{
		DueCut result;
		const auto index = static_cast<std::size_t>(channel);
		const auto shared = sharedCut(index, betweenReads);
		result.shared = shared.stamp;
		const auto deferredStamp = m_deferredStamp[index];
		result.effective = effectiveStamp(shared, deferredStamp);
		result.deferred = deferredStamp != 0 && deferredStamp == result.effective;
		result.due = result.effective != 0 && result.effective - 1 <= consumed;
		return result;
	}

	template<typename BeforeCompareExchange, typename AfterRaise, typename AfterAnnounce, typename AfterRemember>
	auto recordChannel(std::size_t index, std::uint64_t stamp, std::uint32_t* attemptsUsed,
		BeforeCompareExchange&& beforeCompareExchange, AfterRaise&& afterRaise, AfterAnnounce&& afterAnnounce,
		AfterRemember&& afterRemember) noexcept -> bool
	{
		if (!raise(m_cutAt[index], stamp, attemptsUsed,
			static_cast<BeforeCompareExchange&&>(beforeCompareExchange))) { return false; }
		afterRaise();
		if (!remember(index, stamp, afterAnnounce)) { return false; }
		afterRemember();
		return lower(m_earliestCutAt[index], stamp);
	}

	template<typename BeforeCompareExchange, typename AfterRaise, typename AfterAnnounce, typename AfterRemember>
	void recordImpl(int channel, std::uint64_t queuedBefore, std::uint32_t* attemptsUsed,
		BeforeCompareExchange&& beforeCompareExchange, AfterRaise&& afterRaise, AfterAnnounce&& afterAnnounce,
		AfterRemember&& afterRemember) noexcept
	{
		const std::uint64_t stamp = queuedBefore + 1; // 0 is "nothing pending"
		std::uint32_t failedChannels = 0;
		if (channel >= 0 && channel < 16)
		{
			const auto index = static_cast<std::size_t>(channel);
			if (!recordChannel(index, stamp, attemptsUsed,
				static_cast<BeforeCompareExchange&&>(beforeCompareExchange), afterRaise, afterAnnounce, afterRemember)) { failedChannels = 1u << channel; }
		}
		else
		{
			for (std::size_t index = 0; index < m_cutAt.size(); ++index)
			{
				if (!recordChannel(index, stamp, attemptsUsed, beforeCompareExchange, afterRaise, afterAnnounce, afterRemember)) { failedChannels |= 1u << index; }
			}
		}
		if (failedChannels != 0)
		{
			m_failedStampUpdates.fetch_add(1, std::memory_order_relaxed);
			// Budget exhausted: the shared stamp may be lower than this refusal. Hand the cut to the consumer,
			// after queuedBefore was read (it was, by the caller): release pairs with the consumer's acquire.
			m_deferredFlags.fetch_or(failedChannels, std::memory_order_release);
		}
		m_recorded.fetch_add(1, std::memory_order_relaxed);
	}

	template<typename BetweenReads>
	auto sharedCut(std::size_t index, BetweenReads&& betweenReads) const noexcept -> SharedStamp
	{
		SharedStamp result;
		result.stamp = m_earliestCutAt[index].load(std::memory_order_acquire);
		result.ordered = result.stamp != 0;
		if (result.ordered) { return result; }
		// The drain's no-cut fast path: when no slot is announced, the raised stamp is all there is (two loads per
		// channel instead of a scan of MaxPendingCuts slots). Read order matters: the cache, then the occupancy, then
		// the slots, and the raised stamp LAST. A producer raises the stamp before it announces and publishes a slot,
		// so a stamp read after the occupancy is at least as fresh as that occupancy, and a refusal the consumer's
		// earlier reads missed is still seen through it. The count, unlike m_cutAt, is never reset by a clear that a
		// producer's publication raced with.
		const auto used = m_pendingUsed[index].load(std::memory_order_seq_cst);
		betweenReads();
		const auto pending = used == 0 ? std::uint64_t{0} : pendingStamp(index);
		const auto latest = m_cutAt[index].load(std::memory_order_acquire);
		result.ordered = pending != 0;
		// Without a published slot, "ordered" stays false: the raised stamp alone is not a published refusal position,
		// so a deferred stamp may still move the cut later (the remember that would have published the slot failed).
		result.stamp = pending == 0 || (latest != 0 && latest < pending) ? latest : pending;
		return result;
	}

	static auto effectiveStamp(const SharedStamp& shared, std::uint64_t deferred) noexcept -> std::uint64_t
	{
		if (!shared.ordered && shared.stamp != 0 && deferred > shared.stamp) { return deferred; }
		if (shared.stamp == 0) { return deferred; }
		if (deferred == 0 || shared.stamp < deferred) { return shared.stamp; }
		return deferred;
	}

	template<typename BeforeCompareExchange>
	static auto raise(std::atomic<std::uint64_t>& cut, std::uint64_t stamp, std::uint32_t* attemptsUsed,
		BeforeCompareExchange&& beforeCompareExchange) noexcept -> bool
	{
		auto current = cut.load(std::memory_order_relaxed);
		for (std::uint32_t attempt = 1; current < stamp && attempt <= MaxStampUpdateAttempts; ++attempt)
		{
			if (attemptsUsed) { *attemptsUsed = attempt; }
			beforeCompareExchange(cut, current, stamp, attempt);
			if (cut.compare_exchange_weak(current, stamp, std::memory_order_acq_rel)) { return true; }
		}
		return current >= stamp;
	}

	//! Adds one distinct pending position without growing or waiting for another producer.
	template<typename AfterAnnounce>
	auto remember(std::size_t index, std::uint64_t stamp, AfterAnnounce&& afterAnnounce) noexcept -> bool
	{
		auto& used = m_pendingUsed[index];
		for (auto& cut : m_pendingCutAt[index])
		{
			auto current = cut.load(std::memory_order_acquire);
			if (current == stamp) { return true; }
			if (current == 0)
			{
				// Announce the occupancy before publishing the slot. The consumer's no-cut fast path reads this
				// count and never m_cutAt, whose value a clear can reset after a producer raised it; announcing
				// first means a published slot cannot be hidden from the drain.
				used.fetch_add(1, std::memory_order_seq_cst);
				afterAnnounce();
				if (cut.compare_exchange_strong(current, stamp, std::memory_order_acq_rel)) { return true; }
				used.fetch_sub(1, std::memory_order_seq_cst); // the slot was taken meanwhile; try the next one
				if (current == stamp) { return true; }
			}
		}
		return false;
	}

	//! Finds the earliest slot stamp when the cached earliest value is temporarily empty.
	auto pendingStamp(std::size_t index) const noexcept -> std::uint64_t
	{
		std::uint64_t earliest = 0;
		for (const auto& pending : m_pendingCutAt[index])
		{
#ifdef LMMS_TESTING
			m_pendingSlotReads.fetch_add(1, std::memory_order_relaxed);
#endif
			const auto value = pending.load(std::memory_order_acquire);
			if (value != 0 && (earliest == 0 || value < earliest)) { earliest = value; }
		}
		return earliest;
	}

	auto sharedStamp(std::size_t index) const noexcept -> std::uint64_t
	{
		const auto cached = m_earliestCutAt[index].load(std::memory_order_acquire);
		if (cached != 0) { return cached; }
		// Same read order as sharedCut(): the occupancy, the slots, and the raised stamp last.
		const auto used = m_pendingUsed[index].load(std::memory_order_seq_cst);
		const auto pending = used == 0 ? std::uint64_t{0} : pendingStamp(index);
		const auto latest = m_cutAt[index].load(std::memory_order_acquire);
		return pending == 0 || (latest != 0 && latest < pending) ? latest : pending;
	}

	//! Rebuilds the cached earliest value after clearing the cuts covered by one sent recovery cut.
	void refreshEarliest(std::size_t index) noexcept
	{
		const auto pending = pendingStamp(index);
		const auto latest = m_cutAt[index].load(std::memory_order_acquire);
		const auto earliest = pending == 0 || (latest != 0 && latest < pending) ? latest : pending;
		if (earliest != 0 && !lower(m_earliestCutAt[index], earliest))
		{
			m_deferredFlags.fetch_or(1u << index, std::memory_order_release);
		}
	}

	//! Keeps the earliest pending cut without moving it later; attempts stay bounded under producer contention.
	static auto lower(std::atomic<std::uint64_t>& cut, std::uint64_t stamp) noexcept -> bool
	{
		auto current = cut.load(std::memory_order_relaxed);
		for (std::uint32_t attempt = 1; attempt <= MaxStampUpdateAttempts; ++attempt)
		{
			const auto next = current == 0 || stamp < current ? stamp : current;
			if (cut.compare_exchange_weak(current, next, std::memory_order_acq_rel)) { return true; }
		}
		return false;
	}

	//! Consumer only. Clears a shared stamp covered by a sent cut with a bounded number of compare-exchanges.
	//! @return whether the stamp was cleared (the caller keeps the slot occupancy count in step).
	auto clearCovered(std::atomic<std::uint64_t>& cut, std::uint64_t effective) noexcept -> bool
	{
		auto current = cut.load(std::memory_order_acquire);
		for (std::uint32_t attempt = 1; current != 0 && current <= effective; ++attempt)
		{
			if (attempt > MaxStampUpdateAttempts)
			{
				m_unclearedCoveredStamps.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			if (cut.compare_exchange_weak(current, 0, std::memory_order_acq_rel)) { return true; }
		}
		return false;
	}

	std::array<std::atomic<std::uint64_t>, 16> m_cutAt{};
	std::array<std::atomic<std::uint64_t>, 16> m_earliestCutAt{};
	std::array<std::array<std::atomic<std::uint64_t>, MaxPendingCuts>, 16> m_pendingCutAt{};
	//! Published slots per channel that the consumer has not cleared yet. A producer adds one before it publishes
	//! a slot and the single consumer subtracts one only after clearing it, so 0 means "no slot can be hidden".
	std::array<std::atomic<std::uint32_t>, 16> m_pendingUsed{};
	std::atomic<std::uint64_t> m_recorded{0};
	std::atomic<std::uint64_t> m_failedStampUpdates{0};
	std::atomic<std::uint64_t> m_unclearedCoveredStamps{0};
	//! Declared in every build: classes that embed this one (RemotePlugin.h) are compiled both with and without
	//! LMMS_TESTING, and a test-only member would move their layout apart and break the vtable thunks they share.
	//! Only pendingStamp() touches it, and only in testing builds; the value stays zero in product builds.
	//! No [[maybe_unused]] here: GCC 11 (ubuntu-22.04) warns "'maybe_unused' attribute ignored" on a
	//! data member and -Werror=attributes makes it an error; members draw no unused warning anyway.
	mutable std::atomic<std::uint64_t> m_pendingSlotReads{0};
	std::atomic<std::uint32_t> m_deferredFlags{0};
	std::array<std::uint64_t, 16> m_deferredStamp{}; //!< consumer-private; never touched by producers
};

//! Pushes \a event, or records its channel (with the queue's position) when push() refuses it. Never blocks.
template<std::size_t Capacity>
auto pushOrRecord(MidiHandoffQueue<Capacity>& queue, MidiChannelOverflow& overflow,
	const HandoffMidiEvent& event) noexcept -> bool
{
	std::uint64_t queuedBefore = 0;
	if (queue.push(event, &queuedBefore)) { return true; }
	overflow.record(event.channel, queuedBefore);
	return false;
}

#ifdef LMMS_TESTING
//! Exercises queue exhaustion and overflow recording while injecting deterministic contention in both stages.
template<std::size_t Capacity, typename BeforeQueueCompareExchange, typename BeforeStampCompareExchange>
auto pushOrRecordWithTestHooks(MidiHandoffQueue<Capacity>& queue, MidiChannelOverflow& overflow,
	const HandoffMidiEvent& event, std::uint32_t* pushAttempts, std::uint32_t* stampAttempts,
	BeforeQueueCompareExchange&& beforeQueueCompareExchange,
	BeforeStampCompareExchange&& beforeStampCompareExchange) noexcept -> bool
{
	std::uint64_t queuedBefore = 0;
	if (queue.pushWithTestHook(event, &queuedBefore, pushAttempts,
		static_cast<BeforeQueueCompareExchange&&>(beforeQueueCompareExchange))) { return true; }
	overflow.recordWithTestHook(event.channel, queuedBefore, stampAttempts,
		static_cast<BeforeStampCompareExchange&&>(beforeStampCompareExchange));
	return false;
}
#endif

//! Drains the queue in order, for the single consumer. At most \a maxEvents events are taken per call; the rest
//! stay queued, so the work per period is bounded.
/*!
 * \a emitEvent(const HandoffMidiEvent&) -> bool sends one event. It returns false when the event could not be
 * sent; the emitter then keeps it (for instance in a pending frame), and the drain stops.
 * \a emitCut(int channel) -> bool sends a channel's all-notes-off. It returns false when it could not be sent,
 * and the drain stops with the cut still pending.
 *
 * A cut is sent before the first event that was queued after its refusal, so a note started after the refusal
 * is not cut by it (except when stamp contention deferred it: then it is sent later, never earlier). \a maxEvents caps queue events taken; \a maxEmittedEvents caps both queue events and cuts
 * successfully emitted. Remaining events and cuts stay queued or pending for the next call.
 */
template<std::size_t Capacity, typename EmitEvent, typename EmitCut>
void drainMidi(MidiHandoffQueue<Capacity>& queue, MidiChannelOverflow& overflow, std::size_t maxEvents,
	EmitEvent&& emitEvent, EmitCut&& emitCut,
	std::size_t maxEmittedEvents = std::numeric_limits<std::size_t>::max())
{
	std::size_t taken = 0;
	std::size_t emitted = 0;
	for (;;)
	{
		overflow.collectDeferred(queue);
		const auto consumed = queue.consumed();
		for (int channel = 0; channel < 16; ++channel)
		{
			const auto dueCut = overflow.dueCut(channel, consumed);
			if (!dueCut) { continue; }
			if (emitted >= maxEmittedEvents) { return; }
			if (!emitCut(channel)) { return; }
			++emitted;
			overflow.clear(channel, dueCut);
		}
		if (taken >= maxEvents || emitted >= maxEmittedEvents) { return; }

		HandoffMidiEvent event;
		if (!queue.pop(event)) { return; }
		++taken;
		if (!emitEvent(event)) { return; }
		++emitted;
	}
}

} // namespace lmms

#endif // LMMS_MIDI_HANDOFF_QUEUE_H
