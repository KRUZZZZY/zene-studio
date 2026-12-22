/*
 * ModulationVoices.h - 0.5.0 MX-120: the sounding notes a per-voice modulator
 *                      runs one cycle for.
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

#ifndef LMMS_MODULATION_VOICES_H
#define LMMS_MODULATION_VOICES_H

#include <array>
#include <atomic>
#include <cstdint>

#include "lmms_export.h"

class InstrumentRoutingTest;

namespace lmms
{

//! One sounding note, as a per-voice modulator sees it.
struct ModulationVoice
{
	int track = -1;          //!< the instrument track's persistent id
	int channel = 0;         //!< the MIDI channel the note-on went to the instrument on
	int key = 0;             //!< the key the instrument received
	double startedAt = 0.0;  //!< song seconds of the note-on: the voice's cycle runs from here
};

/**
 * @brief A FIXED pool of voices: one slot per note that a per-voice modulator follows.
 *
 * A per-voice modulator (ModulatorSource::perVoice) restarts its LFO or envelope for EVERY note of the
 * track it follows and runs one cycle per note at the same time; the note's own value goes to the
 * instrument as a per-note modulation (Instrument::modulateNote). This pool is what it counts the notes
 * with. Written by InstrumentTrack::processOutEvent on the audio workers (note-on, note-off), read by the
 * block that applies the modulation layer; every field is an atomic and a slot is claimed by a
 * compare-exchange on its state, so several workers may start notes at once. Nothing allocates and
 * nothing grows: a note that finds no free slot is not voiced (counted in dropped()), the rule
 * RackZoneInputs' voice pool follows.
 *
 * Every claim of a slot bumps a 32-bit sequence in the slot's 64-bit state word, so a word seen by
 * find() is unique to one claim's voice: a compare-exchange against it succeeds only on that very
 * voice, never on a slot freed and re-claimed for another note. A retrigger takes its voice Held by
 * that exchange (the voice stays visible), restarts it and settles it; a note-off ends a Live voice by
 * the same kind of exchange, or records its end in the word of a Held one for the holder to honor. A
 * note-on that finds its note Held leaves the update to the holder rather than claim a second slot.
 *
 * clear() runs on the control thread, where an edit that disables per-voice modulation lands, and the
 * audio workers are in noteOn() (and noteOff()) at the same time. It therefore retires the pool by
 * generation instead of writing the slots: a claim is stamped with the generation it was made in, it
 * keeps its slot for as long as it is Writing (no second worker can claim a slot being filled, so two
 * notes never mix their fields), and a claim that finishes after the generation moved on publishes a
 * voice of the retired pool, which no reader sees and any later claim may take. Neither side waits.
 * The generation is 29 bits; a claim would have to span 2^29 clears to be mistaken for a live voice.
 */
class LMMS_EXPORT ModulationVoices
{
public:
	static constexpr int VoiceCount = 64;

	//! A note started (or restarted on the same channel and key) on track @a track at song time @a seconds.
	void noteOn(int track, int channel, int key, double seconds) noexcept;
	//! The note on (@a channel, @a key) of track @a track ended: its slot is free again.
	void noteOff(int track, int channel, int key) noexcept;
	//! Every voice of the pool is retired (the transport stopped, a project closed, a layer edit disabled
	//! per-voice modulation). A note-on that is filling a slot right now keeps writing it: its voice
	//! belongs to the pool this call retired, so it is not visible and its slot is claimable again.
	void clear() noexcept;

	//! Slot @a slot's voice; false when the slot is free (or being written).
	auto voice(int slot, ModulationVoice* out) const noexcept -> bool;
	auto activeCount() const noexcept -> int;
	auto dropped() const noexcept -> unsigned { return m_dropped.load(std::memory_order_relaxed); }

