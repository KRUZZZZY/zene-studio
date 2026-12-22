/*
 * InstrumentTrack.h - declaration of class InstrumentTrack, a track which
 *                     holds an instrument-plugin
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

#ifndef LMMS_INSTRUMENT_TRACK_H
#define LMMS_INSTRUMENT_TRACK_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include <memory>
#include "ArticulationMap.h"
#include "AudioBusHandle.h"
#include "InstrumentFunctions.h"
#include "InstrumentLayers.h"
#include "InstrumentMidiParts.h"
#include "InstrumentSoundShaping.h"
#include "Microtuner.h"
#include "Midi.h"
#include "MidiEventProcessor.h"
#include "MidiInputTransform.h"
#include "MidiPort.h"
#include "MidiTakeCapture.h"
#include "MpeExpression.h"
#include "NotePlayHandle.h"
#include "Piano.h"
#include "Plugin.h"
#include "RenderDiagnostics.h"
#include "Track.h"

//! cluster 5186: the modulation-lifetime regression installs a watchable instrument in a track.
class ModulationAudioViewTest;

namespace lmms
{


class Instrument;
class DataFile;
class MidiClip;

namespace gui
{

class InstrumentTrackView;
class InstrumentTrackWindow;
class InstrumentTuningView;
class MidiCCRackView;

} // namespace gui


class LMMS_EXPORT InstrumentTrack : public Track, public MidiEventProcessor
{
	Q_OBJECT
	mapPropertyFromModel(int,getVolume,setVolume,m_volumeModel);
public:
	InstrumentTrack( TrackContainer* tc );
	~InstrumentTrack() override;

	// used by instrument
	void processAudioBuffer( SampleFrame* _buf, const f_cnt_t _frames,
							NotePlayHandle * _n );

	MidiEvent applyMasterKey( const MidiEvent& event );

	void processInEvent( const MidiEvent& event, const TimePos& time = TimePos(), f_cnt_t offset = 0 ) override;
	void processOutEvent( const MidiEvent& event, const TimePos& time = TimePos(), f_cnt_t offset = 0 ) override;
	/*! NotePlayHandle path: preserve this handle's base-instrument decision through its own note-off.
	 *  @a clearStaleExpression is set by the note-on of a note that carries no MPE expression of its
	 *  own (see processMpeExpressionOutEvent for the model). */
	void processOutEventForNote( const MidiEvent& event, const TimePos& time, f_cnt_t offset,
		std::atomic_bool& baseInstrumentAccepted, bool clearStaleExpression = false );

	/*! Cluster 5200: channel pressure and CC74 are CHANNEL state, so a receiver keeps what a
	 *  note's expression left on its channel until something replaces it. A note WITHOUT
	 *  expression that follows an expressive one on that channel must not inherit it.
	 *
	 *  Owner model: for each receiver channel and each of the two axes (0 pressure, 1 CC74) the
	 *  track records who wrote the value standing there last - Neutral, NoteExpression (the
	 *  engine's own per-note send, through this entry point) or Other (anything else that
	 *  reached the instrument: an articulation CC, a MIDI CC model, automation, live input).
	 *  The slots are relaxed atomics, keyed by the channel the INSTRUMENT actually got the event
	 *  on - with MIDI parts a channel event is broadcast to every part channel and note-ons go
	 *  to the part's channel, so the input channel of a note is not the key. A second table,
	 *  keyed by the event channel, does the same for the external MIDI port, which filters but
	 *  never remaps channels.
	 *
	 *  The note-on of an expressionless note takes the receiver's channel BACK to neutral by a
	 *  compare-and-swap NoteExpression -> Neutral, and only on a success sends the neutral value,
	 *  to that one channel and BEFORE the note-on, so a receiver that samples its channel state
	 *  when a voice starts starts neutral. An axis owned by Other (a live controller, or the
	 *  note's own articulation, which is sent before its note-on) is never overwritten.
	 *  An expressive note's own sends keep their order (after its note-on) and the note-off
	 *  sends nothing, so a release tail keeps its expression.
	 *
	 *  Race bound: the slots are written from the audio thread and from the MIDI-input thread
	 *  without a lock. A live write racing the compare-and-swap can reach the receiver in either
	 *  order - exactly what two unsynchronised writers to one channel already do. No lock, no
	 *  allocation, no logging and no signal on these paths. */
	void processMpeExpressionOutEvent( const MidiEvent& event, const TimePos& time, f_cnt_t offset );

	/*! MPE per-note expression capture (task #601).
	 *
	 *  The per-channel expression state of this track's MIDI input. Only fed
	 *  while MpeExpression::isEnabled(); with MPE off it stays untouched and
	 *  the input path behaves exactly as before. */
	MpeExpression& mpeExpression() { return m_mpeExpression; }
	const MpeExpression& mpeExpression() const { return m_mpeExpression; }
	//! 0.5.0 L07 (ED-145): what this track does to live MIDI input (MidiInputTransform.h).
	MidiInputTransform& inputTransform() { return m_inputTransform; }
	//! Q050-054.1: the arrangement MIDI take capture this track's live input feeds while armed
	//! (track.set_midi_arm) and transport.record runs (MidiTakeRecorder).
	MidiTakeCapture& midiTakeCapture() { return m_midiTakeCapture; }
	const MidiTakeCapture& midiTakeCapture() const { return m_midiTakeCapture; }
	//! 0.5.0 L09 (MX-035): every note of the track started this many milliseconds later (0..500) - a
	//! manual offset for a slow instrument or to sit a part behind the beat. Saved only when set.
	int delayMs() const { return m_delayMs.load(std::memory_order_relaxed); }
	void setDelayMs(int ms) { m_delayMs.store(std::clamp(ms, 0, 500), std::memory_order_relaxed); }
	//! 0.5.0 L07 (ED-121): the track's articulations (ArticulationMap.h); write with the track locked.
	ArticulationMap& articulations() { return m_articulations; }
	const ArticulationMap& articulations() const { return m_articulations; }

	//! 0.5.0 MX-114: the track's MIDI parts - zones sending notes to several channels of a multitimbral plug-in.
	InstrumentMidiParts& midiParts() { return m_midiParts; }
	const InstrumentMidiParts& midiParts() const { return m_midiParts; }
	//! 0.5.0 MX-112: the track's instrument layer rack (InstrumentLayers.h).
	InstrumentLayers& layers() { return m_layers; }
	const InstrumentLayers& layers() const { return m_layers; }

	/*! The live note handle playing \a key, or nullptr. Readback for the
	 *  captured expression (and what a piano-roll expression editor would
	 *  read while the note sounds). */
	NotePlayHandle* playingNote( int key ) const;

	/*! Mark every NotePlayHandle this track is currently driving for a
	 *  frequency recomputation (board card #712). The session-wide tuning
	 *  table calls this from the CONTROL thread after a table flip; each
	 *  handle picks the flag up on the AUDIO thread's next period
	 *  (NotePlayHandle::play -> updateFrequency), so the write is a plain
	 *  bool store on both sides - no allocation, no lock, and no frequency is
	 *  computed off the control thread. Both lists are walked: the keyed MIDI
	 *  notes (m_notes) and every handle the engine is playing this period
	 *  (m_processHandles, which is where clip-driven notes live). */
	void retunePlayingNotes()
	{
		for (int key = 0; key < NumKeys; ++key)
		{
			for (auto& channelNotes : m_notes)
			{
				if (channelNotes[key] != nullptr) { channelNotes[key]->setFrequencyUpdate(); }
			}
		}
		for (NotePlayHandle* handle : m_processHandles)
		{
			handle->setFrequencyUpdate();
		}
	}

	// silence all running notes played by this track
	/*! Silences every sounding note of this track and returns how many
	 *  top-level NotePlayHandles were actually removed (cluster new-p11-39):
	 *  chord/arpeggio sub-notes belong to their parent and are not counted,
	 *  and a removed PresetPreviewHandle is not a note. Counted under the
	 *  model-change guard this function already holds, so the read cannot
	 *  race the render thread's own edits of the handle list. */
	std::size_t silenceAllNotes( bool removeIPH = false );

	bool isSustainPedalPressed() const
	{
		return m_sustainPedalPressed;
	}

	f_cnt_t beatLen( NotePlayHandle * _n ) const;


	// for capturing note-play-events -> need that for arpeggio,
	// filter and so on
	void playNote( NotePlayHandle * _n, std::span<SampleFrame> workingBuffer );

	QString instrumentName() const;
