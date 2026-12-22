/*
 * NotePlayHandle.cpp - implementation of class NotePlayHandle which manages
 *                      playback of a single note by an instrument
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

#include "NotePlayHandle.h"

#include "AudioEngine.h"
#include "DetuningHelper.h"
#include "InstrumentSoundShaping.h"
#include "InstrumentTrack.h"
#include "Instrument.h"
#include "MidiClip.h"
#include "MpeExpression.h"
#include "RealtimeMemory.h"
#include "SessionTuning.h"
#include "Song.h"
#include "lmms_math.h"

namespace lmms
{

NotePlayHandle::BaseDetuning::BaseDetuning( DetuningHelper *detuning ) :
	m_value( detuning ? detuning->automationClip()->valueAt( 0 ) : 0 )
{
}






NotePlayHandle::NotePlayHandle( InstrumentTrack* instrumentTrack,
								const f_cnt_t _offset,
								const f_cnt_t _frames,
								const Note& n,
								NotePlayHandle *parent,
								int midiEventChannel,
								Origin origin ) :
	PlayHandle( PlayHandle::Type::NotePlayHandle, _offset ),
	Note(n),
	m_pluginData( nullptr ),
	m_instrumentTrack( instrumentTrack ),
	m_frames( 0 ),
	m_totalFramesPlayed( 0 ),
	m_framesBeforeRelease( 0 ),
	m_releaseFramesToDo( 0 ),
	m_releaseFramesDone( 0 ),
	m_subNotes(),
	m_released( false ),
	m_releaseStarted( false ),
	m_hasMidiNote( false ),
	m_baseInstrumentNoteAccepted( true ),
	m_rackZoneMarks(),
	m_hasParent( parent != nullptr  ),
	m_parent( parent ),
	m_hadChildren( false ),
	m_muted( false ),
	m_patternTrack( nullptr ),
	m_origTempo( Engine::getSong()->getTempo() ),
	m_origBaseNote( instrumentTrack->baseNote() ),
	m_frequency( 0 ),
	m_unpitchedFrequency( 0 ),
	m_baseDetuning( nullptr ),
	m_songGlobalParentOffset( 0 ),
	m_midiChannel( midiEventChannel >= 0 ? midiEventChannel : instrumentTrack->midiPort()->realOutputChannel() ),
	m_origin( origin ),
	m_frequencyNeedsUpdate( false ),
	m_slideSourceKey( -1 )
{
	m_generation = ++s_generationCounter;  // a new note instance (or pool reuse): its own generation
	lock();
	if( hasParent() == false )
	{
		m_baseDetuning = &m_ownBaseDetuning.emplace(detuning().get());
		m_instrumentTrack->m_processHandles.push_back( this );
	}
	else
	{
		m_baseDetuning = parent->m_baseDetuning;

		parent->m_subNotes.push_back( this );
		parent->m_hadChildren = true;

		m_patternTrack = parent->m_patternTrack;

		parent->setUsesBuffer( false );

		// Q050-015: an arpeggio step is a sounding note the arpeggio's base note never sounds itself (play() sends
		// no note-on for an arpeggio base), so the step carries the base's articulation and sends it just before its
		// own note-on - a copy of four integers, no allocation. A chord-stacking sub-note does not need it: its
		// parent (the played note, or an arpeggio step) creates it inside its own play(), after that parent sent the
		// articulation ahead of its own note-on at the same offset, so every voice of the chord already follows it.
		if( origin == Origin::Arpeggio )
		{
			m_articulation = parent->m_articulation;
		}
	}

	updateFrequency();

	setFrames( _frames );

	// inform attached components about new MIDI note (used for recording in Piano Roll)
	if( m_origin == Origin::MidiInput )
	{
		m_instrumentTrack->midiNoteOn( *this );
	}

	if (m_instrumentTrack->instrument() && m_instrumentTrack->instrument()->isSingleStreamed())
	{
		setUsesBuffer( false );
	}

	setAudioBusHandle(instrumentTrack->audioBusHandle());

	// 0.5.0 L10 (MX-121): a played note (not an arpeggio's or chord's sub-note) restarts the
	// modulators that follow this track - atomics only, safe on the audio thread.
	if (!hasParent() && Engine::getSong() != nullptr)
	{
		Engine::getSong()->modulationLayer().noteStarted(m_instrumentTrack->id());
	}

	unlock();
}


NotePlayHandle::~NotePlayHandle()
{
	lock();
	noteOff( 0 );

	if( hasParent() == false )
	{
		m_instrumentTrack->m_processHandles.removeAll( this );
	}
	else
	{
		m_parent->m_subNotes.removeOne( this );
	}

	if( m_pluginData != nullptr )
	{
		m_instrumentTrack->deleteNotePluginData( this );
	}

	m_instrumentTrack->forgetLiveNote( this );

	m_subNotes.clear();

	if (buffer().data() != nullptr)
	{
		releaseBuffer();
	}

	// Q050-016 round 3: this is the realtime teardown path. If the handle holds
	// the last reference to its note's expression stream (the note was edited
	// or deleted while it played), the snapshot is retired, not freed - the
	// control thread's MpeStreamSnapshot::reclaimRetired() frees it later.
	retireMpeStreamDeferred();

	unlock();
}




void NotePlayHandle::setClip(const MidiClip* clip)
{
	m_clip = clip;
	m_clipSerial = clip != nullptr ? clip->playbackSerial() : 0;
}




bool NotePlayHandle::originatesFrom(const MidiClip* clip) const
{
	return clip != nullptr && m_clip == clip && m_clipSerial == clip->playbackSerial();
}




void NotePlayHandle::setVolume( volume_t _volume )
{
	Note::setVolume( _volume );

	const int baseVelocity = m_instrumentTrack->midiPort()->baseVelocity();

	m_instrumentTrack->processOutEvent( MidiEvent( MidiKeyPressure, midiChannel(), midiKey(), midiVelocity( baseVelocity ) ) );
}




void NotePlayHandle::sendMpeExpressionMidi( const TimePos& time, f_cnt_t offset )
{
	if( !hasMpeExpression() )
	{
		// Nothing was captured on this note, so there is nothing to send after its
		// note-on. The expression an EARLIER note left standing on this channel is
		// taken back BEFORE the note-on instead (play() asks for it with
		// processOutEventForNote's clearStaleExpression), so a receiver that
		// samples its channel state at voice start starts neutral. A stream is
		// sent by scheduleMpeExpressionStream(), after this, so its own points
		// still win.
		return;
	}

	// The note's own channel is the channel its note-on took: for a note
	// captured from an MPE controller that is the note's member channel, so
	// the instrument can tell this note's expression from any other note's.
	//
	// Q050-016: an axis the note carries a stream for is scheduled by
	// scheduleMpeExpressionStream() at each point's own offset, so this
	// scalar send skips it to avoid sending the snapshot first.
	const bool streamPressure = hasMpeStream() && mpeStream().hasPressure();
	const bool streamTimbre = hasMpeStream() && mpeStream().hasTimbre();

	// processMpeExpressionOutEvent(): the engine's own per-note expression, which the track records as
	// such so a later expressionless note-on can take it back (cluster 5200).
	if( !streamPressure )
	{
		m_instrumentTrack->processMpeExpressionOutEvent(
			MidiEvent( MidiChannelPressure, midiChannel(), mpePressure() ), time, offset );
	}

	// CC74 is MPE's timbre ("Y") axis, the same controller number the capture
	// path consumes (MpeTimbreController, include/MpeExpression.h).
	if( !streamTimbre )
	{
		m_instrumentTrack->processMpeExpressionOutEvent(
			MidiEvent( MidiControlChange, midiChannel(), MpeTimbreController, mpeTimbre() ), time, offset );
	}
}




void NotePlayHandle::setPanning( panning_t panning )
{
	Note::setPanning( panning );
}




int NotePlayHandle::midiKey() const
{
	return key() - m_origBaseNote + instrumentTrack()->baseNote();
}




SynthesisLoad* NotePlayHandle::synthesisLoad() noexcept
{
	return m_instrumentTrack != nullptr ? &m_instrumentTrack->synthesisLoad() : nullptr;
}




void NotePlayHandle::play( std::span<SampleFrame> buffer )
{
	if (m_muted)
	{
		return;
	}
	// Q050-074.1: the note's synthesis time, for its track's share of the period (two clock reads).
	const SynthesisLoad::Probe synthesis(synthesisLoad());

	// if the note offset falls over to next period, then don't start playback yet
	if( offset() >= Engine::audioEngine()->framesPerPeriod() )
	{
		setOffset( offset() - Engine::audioEngine()->framesPerPeriod() );
		return;
	}

	lock();

	// Don't play the note if it falls outside of the user defined key range
	// TODO: handle the range check by Microtuner, and if the key becomes "not mapped", save the current frequency
	// so that the note release can finish playing using a valid frequency instead of a 1 Hz placeholder
	if (key() < m_instrumentTrack->m_firstKeyModel.value() ||
		key() > m_instrumentTrack->m_lastKeyModel.value())
	{
		// Release the note in case it started playing before going out of range
		noteOff(0);
		// Exit if the note did not start playing before going out of range (i.e. there is no need to play release)
		if (m_totalFramesPlayed == 0)
		{
			unlock();
			return;
		}
	}

	// Q050-015: the keyswitch was pressed a period ago (or earlier): let it go at the start of this one.
	if( m_keyswitchDown && m_totalFramesPlayed > 0 )
	{
		m_keyswitchDown = false;
		m_instrumentTrack->releaseKeyswitch( m_articulation.keyswitch, midiChannel(), TimePos(), 0 );
	}

	// MPE (task #601, cluster 3192): the live expression published for this note's own channel is
	// applied HERE, by the render thread that owns the handle, so the pitch the frequency update
	// below reads, and the pressure/timbre MpeSynthExpression reads, are never written by the
	// thread that delivered the MIDI event. Applied before the note-on block, so the note starts
	// with the expression it has now instead of sending it twice.
	m_instrumentTrack->applyLiveMpeExpression( *this );

	/* It is possible for NotePlayHandle::noteOff to be called before NotePlayHandle::play,
	 * which results in a note-on message being sent without a subsequent note-off message.
	 * Therefore, we check here whether the note has already been released before sending
	 * the note-on message. */
	if( !m_released
		&& m_totalFramesPlayed == 0 && !m_hasMidiNote
		&& ( hasParent() || ! m_instrumentTrack->isArpeggioEnabled() ) )
	{
		m_hasMidiNote = true;

		const int baseVelocity = m_instrumentTrack->midiPort()->baseVelocity();

		// Q050-015: the note's articulation - program, controller, keyswitch - at the note's own offset, ahead of
		// its note-on: this is the period the (possibly delayed) note starts in, so they cannot get ahead of it.
		if( m_articulation.any() )
		{
			m_keyswitchDown = m_instrumentTrack->sendArticulationEvents( m_articulation, midiChannel(), key(), getVolume(),
				TimePos::fromFrames( offset(), Engine::framesPerTick() ), offset() );
		}

		// send MidiNoteOn event. Cluster 5200: a note that sends no pressure/CC74 of its own (no
		// captured scalar expression - a stream alone is sent after the note-on) takes back what an
		// earlier note's expression left on its channel, ahead of the note-on.
		m_instrumentTrack->processOutEventForNote(
			MidiEvent( MidiNoteOn, midiChannel(), midiKey(), midiVelocity( baseVelocity ) ),
			TimePos::fromFrames( offset(), Engine::framesPerTick() ),
			offset(), m_baseInstrumentNoteAccepted, !hasMpeExpression() );

		// MPE (task #649): the note's captured pressure and timbre follow its
		// note-on to the instrument, on the note's own channel, at the note's
		// own offset inside this period.
		sendMpeExpressionMidi( TimePos::fromFrames( offset(), Engine::framesPerTick() ), offset() );
	}

	if( m_frequencyNeedsUpdate || hasSlideGlide() )
	{
		updateFrequency();
	}

	// number of frames that can be played this period
	f_cnt_t framesThisPeriod = m_totalFramesPlayed == 0
		? Engine::audioEngine()->framesPerPeriod() - offset()
		: Engine::audioEngine()->framesPerPeriod();

	// Q050-016: the note's MPE expression event stream, if it carries one, at
	// each point's own offset inside this period. A note with no stream does
	// nothing here (the scalar path above is unchanged).
	scheduleMpeExpressionStream( framesThisPeriod );

	// check if we start release during this period
	if( m_released == false &&
		instrumentTrack()->isSustainPedalPressed() == false &&
		m_totalFramesPlayed + framesThisPeriod > m_frames )
	{
		noteOff( m_totalFramesPlayed == 0
			? ( m_frames + offset() ) // if we have noteon and noteoff during the same period, take offset in account for release frame
			: ( m_frames - m_totalFramesPlayed ) ); // otherwise, the offset is already negated and can be ignored
	}

	// under some circumstances we're called even if there's nothing to play
	// therefore do an additional check which fixes crash e.g. when
	// decreasing release of an instrument-track while the note is active
	if( framesLeft() > 0 )
	{
		// play note!
		m_instrumentTrack->playNote( this, buffer );
	}

	// new-p20-104: kept for what reads the note after it played (a rack zone's sample voice fades from here)
	m_releaseFrameThisPeriod = advanceReleaseFrame( framesThisPeriod );

	if( m_released && (!instrumentTrack()->isSustainPedalPressed() ||
		m_releaseStarted) )
	{
		m_releaseStarted = true;

		f_cnt_t todo = framesThisPeriod;

		// if this note is base-note for arpeggio, always set
		// m_releaseFramesToDo to bigger value than m_releaseFramesDone
		// because we do not allow NotePlayHandle::isFinished() to be true
		// until all sub-notes are completely played and no new ones
		// are inserted by arpAndChordsTabWidget::processNote()
		if( ! m_subNotes.isEmpty() )
		{
			m_releaseFramesToDo = m_releaseFramesDone + 2 * Engine::audioEngine()->framesPerPeriod();
		}
		// look whether we have frames left to be done before release
		if( m_framesBeforeRelease )
		{
			// yes, then look whether these samples can be played
			// within one audio-buffer
			if( m_framesBeforeRelease <= framesThisPeriod )
			{
				// yes, then we did less releaseFramesDone
				todo -= m_framesBeforeRelease;
				m_framesBeforeRelease = 0;
			}
			else
			{
				// no, then just decrease framesBeforeRelease
				// and wait for next loop... (we're not in
				// release-phase yet)
				todo = 0;
				m_framesBeforeRelease -= framesThisPeriod;
			}
		}
		// look whether we're in release-phase
		if( todo && m_releaseFramesDone < m_releaseFramesToDo )
		{
			// check whether we have to do more frames in current
			// loop than left in current loop
			if( m_releaseFramesToDo - m_releaseFramesDone >= todo )
			{
				// yes, then increase number of release-frames
				// done
				m_releaseFramesDone += todo;
			}
			else
			{
				// no, we did all in this loop!
				m_releaseFramesDone = m_releaseFramesToDo;
			}
		}
	}

	// update internal data
	m_totalFramesPlayed += framesThisPeriod;
	unlock();
}




