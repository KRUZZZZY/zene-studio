/*
 * RackZoneInputs.h - the notes a rack's key/velocity zones route: one input block per chain, and the voices
 *                    a zone's sample plays through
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

#ifndef LMMS_RACK_ZONE_INPUTS_H
#define LMMS_RACK_ZONE_INPUTS_H

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "LmmsTypes.h"
#include "RackZoneMarks.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms
{

class RackZones;
class SampleBuffer;

/*! One note as a rack zone sees it (RackZoneFeed reads it off a NotePlayHandle after the note rendered this
 *  period). Plain data, so the routing rules can be proved without an instrument. */
struct RackZoneNote
{
	const void* id = nullptr;   //!< the play handle: a voice follows its note by this
	int key = 0;                //!< the engine key the note plays
	int velocity = 0;           //!< the note's volume, 0..200 (the zones' velocity space)
	f_cnt_t framesPlayed = 0;   //!< frames the note has played, this period's included
	std::uint64_t generation = 0;  //!< the note instance's generation (NotePlayHandle::generation)
	f_cnt_t startOffset = 0;    //!< frames of this period before the note starts (its first period only)
	double pitch = 1.0;         //!< the note's frequency over DefaultBaseFreq (the track's base note sounds 1.0)
	float gain = 1.0f;          //!< the velocity as a level (volume / DefaultVolume)
	bool released = false;      //!< the note is off and in its release
	bool sounding = true;       //!< false for an arpeggio's/chord's master note and for a muted note
	/*! The note's own set of racks that played its sample out (@see RackZoneMarks), nullptr for a note voiced
	 *  without one (a hand-built note in a test). The pool reads it and appends to it; the memory is the
	 *  note's, so a held note never keeps a voice it cannot play. */
	RackZoneMarks* marks = nullptr;
	//! new-p20-104: the handle finished this period (NotePlayHandle::isFinished): the engine removes it
	bool finished = false;
	//! frames of this period before a released note's release begins (NotePlayHandle::releaseFrameThisPeriod):
	//! the voice fades from there, so a mid-period note-off keeps what played before it; frames() or more: later
	f_cnt_t releaseOffset = 0;
};

/*! One voice of a zone's sample: plays the decoded file from its start, linearly interpolated at the note's
 *  pitch, until the file ends or the note is released (then a FadeFrames fade). No resampler object and no
 *  buffer of its own, so restarting it for the next note is three stores. */
struct RackZoneVoice
{
	static constexpr f_cnt_t FadeFrames = 256;

	std::atomic<const void*> owner{nullptr};  //!< the note playing it; nullptr when free
	std::atomic<unsigned> touched{0};         //!< the inputs' period it last played in
	double position = 0.0;                    //!< the source frame it reads next
	std::uint64_t lastGeneration = 0;         //!< the generation the voice last voiced (a new one restarts it)
	f_cnt_t lastFramesPlayed = 0;             //!< kept so the prior framesPlayed heuristic still compiles if reverted
	float fade = 1.0f;
	bool ended = false;
	// What the voice last played, kept so it can finish its fade after its note's handle is gone (a TAIL).
	const SampleBuffer* sample = nullptr;     //!< the sample it last played
	double step = 0.0;                        //!< source frames per output frame of its last block
	float gain = 1.0f;                        //!< the note's gain of its last block
	int chain = -1;                           //!< the chain it plays on (-1: not told)
	const void* source = nullptr;             //!< the feed source (a bus's PlayHandleList) it plays for

	void restart();
	//! A tail is a voice whose note finished while its fade was under way: its owner is the voice's own address,
	//! which no note play handle can equal (handles are pooled and reused at one address, so keeping the note's id
	//! would let the next note on that handle take over the fade).
	auto isTail() const -> bool { return owner.load(std::memory_order_acquire) == static_cast<const void*>(this); }
	//! A tail of @a feedSource that has not played in @a period yet.
	auto isTailOf(const void* feedSource, unsigned period) const -> bool;
	//! Adds @a frames of @a sample into @a dst at @a step source frames per frame and @a gain; false once ended.
	//! @a step is a finite positive number of the sample's own frames per output frame (playVoice voices no
	//! note whose step is anything else, and a zero step would hold one source frame for the whole note).
	//! When @a released, the fade begins at frame @a releaseFrom of @a dst (none this block when it is @a frames or more).
	bool render(const SampleBuffer& sample, SampleFrame* dst, f_cnt_t frames, double step, float gain, bool released,
		f_cnt_t releaseFrom = 0);
};

