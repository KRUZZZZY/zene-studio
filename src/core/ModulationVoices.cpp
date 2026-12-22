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

std::atomic<ModulationVoices::TestHook> ModulationVoices::s_findHitHook{nullptr};
std::atomic<ModulationVoices::TestHook> ModulationVoices::s_heldHook{nullptr};

void ModulationVoices::announce(const std::atomic<TestHook>& hook) noexcept
{
	if (const TestHook fn = hook.load(std::memory_order_acquire)) { fn(); }
}

auto ModulationVoices::find(int track, int channel, int key) const noexcept -> Found
{
	const std::uint32_t generation = currentGeneration();
	for (int i = 0; i < VoiceCount; ++i)
	{
		const Slot& slot = m_slots[static_cast<std::size_t>(i)];
		const std::uint64_t word = slot.state.load(std::memory_order_acquire);
		if (!isVoice(word, generation) || !matches(slot, track, channel, key)) { continue; }
		announce(s_findHitHook);
		return {i, word};
	}
	return {};
}

void ModulationVoices::noteOn(int track, int channel, int key, double seconds) noexcept
{
	// A retriggered note restarts its own voice rather than taking a second one. find() returns the
	// exact slot word it saw, and every claim bumps that word's sequence, so the exchange in
	// restart() succeeds only on the very voice that matched - a slot freed and re-claimed by another
	// note in between fails it and is decided again from scratch, never written blind. A voice found
	// Held is this same note's (the fields of a Held slot are stable) and its holder is restarting
	// it right now: this update is left to the holder instead of claiming a duplicate slot.
	for (int attempt = 0; attempt < UpdateAttempts; ++attempt)
	{
		const Found hit = find(track, channel, key);
		if (hit.slot < 0)
		{
			publish(claim(), track, channel, key, seconds);
			return;
		}
		if (kindOf(hit.word) == Held || restart(hit, seconds)) { return; }
	}
	// Bounded out: the voice kept changing under rivals that each completed a transition. Dropping
	// this restart leaves exactly the voice those rivals settled - no duplicate, no write.
}

auto ModulationVoices::matches(const Slot& slot, int track, int channel, int key) noexcept -> bool
{
	return slot.track.load(std::memory_order_relaxed) == track
		&& slot.channel.load(std::memory_order_relaxed) == channel
		&& slot.key.load(std::memory_order_relaxed) == key;
}

bool ModulationVoices::restart(const Found& hit, double seconds) noexcept
{
	Slot& slot = m_slots[static_cast<std::size_t>(hit.slot)];
	// The exchange compares the whole word, sequence included: it wins only on the claim find()
	// matched. Held, the slot is not claimable and no other retrigger can take it, so the store below
	// cannot land on another note; the only change left is a note-off recording its end.
	std::uint64_t expected = hit.word;
	if (!slot.state.compare_exchange_strong(expected, withKind(hit.word, Held),
		std::memory_order_acq_rel, std::memory_order_acquire))
	{
		return false;
	}
	announce(s_heldHook);
	slot.startedAt.store(seconds, std::memory_order_relaxed);
	settleRestart(slot, hit.word);
	return true;
}

void ModulationVoices::settleRestart(Slot& slot, std::uint64_t live) noexcept
{
	// Only the holder leaves Held, and a recorded end is the one other change to the word: when the
	// exchange loses to it, the slot frees instead of being restored (the end is read from the very
	// word exchanged, so it cannot slip in between a check and the restore). The sequence stays, so
	// the next claim of the slot is told apart from this voice.
	std::uint64_t held = withKind(live, Held);
	if (!slot.state.compare_exchange_strong(held, live, std::memory_order_acq_rel, std::memory_order_acquire))
	{
		slot.state.store(withKind(live, Free), std::memory_order_release);
	}
}