f_cnt_t NotePlayHandle::framesLeft() const
{
	if( instrumentTrack()->isSustainPedalPressed() )
	{
		return 4 * Engine::audioEngine()->framesPerPeriod();
	}
	else if( m_released && actualReleaseFramesToDo() == 0 )
	{
		return m_framesBeforeRelease;
	}
	else if( m_released )
	{
		return m_framesBeforeRelease + m_releaseFramesToDo - m_releaseFramesDone;
	}
	return m_frames+actualReleaseFramesToDo()-m_totalFramesPlayed;
}




f_cnt_t NotePlayHandle::framesLeftForCurrentPeriod() const
{
	if( m_totalFramesPlayed == 0 )
	{
		return std::min(framesLeft(), Engine::audioEngine()->framesPerPeriod() - offset());
	}
	return std::min(framesLeft(), Engine::audioEngine()->framesPerPeriod());
}




f_cnt_t NotePlayHandle::advanceReleaseFrame( f_cnt_t framesThisPeriod )
{
	// m_framesBeforeRelease is compared with the frames the note plays this period although noteOff()'s frame is
	// period-relative (a note released in the period it started in is released at m_frames + offset, past
	// framesThisPeriod), so it cannot place the release: this counts the period-relative note-off down by whole
	// periods instead. While the sustain pedal holds the release the countdown waits, as play()'s does.
	const f_cnt_t periodFrames = Engine::audioEngine()->framesPerPeriod();
	// the note's first frame in its first period; a later period starts at 0
	const f_cnt_t periodStart = periodFrames > framesThisPeriod ? periodFrames - framesThisPeriod : 0;
	const bool releasing = m_released && ( !instrumentTrack()->isSustainPedalPressed() || m_releaseStarted );
	if( !releasing )
	{
		return periodFrames;
	}
	if( m_releaseCountdown >= periodFrames )
	{
		m_releaseCountdown -= periodFrames;
		return periodFrames;
	}
	// Once the release has begun the countdown is 0: every later period reports its start, so a fade never pauses.
	const f_cnt_t frame = std::max( m_releaseCountdown, periodStart );
	m_releaseCountdown = 0;
	return frame;
}