	//! Test seams, null in production (one atomic load each): the find-hit hook runs in find() just
	//! before it returns a hit, and the held hook runs in noteOn() right after a retrigger took its
	//! voice Held. A test drives every interleaving through the public noteOn/noteOff paths with them.
	using TestHook = void (*)() noexcept;
	static void setFindHitHookForTesting(TestHook hook) noexcept
	{
		s_findHitHook.store(hook, std::memory_order_release);
	}
	static void setHeldHookForTesting(TestHook hook) noexcept
	{
		s_heldHook.store(hook, std::memory_order_release);
	}

private:
	friend class ::InstrumentRoutingTest;
	//! Bounded re-finds per noteOn/noteOff call: a failed exchange means another worker completed a
	//! transition of that voice, and exhausting the bound drops the update (never a duplicate claim,
	//! never a blind write) instead of rescanning without limit on an audio worker.
	static constexpr int UpdateAttempts = 4;

	enum State : std::uint32_t
	{
		Free = 0,
		Writing = 1,  //!< a claim being filled by its owner (publish())
		Live = 2,
		/*! A live voice a retrigger took to restart it. Its fields are stable (claim() never takes it,
		 *  and only the holder, or a note-off recording its end, changes the word), and it stays visible
		 *  to find(), the readers and activeCount(): a concurrent same-note note-on sees the one voice,
		 *  and a concurrent note-off records its end in the end bit instead of being lost. */
		Held = 3,
	};

	/*! A slot a note-on has claimed and is still filling: what noteOn() passes from claim() to publish().
	 *  The generation is the pool it was claimed in - a claim whose pool has since been cleared publishes
	 *  a voice nobody can see, so the clearing side never has to wait for it. */
	struct Claim
	{
		int slot = -1;                    //!< -1: the pool was full, so the note was not voiced
		std::uint32_t generation = 0;     //!< the pool generation the slot was claimed in
		std::uint32_t sequence = 0;       //!< the slot's claim sequence this claim bumped it to
	};

	/*! One voice find() matched: the slot and the exact word it observed there. A compare-exchange
	 *  against this word succeeds only on the very voice that was matched. */
	struct Found
	{
		int slot = -1;                    //!< -1: no voice of that note
		std::uint64_t word = 0;
	};

	struct Slot
	{
		/*! (claim sequence << 32) | (generation << 3) | (end << 2) | State. The sequence is bumped by
		 *  claim() only, so a Live word is unique per claim. The end bit is set only on a Held word,
		 *  by a note-off that found the voice held; the holder's settle exchange reads it in the same
		 *  word it CASes, so the end is never lost between the holder's check and its restore. */
		std::atomic<std::uint64_t> state{Free};
		std::atomic<int> track{-1};
		std::atomic<int> channel{0};
		std::atomic<int> key{0};
		std::atomic<double> startedAt{0.0};
	};

	static constexpr std::uint64_t stateMask = 0x3;
	static constexpr std::uint64_t endBit = 0x4;
	static constexpr std::uint32_t generationMask = 0x1FFFFFFFu;  // 29 bits
	static constexpr auto kindOf(std::uint64_t word) noexcept -> State
	{
		return static_cast<State>(word & stateMask);
	}
	static constexpr auto generationOf(std::uint64_t word) noexcept -> std::uint32_t
	{
		return static_cast<std::uint32_t>(word >> 3) & generationMask;
	}
	static constexpr auto sequenceOf(std::uint64_t word) noexcept -> std::uint32_t
	{
		return static_cast<std::uint32_t>(word >> 32);
	}
	static constexpr auto endRequested(std::uint64_t word) noexcept -> bool { return (word & endBit) != 0; }
	static constexpr auto makeWord(std::uint32_t sequence, std::uint32_t generation, State kind) noexcept
		-> std::uint64_t
	{
		return (static_cast<std::uint64_t>(sequence) << 32)
			| (static_cast<std::uint64_t>(generation & generationMask) << 3)
			| static_cast<std::uint64_t>(kind);
	}
	//! The word of a voice of pool @a generation in state @a kind, before any claim of the slot (sequence 0).
	static constexpr auto stateWord(std::uint32_t generation, State kind) noexcept -> std::uint64_t
	{
		return makeWord(0, generation, kind);
	}
	//! @a word with its kind replaced and the end bit cleared: the same claim in another state.
	static constexpr auto withKind(std::uint64_t word, State kind) noexcept -> std::uint64_t
	{
		return (word & ~(stateMask | endBit)) | static_cast<std::uint64_t>(kind);
	}
	//! The sequence and generation alone: equal for every state one claim's voice passes through.
	static constexpr auto identityOf(std::uint64_t word) noexcept -> std::uint64_t
	{
		return word & ~(stateMask | endBit);
	}
	//! Whether a slot word is a voice of pool @a generation that has not ended: Live, or Held with no
	//! end recorded. Everything else (free, being written, ended while held, retired) is not a voice.
	static constexpr auto isVoice(std::uint64_t word, std::uint32_t generation) noexcept -> bool
	{
		const State kind = kindOf(word);
		return (kind == Live || (kind == Held && !endRequested(word))) && generationOf(word) == generation;
	}