#ifdef LMMS_TESTING
	/*! Q050-311 test seam: install an instrument the test constructed itself (a built-in compiled into
	 *  the test executable, because a Windows test host cannot load plug-in modules) the same way
	 *  loadInstrument() installs one. The track takes ownership. */
	void setInstrumentForTest( Instrument* instrument );
#endif
	//! 0.5.0 Q050-018: the original `<instrument>` XML the file carried, kept while the instrument is a placeholder
	//! (its module or hosted plug-in binary is missing) and written back unchanged on save; null otherwise.
	const QDomElement& preservedInstrument() const { return m_preservedInstrument; }
	const Instrument *instrument() const
	{
		return m_instrument;
	}

	Instrument *instrument()
	{
		return m_instrument;
	}

	void deleteNotePluginData( NotePlayHandle * _n );

	// name-stuff
	void setName( const QString & _new_name ) override;

	// translate given key of a note-event to absolute key (i.e.
	// add global master-pitch and base-note of this instrument track)
	int masterKey( int _midi_key ) const;

	// translate pitch to midi-pitch [0,16383]
	int midiPitch() const
	{
		return static_cast<int>( ( ( m_pitchModel.value() + m_pitchModel.range()/2 ) * MidiMaxPitchBend ) / m_pitchModel.range() );
	}

	/*! \brief Returns current range for pitch bend in semitones */
	int midiPitchRange() const
	{
		return m_pitchRangeModel.value();
	}

	// play everything in given frame-range - creates note-play-handles
	bool play( const TimePos & _start, const f_cnt_t _frames,
						const f_cnt_t _frame_base, int _clip_num = -1 ) override;
	//! R3.3: whether a note of @a clip at @a songTick plays under the track's
	//! composite (and audition). True for every note of a track with neither.
	bool compPlays(const MidiClip* clip, int songTick) const;
	//! Q050-054.1: whether a loop-recorded take @a clip plays under the active-take model - an ordinary
	//! clip always does; a take only when it is its group's active take, or a composite, an audition or
	//! "play all takes" decides instead (the SampleTrack rule). Lock-free: the render thread calls it.
	bool takePlays(const MidiClip* clip) const;
	//! What play() applies to a fresh note play handle beyond the note itself: velocity jitter,
	//! the slide source, the song-global offset (@a songOffset: the song position of the clip's own
	//! time 0 for the pass playing), the clip's transpose and chord follow at @a chordTick - the
	//! song tick the note actually starts sounding at on this pass (the playhead for a chased or
	//! clip-start note, its own onset otherwise; InstrumentTrackNotes.cpp).
	void decorateNoteHandle(NotePlayHandle* handle, const MidiClip* clip, NoteVector::const_iterator note,
		NoteVector::const_iterator first, bool songGlobal, const TimePos& songOffset, tick_t chordTick, uint32_t midiSeed) const;
	//! 0.5.0 L07 (ED-130): the clip's controller lanes at @a tick (clip time), each sent to the
	//! instrument when its value changed or the playback jumped (InstrumentTrackNotes.cpp).
	void playClipControllers(const MidiClip* clip, tick_t tick, f_cnt_t offset);
	//! One note play() starts: its clip and place in it, and how it is played.
	struct NoteTrigger
	{
		const MidiClip* clip;
		NoteVector::const_iterator note;
		NoteVector::const_iterator first;
		bool songGlobal;
		uint32_t midiSeed;
		class PatternTrack* patternTrack;
		tick_t songTick;  //!< the song position playing now: a looped clip's pass included (swing's phase)
	};
	//! Whether a note starts at @a curStart: on it, under the clip's own start, or chased
	//! (InstrumentTrackNotes.cpp). @a chaseNow is a start, a jump, a loop or an unmute this
	//! pass (Q050-040); a note an already-sounding handle covers is not started again.
	bool noteStartsNow(const Note& note, const TimePos& curStart, const MidiClip* clip, bool chaseNow) const;
	//! Whether a live (not released) note play handle of this track already plays @a note:
	//! the chase must not double a note that a seek or loop left sounding (Q050-040). The handle's
	//! originating clip must be @a clip itself: a same-key note in another overlapping clip is a
	//! different note (Q050-040 r2).
	bool noteIsAlreadySounding(const Note& note, const MidiClip* clip) const;
	//! Whether the note plays this time: not muted, on this pass, past its chance roll (InstrumentTrackNotes.cpp).
	bool notePlaysNow(const Note& note, uint32_t midiSeed) const;
	//! Start the note: its articulation, its handle and its repeats, delayed by swing and the MIDI offset.
	void triggerNote(const NoteTrigger& trigger, f_cnt_t offset, f_cnt_t frames, const TimePos& curStart);
	//! Audio thread (Q050-015): an articulation's program change, control change and keyswitch press, at @a offset
	//! in the period and @a time, for the note on @a key at @a volume; true when a keyswitch is down and
	//! releaseKeyswitch() is owed. Nothing is sent when a layer rack leaves this track's instrument out of the note.
	bool sendArticulationEvents(const ArticulationEvents& events, int channel, int key, int volume, const TimePos& time, f_cnt_t offset);
	void releaseKeyswitch(int key, int channel, const TimePos& time, f_cnt_t offset);
	static constexpr int KeyswitchVelocity = 100;
	//! 0.5.0 ED-029: @a position (clip time) folded into the clip's loop, when it has one.
	static TimePos loopedPosition(const MidiClip* clip, const TimePos& position);
	//! Where a note starting in the pass at @a passBase (clip time) is cut: the clip's end, and on a
	//! @a looped clip (song playback) the end of that pass's loop (InstrumentTrackNotes.cpp).
	static tick_t passEnd(const MidiClip* clip, tick_t passBase, bool looped);
	// create new view for me
	gui::TrackView* createView( gui::TrackContainerView* tcv ) override;

	// create new track-content-object = clip
	Clip* createClip(const TimePos & pos) override;


	// called by track
	void saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode) override;
	void loadTrackSpecificSettings( const QDomElement & _this ) override;
	void loadTrackSpecificSettings(const QDomElement& _this, bool presetMode) override;

	using Track::setJournalling;


	/*! load instrument whose name matches given one.
	 *  Q050-359: the instrument is built BEFORE the track's own is touched. A module that cannot be created (an
	 *  unknown name, a host with no runtime, a plug-in binary that is not installed) is refused: the track keeps its
	 *  instrument, its state, its name, its stream and its reported latency, and the answer is that unchanged
	 *  instrument - never null, so a caller that loads a file into the result cannot dereference a null. A track
	 *  with no instrument at all has nothing to keep: it gets the empty placeholder (descriptor "dummy"), which is
	 *  the answer, as it always was. A caller tells a refusal by what it got: its descriptor name is not the one
	 *  it asked for. An empty name asks for the placeholder and is honoured.
	 *
	 *  The answer alone cannot tell a refusal from a success - the kept instrument may be of the very module that
	 *  was asked for (two CLAP or VST3 devices share one module name) - so a caller that must know passes
	 *  @a refused: it is set to true exactly when the load was refused (the answer is then the instrument the
	 *  track already had, and nothing may be loaded into it on the request's behalf), false otherwise. */
	Instrument * loadInstrument(const QString & _instrument_name,
				const Plugin::Descriptor::SubPluginFeatures::Key* key = nullptr,
				bool keyFromDnd = false, bool* refused = nullptr);

	/*! Q050-359: while a load is in flight, the play handles of @a instrument survive this track's removal sweeps
	 *  (AudioEngine::removePlayHandlesOfTypes -> InstrumentPlayHandle::isFromTrack). A hosted instrument registers
	 *  its stream in its constructor and sweeps every instrument handle of its track in its destructor, so without
	 *  this the candidate's stream and the live instrument's stream would each be taken away by the other's
	 *  teardown. Control thread only; nullptr ends the retention. */
	void retainStreamOf(const Instrument* instrument) noexcept
	{
		m_retainedStreamOwner.store(instrument, std::memory_order_relaxed);
	}
	bool retainsStreamOf(const Instrument* instrument) const noexcept
	{
		return instrument != nullptr && m_retainedStreamOwner.load(std::memory_order_relaxed) == instrument;
	}
	/*! Q050-359: true while a load keeps ANOTHER instrument's stream on this track. The stream of a candidate that
	 *  is still being built, or of the instrument it is about to replace, stays silent for that moment - two
	 *  streams of one track would process its effect chain at the same time. Audio thread: one relaxed load. */
	bool suspendsStreamOf(const Instrument* instrument) const noexcept
	{
		const Instrument* const owner = m_retainedStreamOwner.load(std::memory_order_relaxed);
		return owner != nullptr && owner != instrument;
	}

	AudioBusHandle* audioBusHandle()
	{
		return &m_audioBusHandle;
	}

	MidiPort * midiPort()
	{
		return &m_midiPort;
	}

	const IntModel *baseNoteModel() const
	{
		return &m_baseNoteModel;
	}

	IntModel *baseNoteModel()
	{
		return &m_baseNoteModel;
	}

	IntModel *firstKeyModel()
	{
		return &m_firstKeyModel;
	}

	IntModel *lastKeyModel()
	{
		return &m_lastKeyModel;
	}

	//! Q050-074.1: this track's share of the engine's synthesis stage (its play handles feed it).
	SynthesisLoad& synthesisLoad() { return m_synthesisLoad; }
	const SynthesisLoad& synthesisLoad() const { return m_synthesisLoad; }

	bool keyRangeImport() const;
	bool isKeyMapped(int key) const;
	int firstKey() const;
	int lastKey() const;
	int baseNote() const;
	float baseFreq() const;

	Piano *pianoModel()
	{
		return &m_piano;
	}

	Microtuner *microtuner()
	{
		return &m_microtuner;
	}

	bool isArpeggioEnabled() const
	{
		return m_arpeggio.m_arpEnabledModel.value();
	}

	// simple helper for removing midiport-XML-node when loading presets
	static void removeMidiPortNode( DataFile& dataFile );

	FloatModel * pitchModel()
	{
		return &m_pitchModel;
	}

	FloatModel * volumeModel()
	{
		return &m_volumeModel;
	}

	FloatModel * panningModel()
	{
		return &m_panningModel;
	}

	IntModel* pitchRangeModel()
	{
		return &m_pitchRangeModel;
	}

	IntModel * mixerChannelModel() override
	{
		return &m_mixerChannelModel;
	}

	BoolModel* useMasterPitchModel()
	{
		return &m_useMasterPitchModel;
	}

	void setPreviewMode( const bool );

	bool isPreviewMode() const
	{
		return m_previewMode;
	}
	
	void replaceInstrument(DataFile dataFile);

	void autoAssignMidiDevice( bool );
	//! R5.4: the track the auto-assigned MIDI input follows - the one last created or last focused
	//! in the piano roll or piano view, i.e. the track being monitored; nullptr when there is none.
	static InstrumentTrack* autoAssignedTrack() { return s_autoAssignedTrack; }

	//! Returns a non-owning pointer to the model for the knob at the given index in the track's MIDI CC rack
	FloatModel* midiCCModel(int index) const { return m_midiCCModel[index].get(); }

	/*! Whether the piano roll is recording right now.
	 *
	 *  PUBLISHED BY THE GUI, READ BY THE RENDER THREAD. The piano roll's own flag
	 *  (PianoRoll::m_recording) is a plain bool the GUI thread writes, so the render
	 *  path must not read it: InstrumentTrack::play() runs on the audio thread, and
	 *  asking a QWidget from there is both a data race and a Qt call on the wrong
	 *  thread (cluster new-p15-83). The state is published here instead, as one
	 *  atomic word with relaxed ordering - a flag, with no order to keep. */
	static void setPianoRollRecording(bool recording) noexcept
	{
		s_pianoRollRecording.store(recording, std::memory_order_relaxed);
	}
	//! The published piano-roll recording state (see setPianoRollRecording).
	static bool isPianoRollRecording() noexcept
	{
		return s_pianoRollRecording.load(std::memory_order_relaxed);
	}

