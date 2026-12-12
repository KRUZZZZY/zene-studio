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
 * clear() runs on the control thread, where an edit that disables per-voice modulation lands, and the
 * audio workers are in noteOn() (and noteOff()) at the same time. It therefore retires the pool by
 * generation instead of writing the slots: a claim is stamped with the generation it was made in, it
 * keeps its slot for as long as it is Writing (no second worker can claim a slot being filled, so two
 * notes never mix their fields), and a claim that finishes after the generation moved on publishes a
 * voice of the retired pool, which no reader sees and any later claim may take. Neither side waits.
 * The generation is 29 bits (the bit below it flags a note-off recorded against a held voice, see
 * Held); a claim would have to span 2^29 clears to be mistaken for a live voice.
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

	//! Test seam: called from find() just before it returns a hit, so a test can drive the exact
	//! interleaving between find() and the caller's next action through the public noteOn/noteOff
	//! paths. Null in production (one atomic load per find hit).
	using FindHitHook = void (*)() noexcept;
	static void setFindHitHookForTesting(FindHitHook hook) noexcept
	{
		s_findHitHook.store(hook, std::memory_order_release);
	}
	//! Test seam: called from noteOn() right after a retrigger took its voice Held, so a test can
	//! drive a note-off or a same-note note-on into that window through the public paths.
	static void setHeldHookForTesting(FindHitHook hook) noexcept
	{
		s_heldHook.store(hook, std::memory_order_release);
	}