bool NotePlayHandle::isFromTrack( const Track * _track ) const
{
	return m_instrumentTrack == _track || m_patternTrack == _track;
}




void NotePlayHandle::noteOff( const f_cnt_t _s )
{
	if( m_released )
	{
		return;
	}
	m_released = true;

	// first note-off all sub-notes
	for( NotePlayHandle * n : m_subNotes )
	{
		n->lock();
		n->noteOff( _s );
		n->unlock();
	}

	// then set some variables indicating release-state
	m_framesBeforeRelease = _s;
	m_releaseCountdown = _s;
	m_releaseFramesToDo = std::max<f_cnt_t>(0, actualReleaseFramesToDo());

	if( m_keyswitchDown )
	{
		// The note ends inside the period it started in: the keyswitch goes with it.
		m_keyswitchDown = false;
		m_instrumentTrack->releaseKeyswitch( m_articulation.keyswitch, midiChannel(),
			TimePos::fromFrames( _s, Engine::framesPerTick() ), _s );
	}

	if( m_hasMidiNote )
	{
		m_hasMidiNote = false;

		// send MidiNoteOff event
		m_instrumentTrack->processOutEventForNote(
				MidiEvent( MidiNoteOff, midiChannel(), midiKey(),
					midiReleaseVelocity( m_instrumentTrack->midiPort()->baseVelocity() ) ),
				TimePos::fromFrames( _s, Engine::framesPerTick() ),
				_s, m_baseInstrumentNoteAccepted );
	}

	// inform attached components about MIDI finished (used for recording in Piano Roll)
	if (!instrumentTrack()->isSustainPedalPressed())
	{
		if( m_origin == Origin::MidiInput )
		{
			setLength( TimePos( static_cast<f_cnt_t>( totalFramesPlayed() / Engine::framesPerTick() ) ) );
			m_instrumentTrack->midiNoteOff( *this );
		}
	}
}