	//! The pool generation a slot must be Live in to be visible: clear() bumps it.
	auto currentGeneration() const noexcept -> std::uint32_t
	{
		return m_generation.load(std::memory_order_acquire) & generationMask;
	}

	//! The slot of the current generation holding (track, channel, key) as a Live or Held voice, with
	//! the word seen there; slot -1 when none. A Writing slot is never matched: its fields are not yet
	//! stable.
	auto find(int track, int channel, int key) const noexcept -> Found;
	static auto matches(const Slot& slot, int track, int channel, int key) noexcept -> bool;
	//! Restarts the Live voice @a hit at @a seconds: false when the slot's word is no longer exactly
	//! the one find() saw (the caller re-finds); true once the voice was restarted and settled.
	bool restart(const Found& hit, double seconds) noexcept;
	//! Settles a held restart of the claim whose Live word is @a live: back to Live, or to Free when a
	//! note-off recorded its end meanwhile.
	static void settleRestart(Slot& slot, std::uint64_t live) noexcept;
	//! Ends the voice @a hit: a Live voice is freed, a Held one gets its end recorded in the word.
	//! False when the word changed since find() saw it.
	bool end(const Found& hit) noexcept;
	//! Whether the slot word @a state - as a claimer observed it - may be taken by a claim that has read
	//! pool @a generation. The single decision claim() makes per attempt.
	static auto claimable(std::uint64_t state, std::uint32_t generation) noexcept -> bool;
	//! A claimable slot marked Writing, or {-1} when every slot is taken: the half of a note-on that runs
	//! before its fields are written. A slot another worker is writing is never claimable.
	auto claim() noexcept -> Claim;
	//! Fills a claimed slot and publishes it as a live voice; a {-1} claim counts a dropped note.
	void publish(const Claim& claim, int track, int channel, int key, double seconds) noexcept;

	//! What a reader saw of a slot when it began copying its voice: the copy is reported only if the slot
	//! still holds the same claim's voice after it.
	struct ReadMark
	{
		std::uint64_t identity = 0;   //!< the sequence and generation of the voice the read began at
	};
	//! The half of voice() that runs before the fields are copied: false when slot @a from holds no voice of
	//! the current pool.
	auto beginRead(const Slot& from, ReadMark* mark) const noexcept -> bool;
	//! The half of voice() that runs after the fields are copied: whether they all belong to the voice
	//! beginRead() saw in @a mark.
	static auto endRead(const Slot& from, const ReadMark& mark) noexcept -> bool;

	static void announce(const std::atomic<TestHook>& hook) noexcept;
	static std::atomic<TestHook> s_findHitHook;
	static std::atomic<TestHook> s_heldHook;

	std::array<Slot, VoiceCount> m_slots{};
	std::atomic<unsigned> m_dropped{0};
	//! The pool's generation: clear() bumps it, and every slot carries the generation it was claimed in.
	std::atomic<std::uint32_t> m_generation{0};
};

} // namespace lmms

#endif // LMMS_MODULATION_VOICES_H