/**
 * @brief The per-chain note inputs of a Rack (0.5.0 E20/E38), and the voices a zone's sample plays through.
 *
 * Built by the rack on the control thread, inside the model-change guard, whenever it re-wires: a block per
 * chain the graph renders (`prepare`), nothing for a chain it leaves out. In a period:
 *
 *  1. the audio workers that render instrument tracks (AudioBusHandle, through RackZoneFeed) DELIVER each
 *     chain's zoned notes into its block - several workers may feed one rack, so the add is under a spin
 *     flag held for the length of one block add, the shape of Mixer::mixToChannel's channel lock;
 *  2. the mixer worker that renders the rack's channel reads each chain's block (`liveBlock`) as an extra
 *     input of that chain's node (RackChainNode), after the channel's common input and the split;
 *  3. the same worker ENDS the period: delivered blocks are zeroed and voices no note played are freed.
 *
 * No step allocates. The voices are a fixed pool of VoiceCount: a note that finds none free is not voiced
 * (no stealing), and says so through busyVoices(). A voice whose sample has played to its end hands itself
 * back in that same period, and the note records the rack in its own fixed set of marks (RackZoneMarks), so
 * a held note neither keeps a voice it cannot use nor starts the same sample a second time in that rack.
 *
 * The mark is keyed by (rack, note instance): a held note whose track is moved to another mixer channel is a
 * different playback there, so the destination rack plays its own sample to its end while the rack that
 * finished the note's sample keeps it silent, and a note that comes back to it stays silent too.
 *
 * A zone sample fades over RackZoneVoice::FadeFrames after its note is released, which can outlast the note's own
 * handle (the engine removes a finished handle after its period): that voice then plays on as a TAIL, found by its
 * feed source and chain instead of by a handle (tailChains/playTails). Several bus workers share the voices: a
 * tail's fields are written before the release store of its owner marker and stay fixed while it is a tail, only
 * the worker of its source renders it, and endPeriod runs on the rack's worker after the bus stage.
 */
class LMMS_EXPORT RackZoneInputs
{
public:
	static constexpr int VoiceCount = 32;

	RackZoneInputs();
	~RackZoneInputs();

	RackZoneInputs(const RackZoneInputs&) = delete;
	auto operator=(const RackZoneInputs&) -> RackZoneInputs& = delete;

	// --- control thread, inside the model-change guard ---

	//! A block of @a frames for each of @a routedChains (indexes into a rack of @a chainCount chains).
	void prepare(const std::vector<int>& routedChains, int chainCount, f_cnt_t frames, sample_rate_t outputRate);
	//! No blocks (nothing is routed until the next prepare), but the voices keep their notes: a re-wire that
	//! routes the notes' chains again resumes their samples instead of restarting them.
	void releaseBlocks();
	//! No blocks and no voices: nothing is routed, and no note holds a voice.
	void clear();

	auto active() const -> bool { return m_frames > 0; }
	auto frames() const -> f_cnt_t { return m_frames; }

	// --- audio: the workers that render notes ---

	//! Whether @a chain has a block (it is in the graph this period).
	auto routes(int chain) const -> bool;
	//! Adds @a block (frames() frames) to @a chain's input.
	void deliver(int chain, const SampleFrame* block);
	//! Adds @a note's voice of @a sample to @a dst (frames() frames); false when no voice is free for it, when
	//! the note's pitch gives no finite positive step over the sample's rate (a note that cannot advance
	//! its voice is silence: it is not voiced and holds no voice), or when this pool is already one of the
	//! racks the note marks as having played its sample out (@see RackZoneMark - the note is silence here).
	//! @a chain and @a source (the feed's PlayHandleList) say where the voice plays: a note that finishes while its
	//! sample fades leaves the voice as a tail for playTails() to finish (without a @a source it is cut off).
	auto playVoice(const RackZoneNote& note, const SampleBuffer& sample, SampleFrame* dst, int chain = -1,
		const void* source = nullptr) -> bool;
	//! One bit per chain (0..63) @a source has a tail on that has not played this period.
	auto tailChains(const void* source) const -> std::uint64_t;
	//! Adds the tails of @a source on @a chain into @a dst (frames() frames): each voice finishes its fade after its
	//! note's handle finished. A tail whose sample no zone of @a zones holds any more is dropped, not played. False
	//! when no tail played.
	auto playTails(int chain, const void* source, SampleFrame* dst, const RackZones& zones) -> bool;

	// --- audio: the worker that renders the rack ---

	//! @a chain's delivered block this period, or nullptr when nothing was delivered.
	auto liveBlock(int chain) const -> const SampleFrame*;
	//! Zeroes what was delivered and frees the voices no note played this period.
	void endPeriod();

	//! Voices held by a note (introspection).
	auto busyVoices() const -> int;

	//! This pool's identity in a note's marks (introspection; unique for the process, never reused).
	auto id() const -> std::uint64_t { return m_id; }

private:
	struct Block
	{
		std::vector<SampleFrame> frames;
		std::atomic<bool> live{false};
	};

	auto voiceFor(const RackZoneNote& note) -> RackZoneVoice*;
	//! Makes @a voice a tail when its note finished and its fade is still under way.
	void leaveTail(RackZoneVoice& voice, const RackZoneNote& note, const SampleBuffer& sample, double step, int chain,
		const void* source);
	//! Whether this pool is one of the racks @a note marks as having played its sample out (silence here).
	auto playedOut(const RackZoneNote& note) const -> bool;
	//! Appends this pool to @a note's marks - the period its sample ran out here.
	void markPlayedOut(const RackZoneNote& note);

	//! Index = chain; nullptr for a chain the graph does not render.
	std::vector<std::unique_ptr<Block>> m_blocks;
	std::array<RackZoneVoice, VoiceCount> m_voices;
	//! This pool's identity in a note's marks: unique for the process, so a rebuilt rack never inherits one.
	std::uint64_t m_id = 0;
	std::atomic_flag m_lock = ATOMIC_FLAG_INIT;
	std::atomic<unsigned> m_period{1};
	f_cnt_t m_frames = 0;
	sample_rate_t m_outputRate = 44100;
};

} // namespace lmms

#endif // LMMS_RACK_ZONE_INPUTS_H
