/*
 * RackZoneInputs.cpp - the notes a rack's key/velocity zones route: one input block per chain, and the voices
 *                      a zone's sample plays through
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

#include "RackZoneInputs.h"

#include <algorithm>
#include <cmath>

#include "RackZones.h"
#include "SampleBuffer.h"

namespace lmms
{

namespace
{

//! Whether some zone of @a zones still holds @a sample: the zone list may have dropped the sample a tail plays.
bool zonesHold(const RackZones& zones, const SampleBuffer* sample)
{
	if (sample == nullptr) { return false; }
	for (int i = 0; i < zones.zoneCount(); ++i)
	{
		const RackZone* zone = zones.zone(i);
		if (zone != nullptr && zone->loaded.get() == sample) { return true; }
	}
	return false;
}

//! The bit of @a chain in a chain set, 0 for a chain a set cannot hold.
std::uint64_t chainBit(int chain)
{
	return chain >= 0 && chain < 64 ? std::uint64_t{1} << chain : 0;
}

} // namespace

void RackZoneVoice::restart()
{
	position = 0.0;
	lastFramesPlayed = 0;
	fade = 1.0f;
	ended = false;
	sample = nullptr;
	step = 0.0;
	gain = 1.0f;
	chain = -1;
	source = nullptr;
}

auto RackZoneVoice::isTailOf(const void* feedSource, unsigned period) const -> bool
{
	return isTail() && source == feedSource && touched.load(std::memory_order_relaxed) != period;
}

bool RackZoneVoice::render(const SampleBuffer& sample, SampleFrame* dst, f_cnt_t frames, double step, float gain,
	bool released, f_cnt_t releaseFrom)
{
	const SampleFrame* data = sample.data();
	const std::size_t size = sample.size();
	for (f_cnt_t f = 0; f < frames && !ended; ++f)
	{
		const auto index = static_cast<std::size_t>(position);
		if (index >= size) { ended = true; break; }
		// The last source frame is held: its interpolation partner is itself, so a one-frame sample is
		// not silence, and a fractional step keeps the frame for the rest of its duration. The voice ends
		// only once the position has passed the end of the sample.
		const std::size_t next = index + 1 < size ? index + 1 : index;
		const auto fraction = static_cast<float>(position - static_cast<double>(index));
		if (released && f >= releaseFrom) { fade -= 1.0f / static_cast<float>(FadeFrames); }
		if (fade <= 0.0f) { ended = true; break; }
		dst[f] += (data[index] * (1.0f - fraction) + data[next] * fraction) * (gain * fade);
		position += step;
		if (position >= static_cast<double>(size)) { ended = true; }
	}
	return !ended;
}

namespace
{

//! Source of RackZoneInputs::id(): a pool's identity in a note's marks must be unique for the process and
//! never reused, so a rack rebuilt at the same address cannot inherit another pool's finished samples.
std::atomic<std::uint64_t> s_nextId{0};

} // namespace

RackZoneInputs::RackZoneInputs() : m_id(++s_nextId) {}

RackZoneInputs::~RackZoneInputs() = default;

void RackZoneInputs::prepare(const std::vector<int>& routedChains, int chainCount, f_cnt_t frames,
	sample_rate_t outputRate)
{
	releaseBlocks();
	if (frames <= 0 || chainCount <= 0) { return; }
	m_blocks.resize(static_cast<std::size_t>(chainCount));
	for (const int chain : routedChains)
	{
		if (chain < 0 || chain >= chainCount) { continue; }
		auto block = std::make_unique<Block>();
		block->frames.assign(static_cast<std::size_t>(frames), SampleFrame{});
		m_blocks[static_cast<std::size_t>(chain)] = std::move(block);
	}
	m_outputRate = outputRate > 0 ? outputRate : m_outputRate;
	m_frames = frames;
}

void RackZoneInputs::releaseBlocks()
{
	m_blocks.clear();
	m_frames = 0;
}

void RackZoneInputs::clear()
{
	releaseBlocks();
	for (RackZoneVoice& voice : m_voices) { voice.owner.store(nullptr, std::memory_order_relaxed); }
}

auto RackZoneInputs::routes(int chain) const -> bool
{
	return chain >= 0 && chain < static_cast<int>(m_blocks.size()) && m_blocks[static_cast<std::size_t>(chain)] != nullptr;
}

void RackZoneInputs::deliver(int chain, const SampleFrame* block)
{
	if (!routes(chain) || block == nullptr) { return; }
	Block& target = *m_blocks[static_cast<std::size_t>(chain)];
	// Held for one block add: several instrument tracks may feed this rack from different workers.
	while (m_lock.test_and_set(std::memory_order_acquire)) {}
	for (f_cnt_t f = 0; f < m_frames; ++f) { target.frames[static_cast<std::size_t>(f)] += block[f]; }
	target.live.store(true, std::memory_order_relaxed);
	m_lock.clear(std::memory_order_release);
}

auto RackZoneInputs::voiceFor(const RackZoneNote& note) -> RackZoneVoice*
{
	for (RackZoneVoice& voice : m_voices)
	{
		if (voice.owner.load(std::memory_order_acquire) != note.id) { continue; }
		// The handle pointer alone cannot tell a continuing note from a pooled handle reused for a new note:
		// the reused handle keeps the same pointer, and tempo resize rescales and truncates its frame count,
		// so a continuing note can report a smaller frame count next period. The generation the handle carries
		// on construction and on every reuse is the stable identity: a changed generation is a new note and
		// restarts the voice; an unchanged one resumes where the voice left off.
		if (note.generation != voice.lastGeneration)
		{
			voice.restart();
			voice.lastGeneration = note.generation;
		}
		return &voice;
	}
	for (RackZoneVoice& voice : m_voices)
	{
		const void* expected = nullptr;
		if (voice.owner.compare_exchange_strong(expected, note.id, std::memory_order_acq_rel))
		{
			voice.restart();
			voice.lastGeneration = note.generation;
			return &voice;
		}
	}
	return nullptr;
}

auto RackZoneInputs::playedOut(const RackZoneNote& note) const -> bool
{
	if (note.marks == nullptr) { return false; }
	for (const RackZoneMark& mark : *note.marks)
	{
		if (mark.rack.load(std::memory_order_relaxed) != m_id) { continue; }
		if (mark.generation.load(std::memory_order_relaxed) == note.generation) { return true; }
	}
	return false;
}

void RackZoneInputs::markPlayedOut(const RackZoneNote& note)
{
	if (note.marks == nullptr) { return; }
	for (RackZoneMark& mark : *note.marks)
	{
		if (mark.rack.load(std::memory_order_relaxed) != m_id) { continue; }
		// The mark this pool already owns: a later note instance on the same handle takes it over, so the
		// generation always names the note that finished the sample here last.
		mark.generation.store(note.generation, std::memory_order_relaxed);
		return;
	}
	for (RackZoneMark& mark : *note.marks)
	{
		std::uint64_t expected = 0;
		if (!mark.rack.compare_exchange_strong(expected, m_id, std::memory_order_acq_rel)) { continue; }
		mark.generation.store(note.generation, std::memory_order_relaxed);
		return;
	}
	// The note has played its sample out in all RackZoneMarkCount racks: the first mark makes room, so a note
	// routed through more racks than the set holds remembers the most recent ones.
	RackZoneMark& mark = (*note.marks).front();
	mark.rack.store(m_id, std::memory_order_relaxed);
	mark.generation.store(note.generation, std::memory_order_relaxed);
}

void RackZoneInputs::leaveTail(RackZoneVoice& voice, const RackZoneNote& note, const SampleBuffer& sample, double step,
	int chain, const void* source)
{
	voice.sample = &sample;
	voice.step = step;
	voice.gain = note.gain;
	voice.chain = chain;
	voice.source = source;
	// A finished handle is removed by the engine after this period: the voice, still fading, plays on as a tail.
	// The fields above are written before this release store and stay fixed while the voice is a tail.
	if (note.finished && note.released && !voice.ended && source != nullptr)
	{
		voice.owner.store(&voice, std::memory_order_release);
	}
}

auto RackZoneInputs::playVoice(const RackZoneNote& note, const SampleBuffer& sample, SampleFrame* dst, int chain,
	const void* source) -> bool
{
	if (!active() || note.id == nullptr || sample.empty()) { return false; }
	// A note whose sample this pool has played to its end sounds nothing here for the rest of its life: it is
	// not voiced again, so it neither restarts that sample nor takes a voice another note could play. The
	// mark names this pool - another mixer channel's rack plays its own sample for the same held note.
	if (playedOut(note)) { return false; }
	// A voice advances by the note's pitch over the sample's own rate, so only a finite positive step can play:
	// zero - pitch 0, the frequency of a key an active session tuning table or the microtuner does not map, or
	// a sample that reports no rate - would hold one source frame for the whole note and never end, and a
	// negative or non-finite one makes the frame index the voice converts from its position undefined. Such a
	// note is silence: it is not voiced, so it holds no voice of the pool either.
	const double step = note.pitch * static_cast<double>(sample.sampleRate()) / static_cast<double>(m_outputRate);
	if (!std::isfinite(step) || step <= 0.0) { return false; }
	RackZoneVoice* voice = voiceFor(note);
	if (voice == nullptr) { return false; }
	voice->touched.store(m_period.load(std::memory_order_relaxed), std::memory_order_relaxed);
	voice->lastFramesPlayed = note.framesPlayed;
	const f_cnt_t start = std::clamp<f_cnt_t>(note.startOffset, 0, m_frames);
	// The release offset counts from the period's start, the voice's block from the note's start.
	const f_cnt_t releaseFrom = note.releaseOffset > start ? note.releaseOffset - start : 0;
	if (voice->render(sample, dst + start, m_frames - start, step, note.gain, note.released, releaseFrom))
	{
		leaveTail(*voice, note, sample, step, chain, source);
		return true;
	}
	// The sample is spent here: mark this pool on the note (so later periods leave it silent here) and hand the
	// voice back now, not at the next endPeriod that finds it untouched - a held one-shot keeps asking for a
	// voice every period, so 32 of them would hold the whole pool while they play nothing.
	markPlayedOut(note);
	voice->owner.store(nullptr, std::memory_order_release);
	return true;
}

auto RackZoneInputs::tailChains(const void* source) const -> std::uint64_t
{
	std::uint64_t chains = 0;
	const unsigned period = m_period.load(std::memory_order_relaxed);
	for (const RackZoneVoice& voice : m_voices)
	{
		if (voice.isTailOf(source, period)) { chains |= chainBit(voice.chain); }
	}
	return chains;
}

auto RackZoneInputs::playTails(int chain, const void* source, SampleFrame* dst, const RackZones& zones) -> bool
{
	bool played = false;
	const unsigned period = m_period.load(std::memory_order_relaxed);
	for (RackZoneVoice& voice : m_voices)
	{
		if (!voice.isTailOf(source, period) || voice.chain != chain) { continue; }
		voice.touched.store(period, std::memory_order_relaxed);
		if (!zonesHold(zones, voice.sample)) { voice.ended = true; continue; }
		// A fade that ends inside this block still played it: the block is delivered.
		voice.render(*voice.sample, dst, m_frames, voice.step, voice.gain, true, 0);
		played = true;
	}
	return played;
}

auto RackZoneInputs::liveBlock(int chain) const -> const SampleFrame*
{
	if (!routes(chain)) { return nullptr; }
	const Block& block = *m_blocks[static_cast<std::size_t>(chain)];
	return block.live.load(std::memory_order_relaxed) ? block.frames.data() : nullptr;
}

void RackZoneInputs::endPeriod()
{
	for (const std::unique_ptr<Block>& block : m_blocks)
	{
		if (block == nullptr || !block->live.load(std::memory_order_relaxed)) { continue; }
		std::fill(block->frames.begin(), block->frames.end(), SampleFrame{});
		block->live.store(false, std::memory_order_relaxed);
	}
	// A voice whose note did not play this period has lost its note, and a tail whose fade is over has nothing left
	// to play: free it for the next one.
	const unsigned period = m_period.load(std::memory_order_relaxed);
	for (RackZoneVoice& voice : m_voices)
	{
		const bool lost = voice.touched.load(std::memory_order_relaxed) != period;
		if (lost || (voice.isTail() && voice.ended)) { voice.owner.store(nullptr, std::memory_order_release); }
	}
	m_period.store(period + 1, std::memory_order_relaxed);
}

auto RackZoneInputs::busyVoices() const -> int
{
	return static_cast<int>(std::count_if(m_voices.begin(), m_voices.end(),
		[](const RackZoneVoice& voice) { return voice.owner.load(std::memory_order_relaxed) != nullptr; }));
}

} // namespace lmms