f_cnt_t NotePlayHandle::actualReleaseFramesToDo() const
{
	return m_instrumentTrack->m_soundShaping.releaseFrames();
}




void NotePlayHandle::setFrames( const f_cnt_t _frames )
{
	m_frames = _frames;
	if( m_frames == 0 )
	{
		m_frames = m_instrumentTrack->beatLen( this );
	}
	m_origFrames = m_frames;
}




float NotePlayHandle::volumeLevel( const f_cnt_t _frame )
{
	return m_instrumentTrack->m_soundShaping.volumeLevel( this, _frame );
}




void NotePlayHandle::mute()
{
	// mute all sub-notes
	for (const auto& subNote : m_subNotes)
	{
		subNote->mute();
	}
	m_muted = true;
}




int NotePlayHandle::index() const
{
	const PlayHandleList & playHandles = Engine::audioEngine()->playHandles();
	int idx = 0;
	for (const auto& playHandle : playHandles)
	{
		const auto nph = dynamic_cast<const NotePlayHandle*>(playHandle);
		if( nph == nullptr || nph->m_instrumentTrack != m_instrumentTrack || nph->isReleased() || nph->hasParent() )
		{
			continue;
		}
		if( nph == this )
		{
			return idx;
		}
		++idx;
	}
	return -1;
}