private:
	friend class ::InstrumentRoutingTest;
	//! Bounded re-decisions per noteOn/noteOff call: every failed attempt follows a state change
	//! another worker completed, and exhausting the bound drops the update (never a duplicate
	//! claim, never a blind write) instead of rescanning without limit on an audio worker.
	static constexpr int UpdateAttempts = 4;

	enum State : std::uint32_t
	{
		Free = 0,
		Writing = 1,  //!< a claim being filled by its owner (publish())
		Live = 2,
		/*! A live voice taken by takeLive() while it is revalidated, restarted or ended. Its fields
		 *  are stable (claim() never takes it, and only the holder or a recorded end settles it),
		 *  and find() still matches it, so a concurrent same-note note-on sees the one voice and a
		 *  concurrent note-off can record its end in the word's end bit instead of being lost. */
		Held = 3,
	};

	/*! A slot a note-on has claimed and is still filling: what noteOn() passes from claim() to publish().
	 *  The generation is the pool it was claimed in - a claim whose pool has since been cleared publishes
	 *  a voice nobody can see, so the clearing side never has to wait for it. */
	struct Claim
	{
		int slot = -1;                    //!< -1: the pool was full, so the note was not voiced
		std::uint32_t generation = 0;     //!< the pool generation the slot was claimed in
	};

	struct Slot
	{
		//! Pool generation, an end-request flag and the State: (generation << 3) | (end << 2) | State.
		//! The end bit is set only on a Held word, by a noteOff that found the voice held; the
		//! holder's settle exchange reads it in the same word it CASes, so the end is never lost
		//! between the holder's check and its restore.
		std::atomic<std::uint32_t> state{Free};
		/*! Bumped by every claim of the slot, before its fields are written. The state word alone repeats
		 *  when a voice is freed and the slot re-claimed and published in the same pool generation, so a
		 *  reader compares this too: a copy that spans a re-claim is refused, never mixed. */
		std::atomic<std::uint32_t> claims{0};
		std::atomic<int> track{-1};
		std::atomic<int> channel{0};
		std::atomic<int> key{0};
		std::atomic<double> startedAt{0.0};
	};

	static constexpr std::uint32_t stateMask = 0x3;
	static constexpr std::uint32_t endBit = 0x4;
	static constexpr auto kindOf(std::uint32_t state) noexcept -> State
	{
		return static_cast<State>(state & stateMask);
	}
	static constexpr auto generationOf(std::uint32_t state) noexcept -> std::uint32_t { return state >> 3; }
	static constexpr auto endRequested(std::uint32_t state) noexcept -> bool { return (state & endBit) != 0; }
	static constexpr auto stateWord(std::uint32_t generation, State kind) noexcept -> std::uint32_t
	{
		return (generation << 3) | static_cast<std::uint32_t>(kind);
	}
	//! The Held word of pool @a generation, with its end flag as given. The one word a holder and
	//! a recording note-off CAS against each other, so their race has exactly one winner.
	static constexpr auto heldWord(std::uint32_t generation, bool ended) noexcept -> std::uint32_t
	{
		return stateWord(generation, Held) | (ended ? endBit : 0);
	}
	static constexpr auto validIndex(int slotindex) noexcept -> bool
	{
		return slotindex >= 0 && slotindex < VoiceCount;
	}
	//! What a held slot settles to: Free when its end was recorded, else the desired state.
	static constexpr auto settleTarget(State desired, std::uint32_t state) noexcept -> State
	{
		return desired == Live && endRequested(state) ? Free : desired;
	}

	//! The pool generation a slot must be Live in to be visible: clear() bumps it.
	auto currentGeneration() const noexcept -> std::uint32_t
	{
		return m_generation.load(std::memory_order_acquire);
	}

	/*! A live slot taken Held for validation: the halves below let a caller (and a test driving the
	 *  interleaving) act on the voice find() returned only while it still holds that note. */
	struct LiveVoice
	{
		int slot = -1;                    //!< -1: the slot no longer holds the note that was found
		std::uint32_t generation = 0;     //!< the pool generation the slot was taken in
	};

	//! The slot of the current generation holding (track, channel, key) as a Live or Held voice, or
	//! -1. A Writing (being-filled) slot is never matched: its fields are not yet stable.
	auto find(int track, int channel, int key) const noexcept -> int;
	static auto matches(const Slot& slot, int track, int channel, int key) noexcept -> bool;
	//! Slot @a slotindex marked Held if it still holds (track, channel, key) in the current pool.
	auto takeLive(int slotindex, int track, int channel, int key) noexcept -> LiveVoice;
	//! Settles a held slot to @a desired, or to Free instead when a note-off recorded its end
	//! against the hold (unless @a desired is Free already). Bounded CAS attempts on the word.
	bool settleHeld(const LiveVoice& live, State desired) noexcept;
	//! Records the end of the Held voice in @a slotindex: true when recorded (or already), false
	//! when the slot is not a held voice of this note and the caller must re-decide.
	bool requestHeldEnd(int slotindex, int track, int channel, int key) noexcept;
	//! Puts a taken slot back as the live voice it was, in its own generation (Free if it ended).
	void restoreLive(const LiveVoice& live) noexcept;
	//! Restarts a taken voice at @a seconds and settles it (Free if it ended while held).
	void restartLive(const LiveVoice& live, double seconds) noexcept;
	//! Whether the slot word @a state - as a claimer observed it - may be taken by a claim that has read
	//! pool @a generation. The single decision claim() makes per attempt.
	static auto claimable(std::uint32_t state, std::uint32_t generation) noexcept -> bool;
	//! A claimable slot marked Writing, or {-1} when every slot is taken: the half of a note-on that runs
	//! before its fields are written. A slot another worker is writing is never claimable.
	auto claim() noexcept -> Claim;
	//! Fills a claimed slot and publishes it as a live voice; a {-1} claim counts a dropped note.
	void publish(const Claim& claim, int track, int channel, int key, double seconds) noexcept;

	//! What a reader saw of a slot when it began copying its voice: the copy is reported only if the slot
	//! still holds the same voice after it.
	struct ReadMark
	{
		std::uint32_t state = Free;   //!< the slot word the read began at
		std::uint32_t claims = 0;     //!< how many times the slot had been claimed when the read began
	};
	//! The half of voice() that runs before the fields are copied: false when slot @a from holds no voice of
	//! the current pool.
	auto beginRead(const Slot& from, ReadMark* mark) const noexcept -> bool;
	//! The half of voice() that runs after the fields are copied: whether they all belong to the voice
	//! beginRead() saw in @a mark.
	static auto endRead(const Slot& from, const ReadMark& mark) noexcept -> bool;

	static void announceFindHit() noexcept;
	static std::atomic<FindHitHook> s_findHitHook;
	static std::atomic<FindHitHook> s_heldHook;

	std::array<Slot, VoiceCount> m_slots{};
	std::atomic<unsigned> m_dropped{0};
	//! The pool's generation: clear() bumps it, and every slot carries the generation it was claimed in.
	std::atomic<std::uint32_t> m_generation{0};
};

} // namespace lmms

#endif // LMMS_MODULATION_VOICES_H
