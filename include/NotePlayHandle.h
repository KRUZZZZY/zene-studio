/*
 * NotePlayHandle.h - declaration of class NotePlayHandle which manages
 *                    playback of a single note by an instrument
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_NOTE_PLAY_HANDLE_H
#define LMMS_NOTE_PLAY_HANDLE_H

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "ArticulationEvents.h"
#include "BasicFilters.h"
#include "MpeSynthExpression.h"
#include "Note.h"
#include "PlayHandle.h"
#include "RackZoneMarks.h"
#include "Track.h"

class QReadWriteLock;

namespace lmms
{

class InstrumentTrack;
class MidiClip;
class NotePlayHandle;

using NotePlayHandleList = QList<NotePlayHandle*>;

class LMMS_EXPORT NotePlayHandle : public PlayHandle, public Note
{
public:
	void * m_pluginData;
	//! The note's filter state, built in place on the first filtered period. It is not
	//! heap-allocated: InstrumentSoundShaping::processAudioBuffer runs on the audio thread
	//! and must not allocate (cluster new-p12-96).
	std::optional<BasicFilters<>> m_filter;
	//! The second stage of the double filter types, built in place with m_filter for the
	//! same reason (BasicFilters::setFilterType would otherwise allocate it on that thread).
	std::optional<BasicFilters<>> m_filterSubFilter;

	// length of the declicking fade in
	f_cnt_t m_fadeInLength;

	// specifies origin of NotePlayHandle
	enum class Origin
	{
		MidiClip,		/*! playback of a note from a MIDI clip */
		MidiInput,	/*! playback of a MIDI note input event */
		NoteStacking,	/*! created by note stacking instrument function */
		Arpeggio,		/*! created by arpeggio instrument function */
	};

	NotePlayHandle( InstrumentTrack* instrumentTrack,
					const f_cnt_t offset,
					const f_cnt_t frames,
					const Note& noteToPlay,
					NotePlayHandle* parent = nullptr,
					int midiEventChannel = -1,
					Origin origin = Origin::MidiClip );
	~NotePlayHandle() override;

	// Sized for the largest in-handle plugin note state, BitInvader's per-note wavetable copy;
	// each user static_asserts its own fit (Monstro.cpp, TripleOscillator.cpp, BitInvader.cpp).
	static constexpr std::size_t PluginDataStorageSize = 1024;

	//! In-handle storage for plugin note state that must be created on the audio path.
	void* pluginDataStorage() noexcept { return m_pluginDataStorage; }

	void * operator new ( size_t size, void * p )
	{
		return p;
	}

	void setVolume( volume_t volume ) override;
	void setPanning( panning_t panning ) override;

	/*! Sends this note's captured MPE pressure and timbre to the instrument.
	 *
	 *  Task #649. Pitch was already applied by the engine itself (a frequency
	 *  ratio in updateFrequency(), docs/MPE.md §2.4); pressure and timbre have
	 *  no frequency to ride on, so they leave the engine the way every other
	 *  per-note MIDI gesture does: as MIDI events on the channel this note's
	 *  note-on took (midiChannel()), which for a note captured from an MPE
	 *  controller is the note's own member channel.
	 *
	 *  Channel pressure followed by CC74 (MpeTimbreController) - the two axes
	 *  an MPE controller sends per note. A note that carries no expression
	 *  sends nothing here, so a project that never captured expression reaches
	 *  the instrument exactly as it did before - with one exception (cluster
	 *  5200): pressure and CC74 are channel state, so when the engine's own
	 *  earlier expression send left them standing on the channel this note's
	 *  note-on takes, play() asks the track to hand the receiver the neutral
	 *  values BEFORE that note-on (processOutEventForNote's clearStaleExpression,
	 *  set when !hasMpeExpression()). The track decides per channel and per axis
	 *  from who wrote the value last, so a live controller or the note's own
	 *  articulation CC is kept, and MIDI parts' channels are covered (see
	 *  InstrumentTrack::processMpeExpressionOutEvent). The expression sends this
	 *  function and the stream make go through that entry point. Never at
	 *  note-off: a release tail keeps the expression it was played with.
	 *
	 *  Realtime rule: two MidiEvents and a virtual call, no allocation and no
	 *  lock, exactly like the note-on it is sent with.
	 */
	void sendMpeExpressionMidi( const TimePos& time = TimePos(), f_cnt_t offset = 0 );

	//! Q050-015: what the note's articulation sends with its start - set by the track that triggers the note
	//! (and copied to each layer that plays it); sent in play() just before the note-on, at its offset.
	void setArticulation( const ArticulationEvents& events ) { m_articulation = events; }
	const ArticulationEvents& articulation() const { return m_articulation; }

	int midiKey() const;
	int midiChannel() const
	{
		return m_midiChannel;
	}

	/*! convenience function that returns offset for the first period and zero otherwise,
		used by instruments to handle the offset: instruments have to check this property and
		add the correct number of empty frames in the beginning of the period */
	f_cnt_t noteOffset() const
	{
		return m_totalFramesPlayed == 0
			? offset()
			: 0;
	}

	const float& frequency() const
	{
		return m_frequency;
	}

	/*! Returns frequency without pitch wheel influence */
	float unpitchedFrequency() const
	{
		return m_unpitchedFrequency;
	}

	//! Get the current per-note detuning for this note
	float currentDetuning() const { return m_baseDetuning->value(); }

	/*! Renders one chunk using the attached instrument into the buffer */
	void play( std::span<SampleFrame> buffer ) override;

	/*! Returns whether playback of note is finished and thus handle can be deleted */
	bool isFinished() const override
	{
		return m_released && framesLeft() <= 0;
	}

	/*! Returns number of frames left for playback */
	f_cnt_t framesLeft() const;

	/*! Returns how many frames have to be rendered in current period */
	f_cnt_t framesLeftForCurrentPeriod() const;

	/*! Returns whether the play handle plays on a certain track */
	bool isFromTrack( const Track* _track ) const override;

	//! Q050-074.1: the note's rendering counts toward its instrument track's synthesis load.
	SynthesisLoad* synthesisLoad() noexcept override;

	/*! Releases the note (and plays release frames) */
	void noteOff( const f_cnt_t offset = 0 );

	/*! Returns number of frames to be played until the note is going to be released */
	f_cnt_t framesBeforeRelease() const
	{
		return m_framesBeforeRelease;
	}

	/*! The frame of the period the note last played (counted from the period's start) at which its release
	    began: the period's start (the note's first frame in its first period) when it was already releasing,
	    framesPerPeriod when it did not begin by that period's end. The note-off's frame is period-relative, so
	    a note released in the period it started in reports that frame even when it lies past the frames the
	    note plays that period. */
	f_cnt_t releaseFrameThisPeriod() const
	{
		return m_releaseFrameThisPeriod;
	}

	/*! Returns how many frames were played since release */
	f_cnt_t releaseFramesDone() const
	{
		return m_releaseFramesDone;
	}

	/*! Returns the number of frames to be played after release according to
	    the release times in the envelopes */
	f_cnt_t actualReleaseFramesToDo() const;

	/*! Returns total numbers of frames to play (including release frames) */
	f_cnt_t frames() const
	{
		return m_frames;
	}

	/*! Sets the total number of frames to play (including release frames) */
	void setFrames( const f_cnt_t _frames );

	/*! Returns whether note was released */
	bool isReleased() const
	{
		return m_released;
	}

	bool isReleaseStarted() const
	{
		return m_releaseStarted;
	}

	/*! Returns total numbers of frames played so far */
	f_cnt_t totalFramesPlayed() const
	{
		return m_totalFramesPlayed;
	}

	/*! A per-note instance identifier: bumped every time a NotePlayHandle is constructed or pooled-reused,
	 *  so a handle reused for a new note carries a different generation than the note it last voiced. A voice
	 *  follows a note by its handle pointer; the generation tells a continuing note from a reused handle. */
	std::uint64_t generation() const
	{
		return m_generation;
	}

	/*! The racks that have played THIS note instance's zone sample to its end (RackZoneMark): a fixed set, so
	 *  the memory ends with the note instead of taking one of a rack's voices. Read and appended on the audio
	 *  thread by RackZoneInputs, empty again in every new note instance - a pooled handle is constructed
	 *  afresh, which is a different note. */
	auto rackZoneMarks() -> RackZoneMarks&
	{
		return m_rackZoneMarks;
	}

	/*! Returns volume level at given frame (envelope/LFO) */
	float volumeLevel( const f_cnt_t frame );

	/*! Returns instrument track which is being played by this handle (const version) */
	const InstrumentTrack* instrumentTrack() const
	{
		return m_instrumentTrack;
	}

	/*! Returns instrument track which is being played by this handle */
	InstrumentTrack* instrumentTrack()
	{
		return m_instrumentTrack;
	}

	/*! Returns whether note has a parent, e.g. is not part of an arpeggio or a chord */
	bool hasParent() const
	{
		return m_hasParent;
	}

	/*! Returns origin of note */
	Origin origin() const
	{
		return m_origin;
	}

	/*! 0.5.0 Q050-040 (L07): the clip this note was triggered from, so the chase check can tell a
	 *  same-key note at the same clip-relative position in another overlapping clip apart from this
	 *  one. Null for live-input, keyswitch and arpeggio/stacking handles, which come from no clip.
	 *  Only an identity tag: the handle can outlive the clip, so the pointer may dangle and must never
	 *  be dereferenced - use originatesFrom() to ask whether a live clip is the origin. */
	const MidiClip* clip() const
	{
		return m_clip;
	}

	//! Record the originating clip and its playbackSerial() (a live clip; audio thread, no allocation).
	void setClip(const MidiClip* clip);

	/*! True when this handle was triggered from @a clip itself. Compares the serial stored by setClip()
	 *  with the clip's own and never dereferences the stored pointer (which may dangle once the clip is
	 *  deleted), so a clip built later at the same address is not mistaken for the origin. */
	bool originatesFrom(const MidiClip* clip) const;

	/*! Q050-040 r4: the Note::id() of the clip note this handle was triggered from (-1 for a handle that
	 *  comes from no clip note). The handle IS a copy of the note, so its own id() is a fresh one; this
	 *  keeps the source identity, which tells two same-key, same-position notes of one clip apart.
	 *  Set once where the handle is created (triggerNote, audio thread): a plain int, no allocation. */
	int sourceNoteId() const
	{
		return m_sourceNoteId;
	}

	void setSourceNoteId(int id)
	{
		m_sourceNoteId = id;
	}

	/*! Returns whether note has children */
	bool isMasterNote() const
	{
		return m_subNotes.size() > 0 || m_hadChildren;
	}

	void setMasterNote()
	{
		m_hadChildren = true;
		setUsesBuffer( false );
	}

	/*! Returns whether note is muted */
	bool isMuted() const
	{
		return m_muted;
	}

	/*! Mutes playback of note */
	void mute();

	/*! Returns index of NotePlayHandle in vector of note-play-handles
	    belonging to this instrument track - used by arpeggiator.
	    Ignores child note-play-handles, returns -1 when called on one */
	int index() const;

	/*! Returns whether given NotePlayHandle instance is equal to *this */
	bool operator==( const NotePlayHandle & _nph ) const;

	/*! Returns whether NotePlayHandle belongs to pattern track and pattern track is muted */
	bool isPatternTrackMuted()
	{
		return m_patternTrack && m_patternTrack->isMuted();
	}

	/*! Sets attached pattern track */
	void setPatternTrack(Track* t)
	{
		m_patternTrack = t;
	}

	/*! Process note detuning automation */
	void processTimePos(const TimePos& time, float pitchValue, bool isRecording);

	/*! Updates total length (m_frames) depending on a new tempo */
	void resize( const bpm_t newTempo );

	/*! Set song-global offset (relative to containing MIDI clip) in order to properly perform the note detuning */
	void setSongGlobalParentOffset( const TimePos& offset )
	{
		m_songGlobalParentOffset = offset;
	}

	/*! Returns song-global offset */
	const TimePos& songGlobalParentOffset() const
	{
		return m_songGlobalParentOffset;
	}

	void setFrequencyUpdate()
	{
		m_frequencyNeedsUpdate = true;
	}

	/*! Sets the key this handle glides from when it is a slide note.
	 *  -1 (default) disables the glide. Set by InstrumentTrack::play(). */
	void setSlideSourceKey( int key )
	{
		m_slideSourceKey = key;
	}

	int slideSourceKey() const
	{
		return m_slideSourceKey;
	}

	/*! Whether this handle has to glide right now: it is a slide note, a
	 *  source key was found, its length is known and the instrument supports
	 *  slide notes (per-instrument opt-out, SPEC-slide-notes D-3). */
	bool hasSlideGlide() const;

	/*! Pitch offset in semitones at \a progress (0 = source key, 1 = own key)
	 *  of a slide glide from \a fromKey to \a toKey. Linear in pitch, i.e.
	 *  exponential in Hz. Pure math, unit-tested in SlideNotesTest. */
	static float slidePitchOffset( int fromKey, int toKey, float progress );

	/*! Frequency ratio an MPE bend of \a pitchCents applies to a note
	 *  (task #601): 2^(cents/1200), i.e. exponential in Hz like every other
	 *  pitch offset here. updateFrequency() multiplies the instrument
	 *  frequency by this; pure math, unit-tested in MpeExpressionTest. */
	static float mpePitchRatio( int pitchCents )
	{
		return std::exp2( pitchCents / ( 100.f * 12.f ) );
	}

	/*! Q050-016: the note's MPE pitch bend at the current play position - the
	 *  stream's value at this tick when the note carries a pitch stream, else
	 *  the scalar snapshot (#601). updateFrequency() reads this, so streamed
	 *  pitch curves retune a built-in synthesiser from period to period while
	 *  the pitch bend events the stream schedules reach a MIDI consumer
	 *  sample-accurately. */
	int effectiveMpePitchCents() const;

	/*! Q050-311: the note's MPE pressure / CC74 timbre at the current play
	 *  position - the stream's value at this tick when the note carries a
	 *  stream for that axis, else the scalar snapshot. MpeSynthExpression reads
	 *  these once per period to shape a built-in synthesiser's note. */
	int effectiveMpePressure() const;
	int effectiveMpeTimbre() const;

	//! Q050-311: the per-note running state of MpeSynthExpression (audio thread only).
	MpeSynthExpression::State& mpeSynthState() { return m_mpeSynthState; }

	/*! Q050-016: send the expression events whose point falls in this period,
	 *  each at its own frame offset inside the period, so the stream's pitch,
	 *  pressure and timbre reach the instrument where the points name them.
	 *  A note with no stream does nothing at all (the scalar path is
	 *  unchanged). Realtime contract: reads only the note's own vectors, no
	 *  allocation and no lock, the same path the note-on events use. */
	void scheduleMpeExpressionStream( f_cnt_t framesThisPeriod );

	/*! Q050-016: the period offset of a stream point's frame, or no value
	 *  when it falls outside the period. Pure math, so static (unit-tested
	 *  in MpeNoteStorageTest, like slidePitchOffset in SlideNotesTest): the
	 *  scheduler passes everything it needs.
	 *
	 *  Absence is std::nullopt, not a numeric sentinel: f_cnt_t is uint64_t,
	 *  so a -1 sentinel becomes UINT64_MAX -- a value that looks like a
	 *  valid huge frame count and that a caller's `offset < 0` check can
	 *  never catch (new-p20-91).
	 *
	 *  64-bit throughout: frame positions past 2^31 are real (f_cnt_t is
	 *  64-bit), and on LLP64 (Windows) `long` is 32 bits, so std::lround and
	 *  `long` deltas truncate them. std::llround and std::int64_t keep them. */
	static std::optional<f_cnt_t> mpeStreamPointOffset( tick_t tick, f_cnt_t startFrame,
		f_cnt_t framesThisPeriod, f_cnt_t periodStart, double framesPerTick );

