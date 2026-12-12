/*
 * ModulationVoices.cpp - 0.5.0 MX-120: the sounding notes a per-voice
 *                        modulator runs one cycle for.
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

#include "ModulationVoices.h"

namespace lmms
{

std::atomic<ModulationVoices::FindHitHook> ModulationVoices::s_findHitHook{nullptr};
std::atomic<ModulationVoices::FindHitHook> ModulationVoices::s_heldHook{nullptr};

void ModulationVoices::announceFindHit() noexcept
{
	if (const FindHitHook hook = s_findHitHook.load(std::memory_order_acquire)) { hook(); }
}

auto ModulationVoices::find(int track, int channel, int key) const noexcept -> int
{
	const std::uint32_t generation = currentGeneration();
	for (int i = 0; i < VoiceCount; ++i)
	{
		const Slot& slot = m_slots[static_cast<std::size_t>(i)];
		const std::uint32_t state = slot.state.load(std::memory_order_acquire);
		const State kind = kindOf(state);
		if ((kind != Live && kind != Held) || generationOf(state) != generation) { continue; }
		if (matches(slot, track, channel, key)) { announceFindHit(); return i; }
	}
	return -1;
}

void ModulationVoices::noteOn(int track, int channel, int key, double seconds) noexcept
{
	// A retriggered note restarts its own voice rather than taking a second one. find() is only a
	// hint: the slot may be freed and re-claimed by another note before the restart writes it (the
	// Live word repeats across that reuse in one pool generation), so the restart is taken Held
	// and revalidated there; a slot that no longer holds this note is decided again from scratch
	// - re-found, or claimed as a new voice - never written blind. A held slot find() returns is
	// this same note's voice (its fields are stable while Held), so a concurrent retrigger waits
	// out its bounded attempts and drops its update instead of claiming a duplicate slot.
	for (int attempt = 0; attempt < UpdateAttempts; ++attempt)
	{
		const int existing = find(track, channel, key);
		if (existing < 0)
		{
			publish(claim(), track, channel, key, seconds);
			return;
		}
		const LiveVoice live = takeLive(existing, track, channel, key);
		if (live.slot >= 0)
		{
			if (const FindHitHook hook = s_heldHook.load(std::memory_order_acquire)) { hook(); }
			restartLive(live, seconds);
			return;
		}
	}
	// Bounded out: the voice kept changing under rivals that each completed a transition. Dropping
	// this restart update leaves exactly the voice those rivals settled - no duplicate, no write.
}

auto ModulationVoices::matches(const Slot& slot, int track, int channel, int key) noexcept -> bool
{
	return slot.track.load(std::memory_order_relaxed) == track
		&& slot.channel.load(std::memory_order_relaxed) == channel
		&& slot.key.load(std::memory_order_relaxed) == key;
}

auto ModulationVoices::takeLive(int slotindex, int track, int channel, int key) noexcept -> LiveVoice
{
	if (!validIndex(slotindex)) { return {}; }
	Slot& slot = m_slots[static_cast<std::size_t>(slotindex)];
	std::uint32_t state = slot.state.load(std::memory_order_acquire);
	while (kindOf(state) == Live && generationOf(state) == currentGeneration())
	{
		const std::uint32_t generation = generationOf(state);
		// The exchange compares the whole word, so a slot that changed since it was observed is
		// re-decided, never taken blind. Winning it marks the slot Held: claim() never takes a
		// Held slot and no other worker can take it Held either, so its fields cannot change
		// under us - the only transitions left are the holder's settle and a note-off recording
		// its end in the word (requestHeldEnd), both CASes on this same word.
		if (!slot.state.compare_exchange_weak(state, heldWord(generation, false),
			std::memory_order_acq_rel, std::memory_order_acquire))
		{
			continue;
		}
		// The word alone cannot tell this voice from a reuse of the slot in the same pool
		// generation (free, claim and publish restore Live(generation) exactly): the fields,
		// stable now that the slot is Held, decide whose voice this is.
		if (matches(slot, track, channel, key)) { return {slotindex, generation}; }
		settleHeld({slotindex, generation}, Live);
		return {};
	}
	return {};
}

bool ModulationVoices::settleHeld(const LiveVoice& live, State desired) noexcept
{
	if (!validIndex(live.slot)) { return false; }
	Slot& slot = m_slots[static_cast<std::size_t>(live.slot)];
	for (int attempt = 0; attempt < UpdateAttempts; ++attempt)
	{
		const std::uint32_t state = slot.state.load(std::memory_order_acquire);
		if (kindOf(state) == desired && generationOf(state) == live.generation) { return true; }
		if (kindOf(state) != Held || generationOf(state) != live.generation) { return false; }
		// A note-off that recorded its end against this hold wins over a Live restore: the end
		// bit is read from the very word exchanged here, so it cannot slip between check and
		// restore. The generation is the take's own, not the current one (a clear() that ran
		// while held retires the voice here, as in publish()).
		const State target = settleTarget(desired, state);
		std::uint32_t expected = state;
		if (slot.state.compare_exchange_weak(expected, stateWord(live.generation, target),
			std::memory_order_acq_rel, std::memory_order_acquire))
		{
			return true;
		}
	}
	return false;
}

bool ModulationVoices::requestHeldEnd(int slotindex, int track, int channel, int key) noexcept
{
	if (!validIndex(slotindex)) { return false; }
	Slot& slot = m_slots[static_cast<std::size_t>(slotindex)];
	std::uint32_t state = slot.state.load(std::memory_order_acquire);
	const std::uint32_t generation = generationOf(state);
	if (kindOf(state) != Held || generation != currentGeneration()) { return false; }
	if (!matches(slot, track, channel, key)) { return false; }
	if (endRequested(state)) { return true; }
	// CAS the exact held word the fields were just checked against: the end is recorded in the
	// word the holder's settle exchanges, so the holder frees instead of restoring Live.
	if (slot.state.compare_exchange_strong(state, heldWord(generation, true),
		std::memory_order_acq_rel, std::memory_order_acquire))
	{
		return true;
	}
	return kindOf(state) == Held && endRequested(state);
}

void ModulationVoices::restoreLive(const LiveVoice& live) noexcept
{
	settleHeld(live, Live);
}

void ModulationVoices::restartLive(const LiveVoice& live, double seconds) noexcept
{
	if (!validIndex(live.slot)) { return; }
	// Safe only under the Held ownership takeLive() won: no other worker can reuse the slot
	// between the validation there and this store. If a note-off recorded its end meanwhile,
	// settleHeld frees the slot instead of restoring it.
	m_slots[static_cast<std::size_t>(live.slot)].startedAt.store(seconds, std::memory_order_relaxed);
	settleHeld(live, Live);
}

auto ModulationVoices::claimable(std::uint32_t state, std::uint32_t generation) noexcept -> bool
{
	// Only a slot nobody owns is claimable: a free one, or a voice of a pool that has since been cleared
	// (its generation is strictly behind the one the claim is judged against). A slot another worker is
	// filling belongs to that worker, and a voice of the pool the claim is made in - or of a newer pool,
	// which a caller whose generation snapshot is stale can observe - belongs to the note that published it.
	// Taking either would overwrite that note's fields and publish it as retired.
	const State kind = kindOf(state);
	if (kind == Free) { return true; }
	return kind == Live && generationOf(state) < generation;
}

auto ModulationVoices::claim() noexcept -> Claim
{
	for (int i = 0; i < VoiceCount; ++i)
	{
		Slot& slot = m_slots[static_cast<std::size_t>(i)];
		std::uint32_t state = slot.state.load(std::memory_order_acquire);
		for (;;)
		{
			// The generation is read AFTER the slot, and re-read after every failed exchange: a clear that
			// lands in between is seen, so a voice published in the new generation is never judged against
			// the generation this attempt began in. The exchange compares the whole word (generation
			// included), so a slot that changed since it was observed is re-decided, never taken blind.
			const std::uint32_t generation = currentGeneration();
			if (!claimable(state, generation)) { break; }
			if (slot.state.compare_exchange_weak(state, stateWord(generation, Writing),
				std::memory_order_acq_rel, std::memory_order_acquire))
			{
				// A new note is about to overwrite the fields: a reader that copies any of them sees this
				// bump in endRead() (the fence orders it before the field stores in publish()).
				slot.claims.fetch_add(1, std::memory_order_release);
				std::atomic_thread_fence(std::memory_order_release);
				return Claim{i, generation};
			}
		}
	}
	return Claim{};
}

void ModulationVoices::publish(const Claim& claim, int track, int channel, int key, double seconds) noexcept
{
	if (claim.slot < 0)
	{
		m_dropped.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	Slot& slot = m_slots[static_cast<std::size_t>(claim.slot)];
	slot.track.store(track, std::memory_order_relaxed);
	slot.channel.store(channel, std::memory_order_relaxed);
	slot.key.store(key, std::memory_order_relaxed);
	slot.startedAt.store(seconds, std::memory_order_relaxed);
	// The claim's own generation, not the current one: a clear() that ran while this slot was being filled
	// retires the voice here rather than being waited for.
	slot.state.store(stateWord(claim.generation, Live), std::memory_order_release);
}

void ModulationVoices::noteOff(int track, int channel, int key) noexcept
{
	// Frees only the voice that was found, validated under Held ownership as in noteOn(): a slot
	// freed and re-claimed by another note in between publishes the same Live word again, so
	// freeing by slot index (or by that word alone) could free the other note instead. A voice
	// another worker currently holds cannot be taken, so its end is recorded against the hold
	// (requestHeldEnd) for the holder's settle to honor - never discarded. Bounded attempts:
	// every retry follows a rival's completed transition.
	for (int attempt = 0; attempt < UpdateAttempts; ++attempt)
	{
		const int slot = find(track, channel, key);
		if (slot < 0) { return; }
		const LiveVoice live = takeLive(slot, track, channel, key);
		if (live.slot >= 0)
		{
			settleHeld(live, Free);
			return;
		}
		if (requestHeldEnd(slot, track, channel, key)) { return; }
	}
}

void ModulationVoices::clear() noexcept
{
	// The slots are not written: a note-on that is filling one keeps it (so no second worker can claim a
	// slot being filled), and the voice it publishes carries the generation this bump retires. One
	// writer (the control thread's edit), so a plain bump is enough.
	m_generation.fetch_add(1, std::memory_order_acq_rel);
}

auto ModulationVoices::voice(int slot, ModulationVoice* out) const noexcept -> bool
{
	if (slot < 0 || slot >= VoiceCount || out == nullptr) { return false; }
	const Slot& from = m_slots[static_cast<std::size_t>(slot)];
	ReadMark mark;
	if (!beginRead(from, &mark)) { return false; }
	out->track = from.track.load(std::memory_order_relaxed);
	out->channel = from.channel.load(std::memory_order_relaxed);
	out->key = from.key.load(std::memory_order_relaxed);
	out->startedAt = from.startedAt.load(std::memory_order_relaxed);
	// Freed (and possibly re-claimed) while it was read: report it next block instead.
	return endRead(from, mark);
}

auto ModulationVoices::beginRead(const Slot& from, ReadMark* mark) const noexcept -> bool
{
	// The claim count first: a count that already includes a newer claim makes that claim's Writing word
	// (or anything after it) the state read below, never the earlier voice's.
	const std::uint32_t claims = from.claims.load(std::memory_order_acquire);
	const std::uint32_t state = from.state.load(std::memory_order_acquire);
	if (kindOf(state) != Live || generationOf(state) != currentGeneration()) { return false; }
	mark->state = state;
	mark->claims = claims;
	return true;
}

auto ModulationVoices::endRead(const Slot& from, const ReadMark& mark) noexcept -> bool
{
	// A field copied from a later claim makes its claim-count bump visible here (seqlock fence pairing). The
	// state word alone is not enough: free, re-claim and publish in one pool generation restore it exactly.
	std::atomic_thread_fence(std::memory_order_acquire);
	return from.claims.load(std::memory_order_relaxed) == mark.claims
		&& from.state.load(std::memory_order_relaxed) == mark.state;
}

auto ModulationVoices::activeCount() const noexcept -> int
{
	const std::uint32_t generation = currentGeneration();
	int count = 0;
	for (const Slot& slot : m_slots)
	{
		const std::uint32_t state = slot.state.load(std::memory_order_relaxed);
		count += kindOf(state) == Live && generationOf(state) == generation ? 1 : 0;
	}
	return count;
}

} // namespace lmms