signals:
	void instrumentChanged();
	void midiNoteOn( const lmms::Note& );
	void midiNoteOff( const lmms::Note& );
	void newNote();
	void endNote();

protected:
	QString nodeName() const override
	{
		return "instrumenttrack";
	}

	// get the name of the instrument in the saved data
	QString getSavedInstrumentName(const QDomElement & thisElement) const;
	void capturePlaceholder(const QDomElement& instrumentNode);


protected slots:
	void updateBaseNote();
	void updatePitch();
	void updatePitchRange();
	void updateMixerChannel();


private:
	bool loadConvertedInstrument(const QDomElement& instrumentNode);

	struct NoteActivitySnapshot
	{
		int activeNotes;
		std::uint32_t noteOnGeneration;
	};

	//! GUI-polled activity state; the note event paths update it without emitting Qt signals.
	void recordNoteOnActivity();
	void recordNoteOffActivity();
	NoteActivitySnapshot noteActivitySnapshot() const;

	/*! cluster 5186 (new-p12-159): destroys this track's instrument - the ONE place an instrument
	 *  is destroyed, whatever the reason (the track goes, the file names another instrument, the
	 *  user picks another one). The modulation target that points at the instrument is closed
	 *  FIRST, so the audio thread's block can no longer call into an instrument that is tearing
	 *  down: the base destructor is too late for that, because it runs after the derived one. */
	void destroyInstrument();

	//! Q050-359: the loadInstrument() steps, all on the control thread.
	Instrument * trialInstrument(const QString & name, const Plugin::Descriptor::SubPluginFeatures::Key* key,
		bool keyFromDnd);
	void adoptInstrument(Instrument * candidate);
	Instrument * refuseLoad(bool* refused);
	//! Q050-359: the instrument whose play handles retainStreamOf() keeps out of this track's removal sweeps.
	std::atomic<const Instrument*> m_retainedStreamOwner{nullptr};

	void processCCEvent(int controller);
	//! Cluster 5200: who is sending a pressure/CC74 (see processMpeExpressionOutEvent). Plain is
	//! everything the engine or the user sends that is not a note's own expression.
	enum class MpeOutRole { Plain, NoteExpression, ExpressionlessNoteOn };
	//! Cluster 5200: who wrote the value an axis of a receiver channel holds.
	enum class MpeAxisOwner : std::uint8_t { Neutral = 0, NoteExpression, Other };
	//! Per channel, the owner of the two axes: 0 channel pressure, 1 CC74 (MpeTimbreController).
	using MpeOwnerTable = std::atomic<std::uint8_t>[16][2];
	static constexpr int MpeAxisCount = 2;

	void processOutEventImpl(const MidiEvent& event, const TimePos& time, f_cnt_t offset,
		std::atomic_bool* baseInstrumentAccepted, MpeOutRole role);

	//! The owner axis of @a event (0 pressure, 1 CC74), or -1 for an event that is neither.
	static int mpeOwnerAxis(const MidiEvent& event) noexcept;
	//! The value @a event carries on @a axis (mpeOwnerAxis).
	static int mpeAxisValue(const MidiEvent& event, int axis) noexcept;
	//! The owner @a event makes of its axis when sent with @a role: Other, or - for the note's own
	//! expression - NoteExpression, or Neutral when the value is the neutral 0.
	static MpeAxisOwner mpeOwnerAfter(const MidiEvent& event, int axis, MpeOutRole role) noexcept;
	//! Marks @a owner on the channels of @a channelMask for @a axis (relaxed stores).
	static void markMpeOwners(MpeOwnerTable& owners, std::uint16_t channelMask, int axis, MpeAxisOwner owner) noexcept;
	//! Records what a channel event just written to @a instrumentMask's channels (and to the MIDI port on
	//! event.channel()) did to the owner state; a no-op for an event that is not pressure or CC74.
	void noteMpeChannelWrite(const MidiEvent& event, MpeOutRole role, std::uint16_t instrumentMask) noexcept;
	//! A live pressure/CC74 about to be handed to the instrument: marks Other, then forwards it.
	bool forwardLiveEventToInstrument(const MidiEvent& event, const TimePos& time, f_cnt_t offset);
	//! CAS NoteExpression -> Neutral; true when this call took the axis back (and the value must be sent).
	static bool takeBackMpeAxis(std::atomic<std::uint8_t>& owner) noexcept;
	//! The neutral value of @a axis (a note without expression) as an event on @a channel.
	static MidiEvent neutralMpeEvent(int axis, int channel) noexcept;
	//! Before an expressionless note-on on @a channel: the neutral value of every axis the engine's own
	//! expression still holds there, sent to the instrument / to the MIDI port (event channel) alone.
	void clearStaleInstrumentExpression(int channel, const TimePos& time, f_cnt_t offset);
	void clearStalePortExpression(int channel, const TimePos& time, f_cnt_t offset);

	// MPE capture (task #601). Runs on whatever thread delivered the event and never writes a
	// note handle: the capture is published in this track's atomics and applied by the render
	// thread (cluster 3192 - the JACK backend dispatches MIDI from its audio callback BEFORE the
	// render owner scope is entered, so this path may not wait for the engine's model lock, and it
	// may not reach through a note pointer the render thread can retire).
	bool trackMpeInputEvent( const MidiEvent& event );
	//! 0.5.0 Q050-039: the release velocity a note-off carried (MPE or standard MIDI,
	//! new-p16-87), converted to the note's own volume scale
	//! (Note::releaseVelocityFromMidi), or -1 when the event carries none. Pure: it
	//! touches no note. The caller stores it on the note it resolves under the engine guard
	//! (processInEvent's MidiNoteOff branch), gated on that note's channel matching.
	int captureReleaseVelocity( const MidiEvent& event );
	//! processInEvent's note-off: resolves the live note on the event's key under the engine guard,
	//! stores the release velocity on it, releases it and drops the track's reference.
	void releaseLiveNote( const MidiEvent& event, f_cnt_t offset );
	//! Cluster 3192: publishes channel @a channel's current expression for the render thread - one
	//! atomic store, any thread, no lock and no note pointer.
	void publishLiveMpeExpression( int channel );
	//! Cluster 3192: AUDIO THREAD ONLY. Applies the published expression of @a note's own channel
	//! to the handle, so the pitch, pressure and timbre the render path reads are written by the
	//! render thread alone.
	void applyLiveMpeExpression( NotePlayHandle& note );
	//! Live input through the track's MIDI input transform (InstrumentTrackNotes.cpp): true when
	//! the event was handled here - transformed and played, or dropped.
	bool handleInputTransform( const MidiEvent& event, const TimePos& time, f_cnt_t offset );

	// 0.5.0 MX-112/MX-114/MX-120 (InstrumentTrackNotes.cpp)
	//! processOutEvent's note-on, note-off and other messages to the instrument (@a fallbackChannel is the
	//! channel the track would use without MIDI parts).
	//! (@a role ExpressionlessNoteOn: the stale expression of the channel the note-on takes is cleared first.)
	void sendNoteOn( const MidiEvent& event, int key, int fallbackChannel, const TimePos& time, f_cnt_t offset,
		std::atomic_bool* baseInstrumentAccepted, MpeOutRole role );
	void sendNoteOff( const MidiEvent& event, int key, int fallbackChannel, const TimePos& time, f_cnt_t offset,
		std::atomic_bool* baseInstrumentAccepted );
	//! A channel-wide message to the instrument (every part channel with parts); records the pressure/CC74 owner.
	void sendChannelEvent( const MidiEvent& event, const TimePos& time, f_cnt_t offset, MpeOutRole role );
	//! The <midicontrollers> element: the MIDI CC rack's knob values.
	void loadMidiControllers( const QDomElement& element );
	//! A channel-wide or per-key message sent to the MIDI parts' channels: the mask of the channels it was
	//! written to (one bit each), 0 when there are no parts.
	std::uint16_t sendToParts( const MidiEvent& event, const TimePos& time, f_cnt_t offset );
	//! A note-on/off sent to the instrument, told to the per-voice modulators that follow this track.
	void noteVoiceChanged( bool on, int channel, int key, f_cnt_t offset );
	//! The layers, MIDI parts and output-bus routes, saved beside the instrument.
	void saveZeneInstrumentSettings( QDomDocument& doc, QDomElement& element, bool presetMode );
	void loadZeneInstrumentSettings(const QDomElement& element, bool presetMode);
	//! Whether @a name is one of those elements (the loader must not take it for an instrument plug-in).
	static bool isZeneInstrumentNode( const QString& name );

	//! Before the port: destroyed after it, so no event the port delivers reaches a freed capture.
	MidiTakeCapture m_midiTakeCapture;
	MidiPort m_midiPort;

	MpeExpression m_mpeExpression;
	/*! Cluster 3192: each member channel's live expression as the render thread reads it - the
	 *  three axes packed into ONE atomic word (so a period never sees one axis of a message and
	 *  another of the next: pitch 14 bits, pressure 7, timbre 7), written by the MIDI input thread
	 *  and applied by NotePlayHandle::play(). Never serialized: with MPE off it stays zero and the
	 *  input path behaves exactly as it did before this feature. */
	std::array<std::atomic<std::uint32_t>, MpeExpression::ChannelCount> m_mpeLive{};
	//! Cluster 3192: the packed word's "this channel has published" bit, so the value-initialised
	//! zero means "nothing published" and a real all-neutral capture (pitch -48 st) is distinct
	//! from it. Layout: bit 31 published, bits 14-27 pitch + MaxPitchCents, bits 7-13 pressure,
	//! bits 0-6 timbre.
	static constexpr std::uint32_t MpeLivePublished = 1u << 31;
	//! Cluster 5200: who wrote each axis of each channel last (MpeAxisOwner), relaxed atomics - see
	//! processMpeExpressionOutEvent. Keyed by the receiver channel the instrument got the event on, ...
	MpeOwnerTable m_mpeInstrumentOwner{};
	//! ... and by the event channel handed to the external MIDI port (which filters but never remaps).
	MpeOwnerTable m_mpePortOwner{};
	MidiInputTransform m_inputTransform;
	ArticulationMap m_articulations;
	std::atomic<int> m_delayMs{0};
	std::atomic<int> m_activeUiNotes{0};
	std::atomic<std::uint32_t> m_noteOnGeneration{0};

	/*! Cluster 5078: the live MIDI-input notes by [channel][key]. With MPE on, each sounding note
	 *  owns a member channel, so the same key can sound on two channels and a note-off or key
	 *  message belongs to the channel it arrived on. Whenever the message's channel is not an MPE
	 *  member channel the old rule holds - one voice per key, any channel resolves it (liveNote()). */
	NotePlayHandle* m_notes[MpeExpression::ChannelCount][NumKeys];
	//! The channel's row in m_notes (a channel outside 0..15 shares row 0).
	static int liveRow( int channel ) { return ( channel >= 0 && channel < MpeExpression::ChannelCount ) ? channel : 0; }
	//! The live note a message on \a channel for \a key refers to, or nullptr (InstrumentTrackNotes.cpp).
	NotePlayHandle* liveNote( int channel, int key ) const;
	//! The first live note on \a key whatever its channel, or nullptr.
	NotePlayHandle* anyLiveNote( int key ) const;
	//! Drops every m_notes reference to \a note (its destructor: the audio thread, no lock).
	void forgetLiveNote( const NotePlayHandle* note );
	NotePlayHandleList m_sustainedNotes;

	/*! cluster new-p9-189: how many note-ons of each key are sounding. sendNoteOn()/
	 *  sendNoteOff() run on the AUDIO thread and silenceAllNotes() runs on the control
	 *  thread, so the count is atomic and never guarded by a mutex: a waiting audio
	 *  thread would stall a period. */
	std::array<std::atomic<int>, NumKeys> m_runningMidiNotes{};
	/*! cluster new-p9-189: legacy lock, retained only as a test sentinel. The note paths
	 *  publish their state through the atomics above and Piano's own atomic key state, so
	 *  product code never acquires this lock; the regression test takes it with
	 *  tryLock(0) to prove the audio path does not. Like AutomatableModel's
	 *  m_valueBufferMutex, it must stay un-acquired. */
	QMutex m_midiNotesMutex;

	bool m_sustainPedalPressed;

	bool m_silentBuffersProcessed;

	//! 0.5.0 Q050-040: this track's mute as the render thread saw it one play() pass back.
	//! Render thread's own (Song::processNextBuffer is the one scheduler), so a plain bool.
	bool m_mutedLastPlay = false;

	bool m_previewMode;

	IntModel m_baseNoteModel;	//!< The "A4" or "440 Hz" key (default 69)
	IntModel m_firstKeyModel;	//!< First key the instrument reacts to
	IntModel m_lastKeyModel;	//!< Last key the instrument reacts to
	SynthesisLoad m_synthesisLoad;	//!< Q050-074.1: written by the render workers, read by mixer.cpu_load

	bool m_hasAutoMidiDev;
	static InstrumentTrack *s_autoAssignedTrack;

	//! The published piano-roll recording state (see setPianoRollRecording): the
	//! GUI writes it, the render thread reads it, and nothing else touches it.
	inline static std::atomic_bool s_pianoRollRecording{false};

	NotePlayHandleList m_processHandles;

	//! The clips of the pass playing, in getClipsInRange's order. Its capacity is kept at this track's
	//! clip count on the control thread (see the clipAdded connection in the constructor), so play()
	//! never grows it on the audio thread.
	clipVector m_playClips;

	FloatModel m_volumeModel;
	FloatModel m_panningModel;

	AudioBusHandle m_audioBusHandle;

	FloatModel m_pitchModel;
	IntModel m_pitchRangeModel;
	IntModel m_mixerChannelModel;
	BoolModel m_useMasterPitchModel;

	Instrument * m_instrument;
	//! 0.5.0 Q050-018: the file's original instrument element while the instrument is only a placeholder (null otherwise)
	QDomElement m_preservedInstrument;
	InstrumentSoundShaping m_soundShaping;
	InstrumentFunctionArpeggio m_arpeggio;
	InstrumentFunctionNoteStacking m_noteStacking;

	Piano m_piano;

	Microtuner m_microtuner;

	std::unique_ptr<BoolModel> m_midiCCEnable;
	std::unique_ptr<FloatModel> m_midiCCModel[MidiControllerCount];

	// 0.5.0: declared last, so they go first - the layers unlink from the models above while those still exist.
	InstrumentMidiParts m_midiParts;   //!< MX-114
	InstrumentLayers m_layers{this};   //!< MX-112

	friend class gui::InstrumentTrackView;
	friend class gui::InstrumentTrackWindow;
	friend class NotePlayHandle;
	friend class gui::InstrumentTuningView;
	friend class gui::MidiCCRackView;
	//! cluster 5186: the regression needs an instrument in the track it can watch from its own
	//! destructor, so that it can see the modulation target close BEFORE the teardown starts.
	friend class ::ModulationAudioViewTest;

} ;



} // namespace lmms

#endif // LMMS_INSTRUMENT_TRACK_H