#ifdef LMMS_TESTING
	/*! Test seam: while \a counter is non-null, every stream point the scheduler
	 *  examines increments it. Null in product use, so the audio path is
	 *  unchanged there; MpePlaybackTest uses it to prove that a period does not
	 *  walk the stream's history again. */
	static void setMpeStreamPointScanCounterForTest( std::size_t* counter );
#endif

private:
	//! Q050-016: send one streamed axis value to the instrument (pitch bend,
	//! channel pressure or CC74) at \a offset frames into the period.
	void sendMpeExpressionAxisEvent( int axis, int value, f_cnt_t offset );

	//! Q050-016: the tick, from the note's own start, a frame within it sits at.
	tick_t mpeStreamTick( f_cnt_t frameWithinNote ) const;

	//! Q050-016: schedule the points of one axis that fall in this period: a
	//! point belongs to the period whose frame bounds [startFrame, startFrame +
	//! framesThisPeriod) contain the frame its tick rounds to.
	//! \a startTick is that start frame's own tick, the binary search's bound.
	void scheduleMpeStreamAxis( const std::vector<MpeExpressionPoint>* points, int axis, int base,
		bool firstPeriod, f_cnt_t startFrame, tick_t startTick,
		f_cnt_t framesThisPeriod, f_cnt_t periodStart, float framesPerTick );
	class BaseDetuning
	{
	public:
		BaseDetuning( DetuningHelper* detuning );

		void setValue( float val )
		{
			m_value = val;
		}

		float value() const
		{
			return m_value;
		}


	private:
		float m_value;

	} ;

	void updateFrequency();
	//! Where this period's release begins, counted down by m_releaseCountdown (see releaseFrameThisPeriod()); called
	//! once per played period, before play() counts the release.
	f_cnt_t advanceReleaseFrame( f_cnt_t framesThisPeriod );

	InstrumentTrack* m_instrumentTrack;		// needed for calling
											// InstrumentTrack::playNote
	f_cnt_t m_frames;						// total frames to play
	f_cnt_t m_totalFramesPlayed;			// total frame-counter - used for
											// figuring out whether a whole note
											// has been played
	std::uint64_t m_generation = 0;			// bumped per construction/reuse (see generation())
	MpeSynthExpression::State m_mpeSynthState;	// Q050-311: pressure/timbre shaping state
	f_cnt_t m_framesBeforeRelease;			// number of frames after which note
											// is released
	f_cnt_t m_releaseFramesToDo;			// total numbers of frames to be
											// played after release
	f_cnt_t m_releaseFramesDone;			// number of frames done after
											// release of note
	NotePlayHandleList m_subNotes;			// used for chords and arpeggios
	volatile bool m_released;				// indicates whether note is released
	bool m_releaseStarted;
	bool m_hasMidiNote;
	std::atomic_bool m_baseInstrumentNoteAccepted{true};
	RackZoneMarks m_rackZoneMarks;				// racks that played this note's zone sample out
	bool m_hasParent;						// indicates whether note has parent
	NotePlayHandle * m_parent;			// parent note
	bool m_hadChildren;
	bool m_muted;							// indicates whether note is muted
	Track* m_patternTrack;						// related pattern track

	// tempo reaction
	bpm_t m_origTempo;						// original tempo
	f_cnt_t m_origFrames;					// original m_frames

	int m_origBaseNote;

	float m_frequency;
	float m_unpitchedFrequency;

	BaseDetuning* m_baseDetuning;
	//! The root note's own detuning, stored inline so starting a note allocates nothing (sub-notes point at the root's).
	std::optional<BaseDetuning> m_ownBaseDetuning;
	TimePos m_songGlobalParentOffset;

	int m_midiChannel;
	Origin m_origin;

	//! 0.5.0 Q050-040: the originating clip instance (see clip()); null outside clip playback. An identity
	//! tag only - it may dangle once the clip is deleted; m_clipSerial is what tells instances apart.
	const MidiClip* m_clip = nullptr;
	//! new-p15-139: the originating clip's MidiClip::playbackSerial() when setClip() ran, 0 for no clip.
	std::uint64_t m_clipSerial = 0;
	//! 0.5.0 Q050-040 r4: the originating clip note's Note::id(), -1 outside clip playback (see sourceNoteId()).
	int m_sourceNoteId = -1;

	bool m_frequencyNeedsUpdate;				// used to update pitch
	int m_slideSourceKey;					// key a slide note glides from, -1 = none
	ArticulationEvents m_articulation;		// Q050-015: sent ahead of the note-on
	bool m_keyswitchDown = false;			// the articulation's keyswitch is pressed and not yet let go
	alignas(std::max_align_t) std::byte m_pluginDataStorage[PluginDataStorageSize];
	f_cnt_t m_releaseFrameThisPeriod = 0;	// new-p20-104: see releaseFrameThisPeriod()
	f_cnt_t m_releaseCountdown = 0;	// new-p20-104: period-relative frames until the release, for releaseFrameThisPeriod()

	static std::atomic<std::uint64_t> s_generationCounter;  // source of generation()
} ;


const int INITIAL_NPH_CACHE = 256;
const int NPH_CACHE_INCREMENT = 16;

class NotePlayHandleManager
{
public:
	static void init();
	static NotePlayHandle * acquire( InstrumentTrack* instrumentTrack,
					const f_cnt_t offset,
					const f_cnt_t frames,
					const Note& noteToPlay,
					NotePlayHandle* parent = nullptr,
					int midiEventChannel = -1,
					NotePlayHandle::Origin origin = NotePlayHandle::Origin::MidiClip );
	static void release( NotePlayHandle * nph );
	static void extend( int i );
	static void free();

private:
	static NotePlayHandle ** s_available;
	static QReadWriteLock s_mutex;
	static std::atomic_int s_availableIndex;
	static int s_size;
};


} // namespace lmms

#endif // LMMS_NOTE_PLAY_HANDLE_H