bool NotePlayHandle::operator==( const NotePlayHandle & _nph ) const
{
	return length() == _nph.length() &&
			pos() == _nph.pos() &&
			key() == _nph.key() &&
			getVolume() == _nph.getVolume() &&
			getPanning() == _nph.getPanning() &&
			m_instrumentTrack == _nph.m_instrumentTrack &&
			m_frames == _nph.m_frames &&
			offset() == _nph.offset() &&
			m_totalFramesPlayed == _nph.m_totalFramesPlayed &&
			m_released == _nph.m_released &&
			m_hasParent == _nph.m_hasParent &&
			m_origBaseNote == _nph.m_origBaseNote &&
			m_muted == _nph.m_muted &&
			m_midiChannel == _nph.m_midiChannel &&
			m_origin == _nph.m_origin;
}




bool NotePlayHandle::hasSlideGlide() const
{
	if( !slide() || m_slideSourceKey < 0 || m_frames <= 0 )
	{
		return false;
	}
	const Instrument* instrument = m_instrumentTrack->instrument();
	return instrument == nullptr || instrument->supportsSlideNotes();
}




float NotePlayHandle::slidePitchOffset( int fromKey, int toKey, float progress )
{
	return ( fromKey - toKey ) * ( 1.f - std::clamp( progress, 0.f, 1.f ) );
}