bool ModulationVoices::end(const Found& hit) noexcept
{
	Slot& slot = m_slots[static_cast<std::size_t>(hit.slot)];
	// Live: free it. Held: record the end against that very word for the holder's settle to honor.
	const std::uint64_t ended = kindOf(hit.word) == Held ? (hit.word | endBit) : withKind(hit.word, Free);
	std::uint64_t expected = hit.word;
	return slot.state.compare_exchange_strong(expected, ended, std::memory_order_acq_rel, std::memory_order_acquire);
}

auto ModulationVoices::claimable(std::uint64_t state, std::uint32_t generation) noexcept -> bool
{
	// Only a slot nobody owns is claimable: a free one, or a voice of a pool that has since been cleared
	// (its generation is strictly behind the one the claim is judged against). A slot another worker is
	// filling or holding belongs to that worker, and a voice of the pool the claim is made in - or of a
	// newer pool, which a caller whose generation snapshot is stale can observe - belongs to the note that
	// published it. Taking either would overwrite that note's fields and publish it as retired.
	const State kind = kindOf(state);
	if (kind == Free) { return true; }
	return kind == Live && generationOf(state) < generation;
}

auto ModulationVoices::claim() noexcept -> Claim
{
	for (int i = 0; i < VoiceCount; ++i)
	{
		Slot& slot = m_slots[static_cast<std::size_t>(i)];
		std::uint64_t state = slot.state.load(std::memory_order_acquire);
		for (;;)
		{
			// The generation is read AFTER the slot, and re-read after every failed exchange: a clear that
			// lands in between is seen, so a voice published in the new generation is never judged against
			// the generation this attempt began in. The exchange compares the whole word (generation
			// included), so a slot that changed since it was observed is re-decided, never taken blind.
			const std::uint32_t generation = currentGeneration();
			if (!claimable(state, generation)) { break; }
			const std::uint32_t sequence = sequenceOf(state) + 1;
			if (slot.state.compare_exchange_weak(state, makeWord(sequence, generation, Writing),
				std::memory_order_acq_rel, std::memory_order_acquire))
			{
				// The new sequence is in the word before any field of the new note is written: a reader that
				// copies one of them sees it in endRead() (the fence pairs with the reader's acquire fence).
				std::atomic_thread_fence(std::memory_order_release);
				return Claim{i, generation, sequence};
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
	slot.state.store(makeWord(claim.sequence, claim.generation, Live), std::memory_order_release);
}

void ModulationVoices::noteOff(int track, int channel, int key) noexcept
{
	// Ends only the voice that was found: the exchange in end() is against the word find() saw, so a
	// slot freed and re-claimed by another note in between (a new sequence) is never ended by index.
	// A voice a retrigger holds has its end recorded in the word for the holder to honor, never
	// discarded. Bounded attempts: every retry follows a rival's completed transition.
	for (int attempt = 0; attempt < UpdateAttempts; ++attempt)
	{
		const Found hit = find(track, channel, key);
		if (hit.slot < 0 || end(hit)) { return; }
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
	// A Held voice (a retrigger restarting it) is still a voice; only its start time may change under the read.
	const std::uint64_t state = from.state.load(std::memory_order_acquire);
	if (!isVoice(state, currentGeneration())) { return false; }
	mark->identity = identityOf(state);
	return true;
}

auto ModulationVoices::endRead(const Slot& from, const ReadMark& mark) noexcept -> bool
{
	// A field copied from a later claim makes that claim's new sequence visible here (seqlock fence
	// pairing), so the copy is refused; the generation is the pool the voice was read in. The voice
	// must also still be one: freed, or ended while held, it is not reported.
	std::atomic_thread_fence(std::memory_order_acquire);
	const std::uint64_t state = from.state.load(std::memory_order_relaxed);
	return identityOf(state) == mark.identity && isVoice(state, generationOf(mark.identity));
}

auto ModulationVoices::activeCount() const noexcept -> int
{
	const std::uint32_t generation = currentGeneration();
	int count = 0;
	for (const Slot& slot : m_slots)
	{
		count += isVoice(slot.state.load(std::memory_order_relaxed), generation) ? 1 : 0;
	}
	return count;
}

} // namespace lmms