void NotePlayHandle::updateFrequency()
{
	// The mark is spent before the inputs are read, so a mark that lands while this update runs is kept
	// for the next period instead of being cleared together with an update that did not see it.
	m_frequencyNeedsUpdate = false;

	int masterPitch =m_instrumentTrack->m_useMasterPitchModel.value() ? Engine::getSong()->masterPitch() : 0;
	int baseNote = m_instrumentTrack->baseNoteModel()->value();
	float detune = m_baseDetuning->value();
	float instrumentPitch = m_instrumentTrack->pitchModel()->value();

	// Slide (portamento) glide, SPEC-slide-notes D-2/D-4(b): the glide is a
	// pitch offset that composes with detuning - detuning automation remains
	// an offset on top of the gliding base pitch.
	float slideOffset = 0.f;
	if( hasSlideGlide() )
	{
		const float progress = std::clamp( static_cast<float>( m_totalFramesPlayed ) / m_frames, 0.f, 1.f );
		slideOffset = slidePitchOffset( m_slideSourceKey, key(), progress );
	}

	// The session-wide table (board card #712) wins when it is ACTIVE: one
	// table, every instrument, read HERE at render - SessionTuning's retune
	// walk marked this handle after the flip, so a change retunes even notes
	// that are already sounding while the transport plays. Inactive (the
	// default) means the branches below run exactly as they did before #712.
	SessionTuning* const sessionTuning = SessionTuning::instance();
	if (sessionTuning->isActive())
	{
		const auto transposedKey = key() + masterPitch;
		const auto frequency = sessionTuning->noteToFreq(transposedKey);
		if (frequency > 0.f)
		{
			m_frequency = frequency * std::exp2((detune + slideOffset + instrumentPitch / 100) / 12.f);
			m_unpitchedFrequency = frequency * std::exp2((detune + slideOffset) / 12.f);
		}
		else
		{
			// The keymap does not map the key: silence, the Microtuner's own
			// contract for an unmapped key.
			m_frequency = m_unpitchedFrequency = 0;
		}
	}
	else if (m_instrumentTrack->m_microtuner.enabled())
	{
		// custom key mapping and scale: get frequency from the microtuner
		const auto transposedKey = key() + masterPitch;

		if (m_instrumentTrack->isKeyMapped(transposedKey))
		{
			const auto frequency = m_instrumentTrack->m_microtuner.keyToFreq(transposedKey, baseNote);
			m_frequency = frequency * std::exp2((detune + slideOffset + instrumentPitch / 100) / 12.f);
			m_unpitchedFrequency = frequency * std::exp2((detune + slideOffset) / 12.f);
		}
		else
		{
			m_frequency = m_unpitchedFrequency = 0;
		}
	}
	else
	{
		// default key mapping and 12-TET frequency computation with default 440 Hz base note frequency
		const float pitch = (key() + slideOffset - baseNote + masterPitch + detune) / 12.0f;
		m_frequency = DefaultBaseFreq * std::exp2(pitch + instrumentPitch / (100 * 12.0f));
		m_unpitchedFrequency = DefaultBaseFreq * std::exp2(pitch);
	}

	// MPE per-note pitch (task #601) and its event stream (Q050-016). The
	// note's own bend offset at the current play position, applied as a
	// frequency ratio like the per-note detuning above, but *not* folded into
	// m_unpitchedFrequency - that one is documented as pitch-wheel-free.
	// Nothing runs when the note carries no expression (every note of every
	// project saved before this feature), so such a render stays bit-identical.
	const int bendCents = effectiveMpePitchCents();
	if (bendCents != 0)
	{
		m_frequency *= mpePitchRatio(bendCents);
	}

	for (auto it : m_subNotes)
	{
		it->updateFrequency();
	}
}



void NotePlayHandle::processTimePos(const TimePos& time, float pitchValue, bool isRecording)
{
	if (!detuning() || time < songGlobalParentOffset() + pos()) { return; }

	if (isRecording && m_origin == Origin::MidiInput)
	{
		detuning()->automationClip()->recordValue(time - songGlobalParentOffset() - pos(), pitchValue / 100);
	}
	else
	{
		const float v = detuning()->automationClip()->valueAt(time - songGlobalParentOffset() - pos());
		if (!approximatelyEqual(v, m_baseDetuning->value()))
		{
			m_baseDetuning->setValue(v);
			updateFrequency();
		}
	}
}




void NotePlayHandle::resize( const bpm_t _new_tempo )
{
	if (origin() == Origin::MidiInput ||
		(origin() == Origin::NoteStacking && m_parent->origin() == Origin::MidiInput))
	{
		// Don't resize notes from MIDI input - they should continue to play
		// until the key is released, and their large duration can cause
		// overflows in this method.
		return;
	}

	double completed = m_totalFramesPlayed / (double) m_frames;
	double new_frames = m_origFrames * m_origTempo / (double) _new_tempo;
	m_frames = (f_cnt_t)new_frames;
	m_totalFramesPlayed = (f_cnt_t)( completed * new_frames );

	for (const auto& subNote : m_subNotes)
	{
		subNote->resize(_new_tempo);
	}
}


NotePlayHandle ** NotePlayHandleManager::s_available;
QReadWriteLock NotePlayHandleManager::s_mutex;
std::atomic_int NotePlayHandleManager::s_availableIndex;
int NotePlayHandleManager::s_size;
std::atomic<std::uint64_t> NotePlayHandle::s_generationCounter{0};


void NotePlayHandleManager::init()
{
	// Created here on the control thread so the first note does not allocate it on the render thread.
	SessionTuning::instance();

	s_available = new NotePlayHandle*[INITIAL_NPH_CACHE];

	auto n = static_cast<NotePlayHandle *>(std::malloc(sizeof(NotePlayHandle) * INITIAL_NPH_CACHE));

	for( int i=0; i < INITIAL_NPH_CACHE; ++i )
	{
		s_available[ i ] = n;
		++n;
	}
	s_availableIndex = INITIAL_NPH_CACHE - 1;
	s_size = INITIAL_NPH_CACHE;

	// Pinned when the engine starts (RealtimeMemory.h). extend() can run on the render thread, so it adds nothing.
	realtimememory::addRegion(s_available[0], sizeof(NotePlayHandle) * INITIAL_NPH_CACHE);
	realtimememory::addRegion(s_available, sizeof(NotePlayHandle*) * INITIAL_NPH_CACHE);
}


NotePlayHandle * NotePlayHandleManager::acquire( InstrumentTrack* instrumentTrack,
				const f_cnt_t offset,
				const f_cnt_t frames,
				const Note& noteToPlay,
				NotePlayHandle* parent,
				int midiEventChannel,
				NotePlayHandle::Origin origin )
{
	// TODO: use some lockless data structures
	s_mutex.lockForWrite();
	if (s_availableIndex < 0) { extend(NPH_CACHE_INCREMENT); }
	NotePlayHandle * nph = s_available[s_availableIndex--];
	s_mutex.unlock();

	new( (void*)nph ) NotePlayHandle( instrumentTrack, offset, frames, noteToPlay, parent, midiEventChannel, origin );
	return nph;
}


void NotePlayHandleManager::release( NotePlayHandle * nph )
{
	nph->NotePlayHandle::~NotePlayHandle();
	s_mutex.lockForRead();
	s_available[++s_availableIndex] = nph;
	s_mutex.unlock();
}


void NotePlayHandleManager::extend( int c )
{
	s_size += c;
	auto tmp = new NotePlayHandle*[s_size];
	delete[] s_available;
	s_available = tmp;

	auto n = static_cast<NotePlayHandle *>(std::malloc(sizeof(NotePlayHandle) * c));

	for( int i=0; i < c; ++i )
	{
		s_available[++s_availableIndex] = n;
		++n;
	}
}

void NotePlayHandleManager::free()
{
	delete[] s_available;
}


} // namespace lmms
