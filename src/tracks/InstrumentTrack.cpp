/*
 * InstrumentTrack.cpp - implementation of InstrumentTrack class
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
#include "InstrumentTrack.h"
#include "TakeLane.h"

#include "AudioEngine.h"
#include "AutomationClip.h"
#include "ConfigManager.h"
#include "ControllerConnection.h"
#include "DataFile.h"
#include "DummyInstrument.h"
#include "Mixer.h"
#include "InstrumentTrackView.h"
#include "Instrument.h"
#include "Keymap.h"
#include "LegacyVst2Conversion.h"
#include "MidiClient.h"
#include "MidiClip.h"
#include "MidiPlayback.h"
#include "MixHelpers.h"
#include "MpeSynthExpression.h"
#include "NoteRandom.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "PluginInstantiationFailure.h"
#include "Pitch.h"
#include "Song.h"
#include "MissingDevices.h"
#include "PluginVendors.h"

namespace lmms
{


InstrumentTrack::InstrumentTrack(TrackContainer* tc) :
	Track(Track::Type::Instrument, tc),
	MidiEventProcessor(),
	m_midiPort(tr("unnamed_track"), Engine::audioEngine()->midiClient(), this, this),
	m_notes(),
	m_sustainPedalPressed(false),
	m_silentBuffersProcessed(false),
	m_previewMode(false),
	m_baseNoteModel(0, 0, NumKeys - 1, this, tr("Base note")),
	m_firstKeyModel(0, 0, NumKeys - 1, this, tr("First note")),
	m_lastKeyModel(0, 0, NumKeys - 1, this, tr("Last note")),
	m_hasAutoMidiDev(false),
	m_volumeModel(DefaultVolume, MinVolume, MaxVolume, 0.1f, this, tr("Volume")),
	m_panningModel(DefaultPanning, PanningLeft, PanningRight, 0.1f, this, tr("Panning")),
	m_audioBusHandle(tr("unnamed_track"), true, &m_volumeModel, &m_panningModel, &m_mutedModel),
	m_pitchModel(0, MinPitchDefault, MaxPitchDefault, 1, this, tr("Pitch")),
	m_pitchRangeModel(1, 1, 60, this, tr("Pitch range")),
	m_mixerChannelModel(0, 0, 0, this, tr("Mixer channel")),
	m_useMasterPitchModel(true, this, tr("Master pitch")),
	m_instrument(nullptr),
	m_soundShaping(this),
	m_arpeggio(this),
	m_noteStacking(this),
	m_piano(this),
	m_microtuner()
{
	m_pitchModel.setCenterValue( 0 );
	m_pitchModel.setStrictStepSize(true);
	m_panningModel.setCenterValue( DefaultPanning );
	m_baseNoteModel.setInitValue( DefaultKey );
	m_firstKeyModel.setInitValue(0);
	m_lastKeyModel.setInitValue(NumKeys - 1);

	m_mixerChannelModel.setRange( 0, Engine::mixer()->numChannels()-1, 1);

	for( int i = 0; i < NumKeys; ++i )
	{
		for( auto& channelNotes : m_notes )
		{
			channelNotes[i] = nullptr;
		}
		m_runningMidiNotes[i].store(0, std::memory_order_relaxed);
	}


	// Initialize the m_midiCCEnabled variable, but it's actually going to be connected
	// to a LedButton
	m_midiCCEnable = std::make_unique<BoolModel>(false, nullptr, tr("Enable/Disable MIDI CC"));

	// Initialize the MIDI CC controller models and connect them to the method that processes
	// the midi cc events
	for (int i = 0; i < MidiControllerCount; ++i)
	{
		m_midiCCModel[i] = std::make_unique<FloatModel>(0.0f, 0.0f, 127.0f, 1.0f,
			nullptr, tr("CC Controller %1").arg(i));

		connect(m_midiCCModel[i].get(), &FloatModel::dataChanged,
			this, [this, i]{ processCCEvent(i); }, Qt::DirectConnection);
	}

	setName( tr( "Default preset" ) );

	connect(&m_baseNoteModel, SIGNAL(dataChanged()), this, SLOT(updateBaseNote()), Qt::DirectConnection);
	connect(&m_pitchModel, SIGNAL(dataChanged()), this, SLOT(updatePitch()), Qt::DirectConnection);
	connect(&m_pitchRangeModel, SIGNAL(dataChanged()), this, SLOT(updatePitchRange()), Qt::DirectConnection);
	connect(&m_mixerChannelModel, SIGNAL(dataChanged()), this, SLOT(updateMixerChannel()), Qt::DirectConnection);

	// Cluster new-p16-89: play() collects the clips of a pass. Reserve that storage on the control
	// thread as the track's clip list grows, so the audio thread never grows it.
	connect(this, &Track::clipAdded, this, [this](Clip*) {
		if (getClips().size() > m_playClips.capacity()) { m_playClips.reserve(getClips().size()); }
	});

	autoAssignMidiDevice(true);
}



bool InstrumentTrack::keyRangeImport() const
{
	return m_microtuner.enabled() && m_microtuner.keyRangeImport();
}


/** \brief Check if there is a valid mapping for the given key and it is within defined of range.
 */
bool InstrumentTrack::isKeyMapped(int key) const
{
	if (key < firstKey() || key > lastKey()) {return false;}
	if (!m_microtuner.enabled()) {return true;}

	Song *song = Engine::getSong();
	if (!song) {return false;}

	return song->getKeymap(m_microtuner.currentKeymap())->getDegree(key) != -1;
}


/** \brief Return first mapped key, based on currently selected keymap or user selection.
 *	\return Number ranging from 0 to NumKeys -1
 */
int InstrumentTrack::firstKey() const
{
	if (keyRangeImport())
	{
		return Engine::getSong()->getKeymap(m_microtuner.currentKeymap())->getFirstKey();
	}
	else
	{
		return m_firstKeyModel.value();
	}
}


/** \brief Return last mapped key, based on currently selected keymap or user selection.
 *	\return Number ranging from 0 to NumKeys -1
 */
int InstrumentTrack::lastKey() const
{
	if (keyRangeImport())
	{
		return Engine::getSong()->getKeymap(m_microtuner.currentKeymap())->getLastKey();
	}
	else
	{
		return m_lastKeyModel.value();
	}
}


/** \brief Return base key number, based on currently selected keymap or user selection.
 *	\return Number ranging from 0 to NumKeys -1
 */
int InstrumentTrack::baseNote() const
{
	int mp = m_useMasterPitchModel.value() ? Engine::getSong()->masterPitch() : 0;

	if (keyRangeImport())
	{
		return Engine::getSong()->getKeymap(m_microtuner.currentKeymap())->getBaseKey() - mp;
	}
	else
	{
		return m_baseNoteModel.value() - mp;
	}
}


/** \brief Return frequency assigned to the base key, based on currently selected keymap.
 *	\return Frequency in Hz
 */
float InstrumentTrack::baseFreq() const
{
	if (m_microtuner.enabled())
	{
		return Engine::getSong()->getKeymap(m_microtuner.currentKeymap())->getBaseFreq();
	}
	else
	{
		return DefaultBaseFreq;
	}
}



InstrumentTrack::~InstrumentTrack()
{
	// De-assign midi device
	if (s_autoAssignedTrack == this)
	{
		if (m_hasAutoMidiDev)
		{
			autoAssignMidiDevice(false);
		}
		s_autoAssignedTrack = nullptr;
	}

	// kill all running notes and the iph
	silenceAllNotes( true );
	// Q050-013: and the launcher-cell renderer an audio cell on this column gave the track
	Engine::audioEngine()->requestChangeInModel();
	Engine::audioEngine()->removePlayHandlesOfTypes( this, PlayHandle::Type::SessionCellHandle );
	Engine::audioEngine()->doneChangeInModel();

	// now we're save deleting the instrument
	destroyInstrument();
}


/*! cluster 5186 (new-p12-159): the ONE place this track's instrument is destroyed.
 *
 *  The per-voice modulation target that points at the instrument is closed BEFORE the instrument's
 *  own teardown starts. The audio thread's block calls the instrument under a pin on that target,
 *  and the pin keeps the TARGET alive - not the instrument: a target that outlives the instrument
 *  is a call into a half-destroyed object. Closing the target here (the notification retires the
 *  slot and waits for the in-flight write to drain) means that from the first line of the
 *  instrument's destructor onwards the block skips the entry.
 *
 *  The notification cannot come from Instrument's own destructor: a base destructor runs AFTER the
 *  derived one, so by then the derived teardown has already begun. The owner knows when the
 *  teardown starts, so the owner notifies. */
void InstrumentTrack::destroyInstrument()
{
	if (m_instrument == nullptr) { return; }
	emit m_instrument->aboutToBeDestroyed();
	delete m_instrument;
	m_instrument = nullptr;
}




void InstrumentTrack::processAudioBuffer( SampleFrame* buf, const f_cnt_t frames, NotePlayHandle* n )
{
	// we must not play the sound if this InstrumentTrack is muted...
	if( isMuted() || ( Engine::getSong()->playMode() != Song::PlayMode::MidiClip &&
				n && n->isPatternTrackMuted() ) || ! m_instrument )
	{
		return;
	}

	// Test for silent input data if instrument provides a single stream only (i.e. driven by InstrumentPlayHandle)
	// We could do that in all other cases as well but the overhead for silence test is bigger than
	// what we potentially save. While playing a note, a NotePlayHandle-driven instrument will produce sound in
	// 99 of 100 cases so that test would be a waste of time.
	if (m_instrument->isSingleStreamed() && MixHelpers::isSilent(buf, frames))
	{
		// at least pass one silent buffer to allow
		if( m_silentBuffersProcessed )
		{
			// skip further processing
			return;
		}
		m_silentBuffersProcessed = true;
	}
	else
	{
		m_silentBuffersProcessed = false;
	}

	// get volume knob data
	static const float DefaultVolumeRatio = 1.0f / DefaultVolume;
	/*ValueBuffer * volBuf = m_volumeModel.valueBuffer();
	float v_scale = volBuf
		? 1.0f
		: getVolume() * DefaultVolumeRatio;*/

	// instruments using instrument-play-handles will call this method
	// without any knowledge about notes, so they pass NULL for n, which
	// is no problem for us since we just bypass the envelopes+LFOs
	if (!m_instrument->isSingleStreamed() && n != nullptr)
	{
		const f_cnt_t offset = n->noteOffset();
		m_soundShaping.processAudioBuffer( buf + offset, frames - offset, n );
		// Q050-311: the note's MPE pressure and timbre, heard on the built-in
		// synthesisers (which never see MIDI). A note without expression is not touched.
		if( !m_instrument->appliesMpeExpressionItself() )
		{
			MpeSynthExpression::applyToNote( *n, buf + offset, frames - offset );
		}
		const float vol = ( (float) n->getVolume() * DefaultVolumeRatio );
		const panning_t pan = std::clamp(n->getPanning(), PanningLeft, PanningRight);
		StereoVolumeVector vv = panningToVolumeVector( pan, vol );
		for( f_cnt_t f = offset; f < frames; ++f )
		{
			for( int c = 0; c < 2; ++c )
			{
				buf[f][c] *= vv.vol[c];
			}
		}
	}
}




MidiEvent InstrumentTrack::applyMasterKey( const MidiEvent& event )
{
	MidiEvent copy( event );
	switch( event.type() )
	{
		case MidiNoteOn:
		case MidiNoteOff:
		case MidiKeyPressure:
			copy.setKey( masterKey( event.key() ) );
			break;
		default:
			break;
	}
	return copy;
}




void InstrumentTrack::processCCEvent(int controller)
{
	// Does nothing if the LED is disabled
	if (!m_midiCCEnable->value()) { return; }

	auto channel = static_cast<uint8_t>(midiPort()->realOutputChannel());
	auto cc = static_cast<uint16_t>(controller);
	auto value = static_cast<uint16_t>(m_midiCCModel[controller]->value());

	// Process the MIDI CC event as an input event but with source set to Internal
	// so we can know LMMS generated the event, not a controller, and can process it during
	// the project export
	processInEvent(MidiEvent(MidiControlChange, channel, cc, value, nullptr, MidiEvent::Source::Internal));
}




bool InstrumentTrack::trackMpeInputEvent( const MidiEvent& event )
{
	if( !MpeExpression::isEnabled() )
	{
		return false;
	}
	// Cluster 2268: MPE capture is the controller's own stream. An internal event is this
	// track's MIDI CC rack (processCCEvent), sent on the port's output channel exactly so the
	// instrument - and the project export - receive it; taking its CC74 as the note's timbre
	// swallowed the knob whenever that channel was a member channel. The live-input transform
	// draws the same line (handleInputTransform).
	if( event.source() != MidiEvent::Source::External )
	{
		return false;
	}

	switch( event.type() )
	{
		case MidiNoteOn:
			// A note-on with velocity 0 is a note-off (MidiClientRaw parses it
			// that way and the switch below falls through for the same reason).
			if( event.velocity() > 0 )
			{
				m_mpeExpression.noteOn( event.channel(), event.key() );
			}
			else
			{
				m_mpeExpression.noteOff( event.channel(), event.key() );
			}
			// Cluster new-p9-298: republish the channel's current expression
			// on its note transitions. After the last note on a channel
			// ends, MpeExpression is neutral again; republishing that here
			// (one atomic store, as below) stops the render thread from
			// resurrecting the previous note's expression onto the next
			// note's first period via a stale m_mpeLive word. On a note-on
			// it also keeps the published word equal to the birth stamp
			// processInEvent is about to apply. Publishing the unchanged
			// current value while other notes are held is a no-op there.
			if( m_mpeExpression.isMemberChannel( event.channel() ) )
			{
				publishLiveMpeExpression( event.channel() );
			}
			return false;

		case MidiNoteOff:
			// 0.5.0 Q050-039: the note-off's velocity is release velocity; processInEvent's
			// MidiNoteOff branch stores it on the note it resolves under the engine guard
			// (captureReleaseVelocity), so this path touches no note handle.
			m_mpeExpression.noteOff( event.channel(), event.key() );
			if( m_mpeExpression.isMemberChannel( event.channel() ) )
			{
				publishLiveMpeExpression( event.channel() );
			}
			return false;

		default:
			break;
	}

	if( !m_mpeExpression.handleExpressionEvent( event ) )
	{
		return false;
	}

	// Cluster 3192: published for the render thread, not written onto the note handles here.
	publishLiveMpeExpression( event.channel() );
	return true;
}




int InstrumentTrack::captureReleaseVelocity( const MidiEvent& event )
{
	if( event.type() != MidiNoteOff )
	{
		return -1;
	}
	// Velocity 0 is what a controller (MPE or standard MIDI alike) sends when
	// it has no release velocity to report, so the note keeps its "unset"
	// release and playback sends velocity 0 exactly as it did before this
	// capture existed. A positive velocity is captured whatever the MPE
	// mode or channel: the caller still checks the note it lands on is the
	// note started on this event's channel (releaseLiveNote).
	const int velocity = event.velocity();
	if( velocity <= 0 )
	{
		return -1;
	}

	// The velocity is on the note's own volume scale (0..200, 100 = default) through the
	// conversion that is the exact inverse of the playback emission (Note::midiReleaseVelocity),
	// so the velocity the note-off carried is the velocity playback sends (Q050-039).
	return Note::releaseVelocityFromMidi( velocity, midiPort()->baseVelocity() );
}




void InstrumentTrack::publishLiveMpeExpression( int channel )
{
	if( channel < 0 || channel >= MpeExpression::ChannelCount )
	{
		return;
	}
	const MpeNoteExpression expression = m_mpeExpression.current( channel );
	// One word: a period that loads it sees all three axes of the same capture, never one axis of
	// this message beside one of the next. The top bit says "published", so the value-initialised
	// zero keeps meaning "this channel has published nothing" and no note is touched before it
	// does.
	const std::uint32_t packed = MpeLivePublished
		| ( ( static_cast<std::uint32_t>( expression.pitchCents + MpeNoteExpression::MaxPitchCents )
			& 0x3FFFu ) << 14 )
		| ( ( static_cast<std::uint32_t>( expression.pressure ) & 0x7Fu ) << 7 )
		| ( static_cast<std::uint32_t>( expression.timbre ) & 0x7Fu );
	m_mpeLive[channel].store( packed, std::memory_order_release );
}




void InstrumentTrack::applyLiveMpeExpression( NotePlayHandle& note )
{
	// Only a note this track's MIDI INPUT started carries a live channel expression: a clip
	// note's expression comes from the clip (a saved project) and is never overwritten here.
	if( !MpeExpression::isEnabled() || note.origin() != NotePlayHandle::Origin::MidiInput )
	{
		return;
	}
	const int channel = note.midiChannel();
	if( channel < 0 || channel >= MpeExpression::ChannelCount )
	{
		return;
	}
	if( note.isReleased() )
	{
		// A released note keeps the expression it had at its note-off, through its release
		// tail: the input path only ever updated notes still held on their key.
		return;
	}

	const std::uint32_t packed = m_mpeLive[channel].load( std::memory_order_acquire );
	MpeNoteExpression wanted;
	if( ( packed & MpeLivePublished ) != 0 )
	{
		wanted.pitchCents = static_cast<int>( ( packed >> 14 ) & 0x3FFFu )
			- MpeNoteExpression::MaxPitchCents;
		wanted.pressure = static_cast<int>( ( packed >> 7 ) & 0x7Fu );
		wanted.timbre = static_cast<int>( packed & 0x7Fu );
	}

	const MpeNoteExpression before = note.mpeExpression();
	if( before.pitchCents == wanted.pitchCents && before.pressure == wanted.pressure
		&& before.timbre == wanted.timbre )
	{
		// Nothing published since this note last took the channel's expression: no write, no
		// frequency recomputation and no MIDI event - a bend-only gesture sends nothing extra.
		return;
	}

	note.setMpeExpression( wanted );
	note.setFrequencyUpdate();
	if( before.pressure != wanted.pressure || before.timbre != wanted.timbre )
	{
		// Render thread: the same thread and the same processOutEvent path the note's own note-on
		// and note-off messages to the instrument already take (NotePlayHandle::play/noteOff).
		note.sendMpeExpressionMidi();
	}
}





void InstrumentTrack::releaseLiveNote( const MidiEvent& event, f_cnt_t offset )
{
	// Cluster 3192: a note-off for a key this track is not holding has nothing to resolve, so it
	// must not take the engine's model lock. JACK dispatches MIDI from its audio callback before
	// the render owner is entered (src/core/audio/AudioJack.cpp:442 vs :476), so a guard taken
	// here waits on the control threads; a note-on this track dropped - monitoring Off, a key
	// outside firstKey()..lastKey() - leaves exactly that empty slot. playingNote() bounds-checks
	// the key, and only this thread ever fills a slot.
	if( liveNote( event.channel(), event.key() ) == nullptr )
	{
		return;
	}
	// Cluster 3192: the note is resolved UNDER the engine guard. The render thread retires a
	// finished handle while it holds the model lock (and the handle's destructor clears this
	// slot), so a pointer read before the guard could be dangling by the time it is used; read
	// after it, the slot is either a live note or null. Note-on, and note-off for a held key,
	// already reach the engine through this guard, so no new wait is added for the callers that
	// deliver MIDI from an audio callback.
	const int releaseVelocity = captureReleaseVelocity( event );
	Engine::audioEngine()->requestChangeInModel();
	NotePlayHandle* const note = liveNote( event.channel(), event.key() );
	if( note != nullptr )
	{
		// do actual note off and remove internal reference to NotePlayHandle (which itself will
		// be deleted later automatically)
		if( releaseVelocity >= 0 && note->midiChannel() == event.channel() )
		{
			// 0.5.0 Q050-039: not another channel's note holding this key
			note->setReleaseVelocity( releaseVelocity );
		}
		note->noteOff( offset );
		if( isSustainPedalPressed() && note->origin() == NotePlayHandle::Origin::MidiInput )
		{
			m_sustainedNotes << note;
		}
		forgetLiveNote( note );
	}
	Engine::audioEngine()->doneChangeInModel();
}




void InstrumentTrack::processInEvent( const MidiEvent& event, const TimePos& time, f_cnt_t offset )
{
	if (Engine::getSong()->isExporting() && event.source() == MidiEvent::Source::External)
	{
		return;
	}
	// 0.5.0 L07 (ED-145): live input through the track's MIDI input transform.
	if (handleInputTransform(event, time, offset)) { return; }
	// Q050-054.1: an armed track records what is played while transport.record runs - before the
	// monitoring gate, so a track that is not heard still records. Lock- and allocation-free.
	if (event.source() == MidiEvent::Source::External) { m_midiTakeCapture.capture(event); }
	// R2.1: monitoring Off keeps live notes out of the instrument. Only the NOTE-ON is
	// dropped - a note-off still reaches a note that sounded before the mode changed.
	if (event.type() == MidiNoteOn && event.source() == MidiEvent::Source::External
		&& monitorMode() == MonitorMode::Off)
	{
		return;
	}

	// MPE per-note expression (task #601). Off unless MpeExpression::isEnabled();
	// when it is on, a bend / channel pressure / CC74 arriving on the note's own
	// member channel is the note's expression, so it is consumed here and never
	// reaches the channel-wide handlers below (which would bend every note of
	// the instrument at once).
	if (trackMpeInputEvent(event))
	{
		// MPE expression is consumed before the ordinary layer-forwarding
		// path, so pass it to the live layer notes before returning.
		m_layers.forwardInEvent(event, time, offset);
		return;
	}

	// 0.5.0 MX-112: a live note (and its note-off) reaches the layers whose zones claim it.
	m_layers.forwardInEvent(event, time, offset);

	bool eventHandled = false;

	switch( event.type() )
	{
		// we don't send MidiNoteOn, MidiNoteOff and MidiKeyPressure
		// events to instrument as NotePlayHandle will send them on its
		// own
		case MidiNoteOn:
			if( event.velocity() > 0 )
			{
				// play a note only if it is not already playing and if it is within configured bounds
				if (liveNote(event.channel(), event.key()) == nullptr && event.key() >= firstKey() && event.key() <= lastKey())
				{
					NotePlayHandle* nph =
						NotePlayHandleManager::acquire(
								this, offset,
								std::numeric_limits<f_cnt_t>::max() / 2,
								Note(TimePos(), Engine::getSong()->getPlayPos(Engine::getSong()->playMode()),
										event.key(), event.volume(midiPort()->baseVelocity())),
								nullptr, event.channel(),
								NotePlayHandle::Origin::MidiInput);
					m_notes[liveRow(event.channel())][event.key()] = nph;
					// MPE (task #601): the note is born with whatever
					// expression its own channel already holds; later bend /
					// pressure / CC74 on that channel update it in place.
					// setFrequencyUpdate() because the handle computed its
					// frequency before we could stamp this on it.
					if( MpeExpression::isEnabled() && m_mpeExpression.isMemberChannel( event.channel() ) )
					{
						nph->setMpeExpression( m_mpeExpression.current( event.channel() ) );
						nph->setFrequencyUpdate();
					}
					if( ! Engine::audioEngine()->addPlayHandle( nph ) )
					{
						// the handle may already be gone: clear the slot it was put in, by row
						m_notes[liveRow(event.channel())][event.key()] = nullptr;
					}
				}
				eventHandled = true;
				break;
			}

		case MidiNoteOff:
			releaseLiveNote( event, offset );
			eventHandled = true;
			break;

		case MidiKeyPressure:
			if( NotePlayHandle* const held = liveNote( event.channel(), event.key() ) )
			{
				// setVolume() calls processOutEvent() with MidiKeyPressure so the
				// attached instrument will receive the event as well
				held->setVolume( event.volume( midiPort()->baseVelocity() ) );
			}
			eventHandled = true;
			break;

		case MidiPitchBend:
			// updatePitch() is connected to m_pitchModel::dataChanged() which will send out
			// MidiPitchBend events
			m_pitchModel.setValue( m_pitchModel.minValue() + event.pitchBend() * m_pitchModel.range() / MidiMaxPitchBend );
			break;

		case MidiControlChange:
			if( event.controllerNumber() == MidiControllerSustain )
			{
				if( event.controllerValue() > MidiMaxControllerValue/2 )
				{
					m_sustainPedalPressed = true;
				}
				else if (isSustainPedalPressed())
				{
					for (NotePlayHandle* nph : m_sustainedNotes)
					{
						if (nph && nph->isReleased())
						{
							if( nph->origin() ==
								NotePlayHandle::Origin::MidiInput)
							{
								nph->setLength(
									TimePos( static_cast<f_cnt_t>(
									nph->totalFramesPlayed() /
									Engine::framesPerTick() ) ) );
								midiNoteOff( *nph );
							}
						}
					}
					m_sustainedNotes.clear();
					m_sustainPedalPressed = false;
				}
			}
			if( event.controllerNumber() == MidiControllerAllSoundOff ||
				event.controllerNumber() == MidiControllerAllNotesOff ||
				event.controllerNumber() == MidiControllerOmniOn ||
				event.controllerNumber() == MidiControllerOmniOff ||
				event.controllerNumber() == MidiControllerMonoOn ||
				event.controllerNumber() == MidiControllerPolyOn )
			{
				silenceAllNotes();
			}
			break;

		case MidiMetaEvent:
			// handle special cases such as note panning
			switch( event.metaEvent() )
			{
				case MidiNotePanning:
					if( NotePlayHandle* const held = liveNote( event.channel(), event.key() ) )
					{
						eventHandled = true;
						held->setPanning( event.panning() );
					}
					break;
				default:
					qWarning( "InstrumentTrack: unhandled MIDI meta event: %i", event.metaEvent() );
					break;
			}
			break;

		default:
			break;
	}

	// If the event wasn't handled, check if there's a loaded instrument and if so send the
	// event to it. If it returns false means the instrument didn't handle the event, so we trigger a warning.
	if (eventHandled == false && !forwardLiveEventToInstrument(event, time, offset))
	{
		qWarning("InstrumentTrack: unhandled MIDI event %d", event.type());
	}

}




int InstrumentTrack::mpeOwnerAxis( const MidiEvent& event ) noexcept
{
	if( event.type() == MidiChannelPressure ) { return 0; }
	if( event.type() == MidiControlChange && event.controllerNumber() == MpeTimbreController ) { return 1; }
	return -1;
}




int InstrumentTrack::mpeAxisValue( const MidiEvent& event, int axis ) noexcept
{
	return axis == 0 ? event.channelPressure() : event.controllerValue();
}




InstrumentTrack::MpeAxisOwner InstrumentTrack::mpeOwnerAfter( const MidiEvent& event, int axis, MpeOutRole role ) noexcept
{
	if( role != MpeOutRole::NoteExpression ) { return MpeAxisOwner::Other; }
	return mpeAxisValue( event, axis ) == 0 ? MpeAxisOwner::Neutral : MpeAxisOwner::NoteExpression;
}




void InstrumentTrack::markMpeOwners( MpeOwnerTable& owners, std::uint16_t channelMask, int axis, MpeAxisOwner owner ) noexcept
{
	for( int channel = 0; channel < 16; ++channel )
	{
		if( ( ( channelMask >> channel ) & 1u ) == 0 ) { continue; }
		owners[channel][axis].store( static_cast<std::uint8_t>( owner ), std::memory_order_relaxed );
	}
}




void InstrumentTrack::noteMpeChannelWrite( const MidiEvent& event, MpeOutRole role, std::uint16_t instrumentMask ) noexcept
{
	const int axis = mpeOwnerAxis( event );
	if( axis < 0 ) { return; }

	const MpeAxisOwner owner = mpeOwnerAfter( event, axis, role );
	markMpeOwners( m_mpeInstrumentOwner, instrumentMask, axis, owner );
	// The MIDI port filters by output channel but never remaps: it saw the event on event.channel().
	markMpeOwners( m_mpePortOwner, static_cast<std::uint16_t>( 1u << ( event.channel() & 0x0f ) ), axis, owner );
}




bool InstrumentTrack::forwardLiveEventToInstrument( const MidiEvent& event, const TimePos& time, f_cnt_t offset )
{
	if( instrument() == nullptr ) { return false; }

	// A live pressure/CC74 is the receiver's state from here on, not the engine's leftover: say so
	// BEFORE it is handed over, so an expressionless note-on that follows keeps it.
	const int axis = mpeOwnerAxis( event );
	if( axis >= 0 )
	{
		markMpeOwners( m_mpeInstrumentOwner, static_cast<std::uint16_t>( 1u << ( event.channel() & 0x0f ) ),
			axis, MpeAxisOwner::Other );
	}
	return instrument()->handleMidiEvent( event, time, offset );
}




bool InstrumentTrack::takeBackMpeAxis( std::atomic<std::uint8_t>& owner ) noexcept
{
	auto expected = static_cast<std::uint8_t>( MpeAxisOwner::NoteExpression );
	return owner.compare_exchange_strong( expected, static_cast<std::uint8_t>( MpeAxisOwner::Neutral ),
		std::memory_order_relaxed );
}




MidiEvent InstrumentTrack::neutralMpeEvent( int axis, int channel ) noexcept
{
	// The values a note carrying no expression has (MpeNoteExpression{}: pressure 0, timbre 0).
	const auto channelByte = static_cast<int8_t>( channel );
	if( axis == 0 ) { return MidiEvent( MidiChannelPressure, channelByte, MpeNoteExpression{}.pressure ); }
	return MidiEvent( MidiControlChange, channelByte, MpeTimbreController, MpeNoteExpression{}.timbre );
}




void InstrumentTrack::clearStaleInstrumentExpression( int channel, const TimePos& time, f_cnt_t offset )
{
	for( int axis = 0; axis < MpeAxisCount; ++axis )
	{
		if( takeBackMpeAxis( m_mpeInstrumentOwner[channel & 0x0f][axis] ) )
		{
			// To this one channel, through the instrument alone: no part broadcast, no MIDI port.
			m_instrument->handleMidiEvent( neutralMpeEvent( axis, channel ), time, offset );
		}
	}
}




void InstrumentTrack::clearStalePortExpression( int channel, const TimePos& time, f_cnt_t offset )
{
	for( int axis = 0; axis < MpeAxisCount; ++axis )
	{
		if( takeBackMpeAxis( m_mpePortOwner[channel & 0x0f][axis] ) )
		{
			m_midiPort.processOutEvent( neutralMpeEvent( axis, channel ), time, offset );
		}
	}
}




void InstrumentTrack::processOutEvent( const MidiEvent& event, const TimePos& time, f_cnt_t offset )
{
	processOutEventImpl(event, time, offset, nullptr, MpeOutRole::Plain);
}

void InstrumentTrack::processMpeExpressionOutEvent( const MidiEvent& event, const TimePos& time, f_cnt_t offset )
{
	processOutEventImpl(event, time, offset, nullptr, MpeOutRole::NoteExpression);
}

void InstrumentTrack::processOutEventForNote(const MidiEvent& event, const TimePos& time, f_cnt_t offset,
	std::atomic_bool& baseInstrumentAccepted, bool clearStaleExpression)
{
	processOutEventImpl(event, time, offset, &baseInstrumentAccepted,
		clearStaleExpression ? MpeOutRole::ExpressionlessNoteOn : MpeOutRole::Plain);
}

void InstrumentTrack::processOutEventImpl(const MidiEvent& event, const TimePos& time, f_cnt_t offset,
	std::atomic_bool* baseInstrumentAccepted, MpeOutRole role)
{
	// do nothing if we do not have an instrument instance (e.g. when loading settings)
	if( m_instrument == nullptr )
	{
		return;
	}

	const MidiEvent transposedEvent = applyMasterKey( event );
	const int key = transposedEvent.key();

	// If we have a selected output midi channel between 1-16, we will use that channel to handle the midi event.
	// But if our selected midi output channel is 0 ("--"), we will use the event channel instead.
	const auto handleEventOutputChannel = midiPort()->outputChannel() == 0
		? event.channel()
		: midiPort()->realOutputChannel();

	switch( event.type() )
	{
		// 0.5.0 (MX-112 layer zones, MX-114 MIDI parts, MX-120 voices): the note paths are in
		// InstrumentTrackNotes.cpp, moved out of this function unchanged but for those three.
		case MidiNoteOn:
			sendNoteOn( event, key, handleEventOutputChannel, time, offset, baseInstrumentAccepted, role );
			break;

		case MidiNoteOff:
			sendNoteOff( event, key, handleEventOutputChannel, time, offset, baseInstrumentAccepted );
			break;

		default:
			sendChannelEvent( transposedEvent, time, offset, role );
			break;
	}

	// Cluster 5200: the external port keeps its own channel state, so an expressionless note-on
	// takes the engine's stale expression back on ITS channel before the port sees the note-on.
	if( role == MpeOutRole::ExpressionlessNoteOn && event.type() == MidiNoteOn )
	{
		clearStalePortExpression( event.channel(), time, offset );
	}

	// if appropriate, midi-port does further routing
	m_midiPort.processOutEvent( event, time, offset );
}




std::size_t InstrumentTrack::silenceAllNotes( bool removeIPH )
{
	// cluster new-p9-189: the audio thread's note paths must not wait for this, so the
	// running counts are atomic and the reset is a store per key.
	for( int i = 0; i < NumKeys; ++i )
	{
		for( auto& channelNotes : m_notes )
		{
			channelNotes[i] = nullptr;
		}
		m_runningMidiNotes[i].store(0, std::memory_order_relaxed);
	}

	Engine::audioEngine()->requestChangeInModel();
	// cluster new-p11-39: count the top-level note handles this call is about
	// to remove, before any of them is disposed. m_processHandles holds
	// exactly those (NotePlayHandle.cpp pushes a handle there only when it
	// has no parent; chord/arpeggio sub-notes live on their parent), and the
	// model-change guard held here is the same one SessionTuning::
	// retuneSoundingNotes() relies on before walking the list, so the render
	// thread cannot insert or erase while the size is read. A handle still
	// staged in the engine's new-handle list when this runs is removed by
	// removePlayHandlesOfTypes() below without ever entering
	// m_processHandles; it is not part of this count.
	const std::size_t silencedNotes = static_cast<std::size_t>( m_processHandles.size() );
	// invalidate all NotePlayHandles and PresetPreviewHandles linked to this track
	m_processHandles.clear();

	auto flags = PlayHandle::Type::NotePlayHandle | PlayHandle::Type::PresetPreviewHandle;
	if( removeIPH )
	{
		flags |= PlayHandle::Type::InstrumentPlayHandle;
	}
	Engine::audioEngine()->removePlayHandlesOfTypes( this, flags );
	Engine::audioEngine()->doneChangeInModel();
	return silencedNotes;
}




f_cnt_t InstrumentTrack::beatLen( NotePlayHandle * _n ) const
{
	if( m_instrument != nullptr )
	{
		const f_cnt_t len = m_instrument->beatLen( _n );
		if( len > 0 )
		{
			return len;
		}
	}
	return m_soundShaping.envFrames();
}




void InstrumentTrack::playNote( NotePlayHandle* n, std::span<SampleFrame> workingBuffer )
{
	// Note: under certain circumstances the working buffer is a nullptr.
	// These cases are triggered in PlayHandle::doProcessing when the play method is called with a nullptr.
	// TODO: Find out if we can skip processing at a higher level if the buffer is nullptr.

	// arpeggio- and chord-widget has to do its work -> adding sub-notes
	// for chords/arpeggios
	m_noteStacking.processNote( n );
	m_arpeggio.processNote( n );

	// 0.5.0 MX-112: a layer rack's zones can leave the track's own instrument out of a note.
	if( n->isMasterNote() == false && m_instrument != nullptr && m_layers.basePlays(n->key(), n->getVolume()) )
	{
		// all is done, so now lets play the note!
		m_instrument->playNote( n, workingBuffer );

		// This is effectively the same as checking if workingBuffer is not a nullptr.
		// Calling processAudioBuffer with a nullptr leads to crashes. Hence the check.
		if (n->usesBuffer())
		{
			const f_cnt_t frames = n->framesLeftForCurrentPeriod();
			const f_cnt_t offset = n->noteOffset();
			processAudioBuffer(workingBuffer.data(), frames + offset, n);
		}
	}
}




QString InstrumentTrack::instrumentName() const
{
	if( m_instrument != nullptr )
	{
		return m_instrument->displayName();
	}
	return QString();
}




void InstrumentTrack::deleteNotePluginData( NotePlayHandle* n )
{
	if( m_instrument != nullptr )
	{
		m_instrument->deleteNotePluginData( n );
	}
}




void InstrumentTrack::setName(const QString& new_name)
{
	Track::setName(new_name);
	m_midiPort.setName(name());
	m_audioBusHandle.setName(name());
}






void InstrumentTrack::updateBaseNote()
{
	Engine::audioEngine()->requestChangeInModel();
	for (const auto& processHandle : m_processHandles)
	{
		processHandle->setFrequencyUpdate();
	}
	Engine::audioEngine()->doneChangeInModel();
}




void InstrumentTrack::updatePitch()
{
	updateBaseNote();

	processOutEvent( MidiEvent( MidiPitchBend, midiPort()->realOutputChannel(), midiPitch() ) );
}




void InstrumentTrack::updatePitchRange()
{
	const int r = m_pitchRangeModel.value();
	m_pitchModel.setRange( MinPitchDefault * r, MaxPitchDefault * r );

	processOutEvent( MidiEvent( MidiControlChange, midiPort()->realOutputChannel(),
								MidiControllerRegisteredParameterNumberLSB, MidiPitchBendSensitivityRPN & 0x7F ) );
	processOutEvent( MidiEvent( MidiControlChange, midiPort()->realOutputChannel(),
								MidiControllerRegisteredParameterNumberMSB, ( MidiPitchBendSensitivityRPN >> 8 ) & 0x7F ) );
	processOutEvent( MidiEvent( MidiControlChange, midiPort()->realOutputChannel(), MidiControllerDataEntry, midiPitchRange() ) );
}




void InstrumentTrack::updateMixerChannel()
{
	m_audioBusHandle.setNextMixerChannel(m_mixerChannelModel.value());
	m_layers.followMixerChannel(m_mixerChannelModel.value());  // 0.5.0 MX-112: the layers play where the track does
	reconcileLinkedChannelName();  // Q050-212
}




int InstrumentTrack::masterKey( int _midi_key ) const
{

	int key = baseNote();
	return std::clamp(_midi_key - (key - DefaultKey), 0, NumKeys - 1);
}




void InstrumentTrack::removeMidiPortNode( DataFile & _dataFile )
{
	QDomNodeList n = _dataFile.elementsByTagName( "midiport" );
	n.item( 0 ).parentNode().removeChild( n.item( 0 ) );
}




bool InstrumentTrack::compPlays(const MidiClip* clip, int songTick) const
{
	const TakeLaneModel& comp = takeLanes();
	if (comp.auditionLane() >= 0) { return clip->laneIndex() == comp.auditionLane(); }
	if (comp.segments().empty()) { return true; }
	int lane = -1;
	int offset = 0;
	return comp.resolve(songTick, &lane, &offset) && lane == clip->laneIndex();
}




bool InstrumentTrack::takePlays(const MidiClip* clip) const
{
	if (!clip->hasTakeGroup()) { return true; }
	const TakeLaneModel& comp = takeLanes();
	return !comp.segments().empty() || comp.auditionLane() >= 0 || comp.playAllTakes()
		|| clip->activeTakeLane() == clip->laneIndex();
}




bool InstrumentTrack::play( const TimePos & _start, const f_cnt_t _frames,
							const f_cnt_t _offset, int _clip_num )
{
	// 0.5.0 Q050-040 (L07): playing with chase on, a note already under the playhead starts when its
	// track or clip is unmuted. The render thread's own view of the mute, one pass back, and the
	// one-pass unmute edge: a start, a jump, a loop and an unmute all chase (noteStartsNow).
	const bool muted = isMuted();
	const bool chase = MidiPlayback::instance().chase();
	const bool trackUnmutedNow = chase && !muted && m_mutedLastPlay;

	// The frozen take (freeze / bounce-in-place): the render IS this track's
	// output, so a pass inside the take's window plays the take and never
	// reaches the instrument - which is what "the source is disabled" means in
	// the engine. A single-clip playback (_clip_num >= 0: the piano roll's and
	// the beat/bassline editor's own play mode) is NOT the arrangement and keeps
	// playing the source. The take's pass locks nothing of this track, so it still records the mute.
	if (isFrozen() && _clip_num < 0)
	{
		// A whole-track take owns every pass; a region take only its window, and a take whose audio is
		// missing none (frozenTakeSilencesSource): outside that the source plays on.
		const bool played = playFrozenTake(_start, _frames, _offset);
		if (frozenTakeSilencesSource(_start.getTicks()))
		{
			m_mutedLastPlay = muted;
			return played;
		}
	}
	if( ! m_instrument || ! tryLock() )
	{
		// No pass happened - there is no instrument, or another thread holds the processing
		// lock - so the edge is kept for the pass that does take the lock (Q050-040 r2).
		return false;
	}
	m_mutedLastPlay = muted;
	// With chase on a muted track schedules nothing: a silent handle left under the playhead would
	// block the unmute chase below (and double the note on a seek into it) instead of starting once.
	if (chase && muted)
	{
		unlock();
		return false;
	}
	const float frames_per_tick = Engine::framesPerTick();

	clipVector& clips = m_playClips;
	clips.clear();
	class PatternTrack * pattern_track = nullptr;
	if( _clip_num >= 0 )
	{
		// Render thread: a clip this track does not hold has no notes, so nothing is created here.
		// getClip() would construct a MidiClip (and its automatable models) on the audio thread.
		if (_clip_num < numOfClips())
		{
			clips.push_back( getClip( _clip_num ) );
			if (trackContainer() == Engine::patternStore())
			{
				pattern_track = PatternTrack::findPatternTrack(_clip_num);
			}
		}
	}
	else
	{
		getClipsInRange( clips, _start, _start + static_cast<int>(
					_frames / frames_per_tick ) );
	}

	// Handle automation: detuning
	for (const auto& processHandle : m_processHandles)
	{
		// The recording state comes from the published flag, not from the piano roll:
		// this loop runs on the audio thread, and the piano roll is a Qt object the
		// GUI thread owns (cluster new-p15-83).
		processHandle->processTimePos(
			_start, m_pitchModel.value(), isPianoRollRecording());
	}

	if ( clips.size() == 0 )
	{
		unlock();
		return false;
	}

	bool played_a_note = false;	// will be return variable

	for (const auto& clip : clips)
	{
		auto c = dynamic_cast<MidiClip*>(clip);
		if (c == nullptr) { continue; }
		// A MIDI clip playing in the Piano Roll window will always play. Everything else is
		// skipped while muted - and the render thread remembers that, so unmuting it during
		// playback chases the notes already under the playhead once (Q050-040).
		const bool clipMuted = Engine::getSong()->playMode() != Song::PlayMode::MidiClip && clip->isMuted();
		const bool controllerResumed = !clipMuted && clip->playbackWasMuted();
		const bool clipUnmutedNow = chase && !clipMuted && clip->playbackWasMuted();
		clip->setPlaybackWasMuted(clipMuted);
		if (clipMuted)
		{
			continue;
		}
		// Q050-054.1: a loop-recorded take that is not its group's active take is silent in the arrangement.
		if (_clip_num < 0 && !takePlays(c)) { continue; }
		TimePos cur_start = _start;
		tick_t passBase = 0;  // where the pass of a looped clip playing now starts, in the clip's own time
		if( _clip_num < 0 )
		{
			const TimePos unfolded = cur_start - (c->startPosition() + c->startTimeOffset());
			cur_start = loopedPosition(c, unfolded);  // 0.5.0 ED-029: a looped clip
			passBase = unfolded - cur_start;
		}
		// A start, a jump or a loop (MidiPlayback), this track's or this clip's unmute (Q050-040).
		const bool chaseNow = (chase && MidiPlayback::instance().chasingNow()) || trackUnmutedNow || clipUnmutedNow;
		// 0.5.0 L07: the clip's CC / pitch-bend / aftertouch lanes (InstrumentTrackNotes.cpp).
		// R3.3: a controller lane follows the same composite as the notes - a take the comp (or an
		// audition) does not select must not reach the instrument. The clip's own time at this pass
		// start maps to the song tick playing now.
		if (!c->controllers().empty())
		{
			const bool selected = _clip_num >= 0 || compPlays(c, c->startPosition().getTicks()
				+ c->startTimeOffset().getTicks() + cur_start.getTicks() + passBase);
			// A lane the comp does not select forgets what it sent: another lane moves the controller
			// meanwhile, so when the comp returns to this one its held value must go out again.
			if (controllerResumed || !selected)
			{
				for (const ControllerLane& lane : c->controllers().lanes()) { lane.lastSent = -1; }
			}
			if (selected) { playClipControllers(c, cur_start.getTicks(), _offset); }
		}

		// get all notes from the given clip...
		const NoteVector & notes = c->notes();
		// ...and set our index to zero
		auto nit = notes.begin();

		// very effective algorithm for playing notes that are
		// posated within the current sample-frame

		if( cur_start > 0 )
		{
			// skip notes which end before start-bar
			while( nit != notes.end() && ( *nit )->endPos() < cur_start )
			{
				++nit;
			}
		}

		while (nit != notes.end() && (*nit)->pos() < c->length() - c->startTimeOffset())
		{
			const auto currentNote = *nit;
			// Skip any notes not at the current time pos, not under the clip's start and not chased.
			if (!noteStartsNow(*currentNote, cur_start, c, chaseNow))
			{
				++nit;
				continue;
			}
			// R3.3, MIDI comping: on a comped track a note plays only where the
			// composite selects its clip's lane at the note's song position (while a
			// lane is auditioned, only that lane's notes play). The choice is made per
			// NOTE: a note that starts inside a selected span plays whole. A track
			// with no composite and no audition skips this entirely.
			if (_clip_num < 0 && !compPlays(c, c->startPosition().getTicks()
				+ c->startTimeOffset().getTicks() + currentNote->pos().getTicks() + passBase))
			{
				++nit;
				continue;
			}

			// Calculate the overlap of the note over the clip end (on a looped clip, over the end of this pass).
			const auto noteOverlap = std::max(0, currentNote->endPos() - passEnd(c, passBase, _clip_num < 0));
			// If the note is a Step Note, frames will be 0 so the NotePlayHandle
			// plays for the whole length of the sample
			const auto noteFrames = currentNote->type() == Note::Type::Step
				? 0
				: (currentNote->endPos() - cur_start - noteOverlap) * frames_per_tick;

			// Muted, recurrence and the stateless chance roll (InstrumentTrackNotes.cpp).
			const uint32_t midiSeed = Engine::getSong()->midiSeed();
			if (!notePlaysNow(*currentNote, midiSeed))
			{
				++nit;
				continue;
			}
			// The handle with its decorations, repeats, articulation and delay (InstrumentTrackNotes.cpp).
			triggerNote({c, nit, notes.begin(), _clip_num < 0, midiSeed, pattern_track, _start.getTicks()}, _offset, noteFrames, cur_start);
			played_a_note = true;
			++nit;
		}
	}
	unlock();
	return played_a_note;
}




Clip* InstrumentTrack::createClip(const TimePos & pos)
{
	auto p = new MidiClip(this);
	p->movePosition(pos);
	return p;
}




gui::TrackView* InstrumentTrack::createView( gui::TrackContainerView* tcv )
{
	return new gui::InstrumentTrackView( this, tcv );
}




void InstrumentTrack::saveTrackSpecificSettings(QDomDocument& doc, QDomElement& thisElement, bool presetMode)
{
	m_volumeModel.saveSettings( doc, thisElement, "vol" );
	m_panningModel.saveSettings( doc, thisElement, "pan" );
	m_pitchModel.saveSettings( doc, thisElement, "pitch" );
	m_pitchRangeModel.saveSettings( doc, thisElement, "pitchrange" );
	if (!presetMode) { m_inputTransform.save(thisElement); }  // 0.5.0 L07: an attribute, only when set
	m_articulations.save(thisElement);  // 0.5.0 L07 (ED-121): an attribute, only when there is one
	if (delayMs() > 0) { thisElement.setAttribute("delayms", delayMs()); }  // 0.5.0 L09 (MX-035)
	if (m_audioBusHandle.offsetFrames() != 0) { thisElement.setAttribute("offsetframes", m_audioBusHandle.offsetFrames()); }  // Q050-339

	m_mixerChannelModel.saveSettings( doc, thisElement, "mixch" );
	m_baseNoteModel.saveSettings( doc, thisElement, "basenote" );
	m_firstKeyModel.saveSettings(doc, thisElement, "firstkey");
	m_lastKeyModel.saveSettings(doc, thisElement, "lastkey");
	m_useMasterPitchModel.saveSettings( doc, thisElement, "usemasterpitch");
	m_microtuner.saveSettings(doc, thisElement);

	// Save MIDI CC stuff
	m_midiCCEnable->saveSettings(doc, thisElement, "enablecc");
	QDomElement midiCC = doc.createElement("midicontrollers");
	thisElement.appendChild(midiCC);
	for (int i = 0; i < MidiControllerCount; ++i)
	{
		m_midiCCModel[i]->saveSettings(doc, midiCC, "cc" + QString::number(i));
	}

	// cluster new-p17-199: the device must still be unusable now, AND it must never have been usable in this
	// session - an instrument that recovered and then failed again keeps saving its own, edited state instead
	// of the load-time snapshot.
	const bool placeholderStandsIn = m_instrument != nullptr && !m_preservedInstrument.isNull()
		&& !m_instrument->unavailableReason().isEmpty() && m_instrument->keepPlaceholderOnSave();
	if (placeholderStandsIn)
	{
		// 0.5.0 Q050-018: a placeholder writes back what the file had, so nothing of the device is lost.
		thisElement.appendChild(doc.importNode(m_preservedInstrument, true));
	}
	else if( m_instrument != nullptr )
	{
		QDomElement i = doc.createElement( "instrument" );
		i.setAttribute( "name", m_instrument->descriptor()->name );
		QDomElement ins = m_instrument->saveState( doc, i );
		if(m_instrument->key().isValid()) {
			ins.appendChild( m_instrument->key().saveXML( doc ) );
			// 0.5.0 Q050-018: the maker is not in the key (it is the device's identity), so a project that is
			// later opened without the plug-in can still say whose it was.
			const auto& attrs = m_instrument->key().attributes;
			QString vendor = pluginvendors::vendorOf(attrs.value("file"), attrs.value("class"));
			if (vendor.isEmpty()) { vendor = pluginvendors::vendorOf(attrs.value("file"), attrs.value("id")); }
			if (!vendor.isEmpty()) { i.setAttribute("vendor", vendor); }
		}
		thisElement.appendChild( i );
	}
	m_soundShaping.saveState( doc, thisElement );
	m_noteStacking.saveState( doc, thisElement );
	m_arpeggio.saveState( doc, thisElement );
	saveZeneInstrumentSettings(doc, thisElement, presetMode);  // 0.5.0 MX-112/MX-114: layers, parts, buses

	// Save the midi port info if we are not in song saving mode, e.g. in
	// track cloning mode or if we are in song saving mode and the user
	// has chosen not to discard the MIDI connections.
	if (!Engine::getSong()->isSavingProject() ||
	    !Engine::getSong()->getSaveOptions().discardMIDIConnections.value())
	{
		// Don't save auto assigned midi device connection
		bool hasAuto = m_hasAutoMidiDev;
		autoAssignMidiDevice(false);

		// Only save the MIDI port information if we are not saving a preset.
		if (!presetMode)
		{
			m_midiPort.saveState(doc, thisElement);
		}

		autoAssignMidiDevice(hasAuto);
	}

	m_audioBusHandle.effects()->saveState(doc, thisElement);
}




void InstrumentTrack::loadTrackSpecificSettings( const QDomElement & thisElement )
{
	loadTrackSpecificSettings(thisElement, false);
}



void InstrumentTrack::loadTrackSpecificSettings(const QDomElement& thisElement, bool presetMode)
{
	// don't delete instrument in preview mode if it's the same
	// we can't do this for other situations due to some issues with linked models
	bool reuseInstrument = m_previewMode && m_instrument && m_instrument->nodeName() == getSavedInstrumentName(thisElement);
	// remove the InstrumentPlayHandle if and only if we need to delete the instrument
	silenceAllNotes(!reuseInstrument);

	lock();

	m_volumeModel.loadSettings( thisElement, "vol" );
	m_panningModel.loadSettings( thisElement, "pan" );
	m_pitchRangeModel.loadSettings( thisElement, "pitchrange" );
	m_pitchModel.loadSettings( thisElement, "pitch" );
	m_mixerChannelModel.setRange( 0, Engine::mixer()->numChannels()-1 );
	if ( !m_previewMode )
	{
		m_mixerChannelModel.loadSettings( thisElement, "mixch" );
	}
	m_baseNoteModel.loadSettings( thisElement, "basenote" );
	m_firstKeyModel.loadSettings(thisElement, "firstkey");
	m_lastKeyModel.loadSettings(thisElement, "lastkey");
	m_useMasterPitchModel.loadSettings( thisElement, "usemasterpitch");
	m_microtuner.loadSettings(thisElement);

	// clear effect-chain just in case we load an old preset without FX-data
	m_audioBusHandle.effects()->clear();

	// We set MIDI CC enable to false so the knobs don't trigger MIDI CC events while
	// they are being loaded. After all knobs are loaded we load the right value of m_midiCCEnable.
	m_midiCCEnable->setValue(false);

	// 0.5.0 L07 / new-p14-125: a full-state element saved at the identity carries no
	// inputtransform (save writes nothing then), so absence there must clear a transform
	// gained since - a checkpoint restores by re-loading. A preset never carries it and
	// must not reset the track's setting. Present-but-malformed stays load()'s business.
	if (!presetMode && !thisElement.hasAttribute("inputtransform"))
	{
		m_inputTransform.reset();
	}
	else
	{
		m_inputTransform.load(thisElement);
	}
	m_articulations.load(thisElement);  // 0.5.0 L07 (ED-121; absent: none)
	setDelayMs(thisElement.attribute("delayms", "0").toInt());  // 0.5.0 L09 (MX-035; absent: none)
	m_audioBusHandle.setOffsetFrames(thisElement.attribute("offsetframes", "0").toInt());  // Q050-339 (absent: none)

	QDomNode node = thisElement.firstChild();
	while( !node.isNull() )
	{
		if( node.isElement() )
		{
			if( m_soundShaping.nodeName() == node.nodeName() )
			{
				m_soundShaping.restoreState( node.toElement() );
			}
			else if( m_noteStacking.nodeName() == node.nodeName() )
			{
				m_noteStacking.restoreState( node.toElement() );
			}
			else if( m_arpeggio.nodeName() == node.nodeName() )
			{
				m_arpeggio.restoreState( node.toElement() );
			}
			else if( m_midiPort.nodeName() == node.nodeName() )
			{
				m_midiPort.restoreState( node.toElement() );
			}
			else if (m_audioBusHandle.effects()->nodeName() == node.nodeName())
			{
				m_audioBusHandle.effects()->restoreState(node.toElement());
			}
			else if(node.nodeName() == "instrument")
			{
				using PluginKey = Plugin::Descriptor::SubPluginFeatures::Key;
				PluginKey key(node.toElement().elementsByTagName("key").item(0).toElement());

				if (reuseInstrument)
				{
					m_instrument->restoreState(node.firstChildElement());
				}
				else if (!loadConvertedInstrument(node.toElement()))
				{
					destroyInstrument();
					m_instrument = Instrument::instantiate(
						node.toElement().attribute("name"), this, &key);
					m_instrument->restoreState(node.firstChildElement());
					capturePlaceholder(node.toElement());
					emit instrumentChanged();
				}
			}
			else if (isZeneInstrumentNode(node.nodeName()))
			{
				// 0.5.0 MX-112/MX-114: read after the instrument (loadZeneInstrumentSettings), never as a plug-in name
			}
			else if (node.nodeName() == "midicontrollers")
			{
				loadMidiControllers(node.toElement());
			}
			// compat code - if node-name doesn't match any known
			// one, we assume that it is an instrument-plugin
			// which we'll try to load
			else if(AutomationClip::classNodeName() != node.nodeName() &&
					ControllerConnection::classNodeName() != node.nodeName() &&
					!node.toElement().hasAttribute( "id" ))
			{
				if (node.nodeName() == "vestige")
				{
					QDomDocument doc = node.ownerDocument();
					QDomElement wrapped = doc.createElement("instrument");
					wrapped.setAttribute("name", "vestige");
					wrapped.appendChild(node.cloneNode(true));
					if (loadConvertedInstrument(wrapped))
					{
						node = node.nextSibling();
						continue;
					}
				}
				destroyInstrument();
				m_instrument = Instrument::instantiate(
					node.nodeName(), this, nullptr, true);
				if (m_instrument->nodeName() == node.nodeName())
				{
					m_instrument->restoreState(node.toElement());
				}
				capturePlaceholder(node.toElement());
				emit instrumentChanged();
			}
		}
		node = node.nextSibling();
	}

	// Load the right value of m_midiCCEnable
	m_midiCCEnable->loadSettings(thisElement, "enablecc");

	updatePitchRange();
	unlock();

	loadZeneInstrumentSettings(thisElement, presetMode);
}




bool InstrumentTrack::loadConvertedInstrument(const QDomElement& instrumentNode)
{
	const QDomElement converted = legacyvst2::convertInstrument(instrumentNode);
	if (converted.isNull()) { return false; }
	destroyInstrument();
	using PluginKey = Plugin::Descriptor::SubPluginFeatures::Key;
	PluginKey key(converted.elementsByTagName("key").item(0).toElement());
	m_instrument = Instrument::instantiate(converted.attribute("name"), this, &key);
	m_instrument->restoreState(converted.firstChildElement());
	if (m_instrument->nodeName() != "carlavst2" || !m_instrument->unavailableReason().isEmpty())
	{
		destroyInstrument();
		return false;
	}
	capturePlaceholder(converted);
	emit instrumentChanged();
	qInfo("Converted legacy VeSTige instrument '%s' to Carla", qPrintable(key.attributes.value("file")));
	return true;
}


void InstrumentTrack::capturePlaceholder(const QDomElement& instrumentNode)
{
	// 0.5.0 Q050-018: an instrument the file named but this session could not load keeps its original XML.
	m_preservedInstrument = QDomElement();
	if (m_instrument != nullptr && !m_instrument->unavailableReason().isEmpty())
	{
		m_preservedInstrument = missingdevices::detachedCopy(instrumentNode);
	}
}




void InstrumentTrack::setPreviewMode( const bool value )
{
	m_previewMode = value;
}




void InstrumentTrack::replaceInstrument(DataFile dataFile)
{
	// loadSettings clears the mixer channel, so we save it here and set it back later
	int mixerChannel = mixerChannelModel()->value();

	InstrumentTrack::removeMidiPortNode(dataFile);
	
	//Replacing an instrument shouldn't change the solo/mute state.
	bool oldMute = isMuted();
	bool oldSolo = isSolo();
	bool oldMutedBeforeSolo = isMutedBeforeSolo();

	loadPreset(dataFile.content().toElement());
	
	setMuted(oldMute);
	setSolo(oldSolo);
	setMutedBeforeSolo(oldMutedBeforeSolo);
	
	m_mixerChannelModel.setValue(mixerChannel);
	Engine::getSong()->setModified();
}




QString InstrumentTrack::getSavedInstrumentName(const QDomElement &thisElement) const
{
	QDomElement elem = thisElement.firstChildElement("instrument");
	if (!elem.isNull())
	{
		return elem.attribute("name");
	}
	return "";
}




namespace
{

//! Q050-359: keeps @a owner's play handles out of the track's removal sweeps for the scope's lifetime.
class StreamRetention
{
public:
	StreamRetention(InstrumentTrack& track, const Instrument* owner) : m_track(track) { m_track.retainStreamOf(owner); }
	~StreamRetention() { m_track.retainStreamOf(nullptr); }
	StreamRetention(const StreamRetention&) = delete;
	StreamRetention& operator=(const StreamRetention&) = delete;

private:
	InstrumentTrack& m_track;
};

//! Q050-359: whether @a candidate is the device that was asked for. Instrument::instantiate() answers a module it
//! cannot create with a DummyInstrument, and a hosting wrapper whose plug-in binary is missing says so through
//! unavailableReason(); both are refusals. An empty request asks for the placeholder, so it is always met.
bool requestWasMet(const Instrument* candidate, const QString& request)
{
	if (candidate == nullptr) { return false; }
	if (request.isEmpty()) { return true; }
	return dynamic_cast<const DummyInstrument*>(candidate) == nullptr && candidate->unavailableReason().isEmpty();
}

} // namespace




/*! Q050-359: trial first, swap second.
 *
 *  Destroying the musician's instrument before finding out whether the requested one can be created cost them the
 *  device, its settings and, on the next save, the project's copy of them: a refused replacement is not a
 *  replacement. So the candidate is built and judged FIRST, with the live instrument still in place and still
 *  playing, and only a device that was asked for is adopted. A refusal leaves the instrument, its state, the track's
 *  name, m_preservedInstrument, the stream and the reported latency exactly as they were, and loadInstrument()
 *  answers that unchanged instrument.
 *
 *  Building the candidate first has two costs, both paid here and not in the instruments: a hosted instrument
 *  registers its InstrumentPlayHandle in its constructor and sweeps the track's instrument handles in its
 *  destructor, so the live instrument's teardown would take the candidate's stream with it (a CLAP instrument then
 *  rendered silence), and a refused candidate's teardown would take the live one's. The track therefore retains the
 *  stream of the instrument that must survive for the duration of each step (retainStreamOf). The candidate's latency
 *  is likewise held on the instrument (Instrument::lastReportedLatencyFrames) and published when it is adopted. */
Instrument * InstrumentTrack::loadInstrument(const QString & _plugin_name,
	const Plugin::Descriptor::SubPluginFeatures::Key *key, bool keyFromDnd, bool* refused)
{
	if(keyFromDnd)
		Q_ASSERT(!key);

	if (refused != nullptr) { *refused = false; }
	Instrument * candidate = trialInstrument(_plugin_name, key, keyFromDnd);
	if (candidate == nullptr) { return refuseLoad(refused); }

	adoptInstrument(candidate);
	setName(m_instrument->displayName());

	emit instrumentChanged();

	return m_instrument;
}




Instrument * InstrumentTrack::trialInstrument(const QString & name,
	const Plugin::Descriptor::SubPluginFeatures::Key * key, bool keyFromDnd)
{
	StreamRetention keepLive(*this, m_instrument);
	Instrument * candidate = Instrument::instantiate(name, this, key, keyFromDnd);
	if (requestWasMet(candidate, name)) { return candidate; }

	// The candidate's own reason (a hosted plug-in's binary that is not installed) is the caller's refusal text.
	const QString why = candidate != nullptr ? candidate->unavailableReason() : QString();
	if (!why.isEmpty()) { pluginload::noteInstantiationFailure(why); }
	delete candidate;
	// Whatever stream the refused candidate registered and did not take away again goes too; the live one is retained.
	Engine::audioEngine()->removePlayHandlesOfTypes(this, PlayHandle::Type::InstrumentPlayHandle);
	return nullptr;
}




void InstrumentTrack::adoptInstrument(Instrument * candidate)
{
	StreamRetention keepCandidate(*this, candidate);
	// The old instrument's notes and stream go; the candidate's own stream is retained.
	silenceAllNotes( true );

	lock();
	// 0.5.0 MX-120: the old instrument goes while the render is held off - a per-voice modulator's block
	// may be handing it a per-note value (ModulationLayerPublisher.cpp).
	Engine::audioEngine()->requestChangeInModel();
	destroyInstrument();
	m_preservedInstrument = QDomElement();  // 0.5.0 Q050-018: the user chose a new instrument; no placeholder remains
	m_instrument = candidate;
	audioBusHandle()->setSourceLatencyFrames(candidate->lastReportedLatencyFrames());  // the old one's teardown zeroed it
	Engine::audioEngine()->doneChangeInModel();
	unlock();
}




Instrument * InstrumentTrack::refuseLoad(bool* refused)
{
	if (refused != nullptr) { *refused = true; }
	// The answer is the instrument the track has after the call, as it always was: the kept one, never a null that a
	// caller would dereference (the file browser and the instrument window load a file into it). A track that has no
	// instrument at all has nothing to keep and gets the empty placeholder a project with an unavailable device opens
	// with, exactly as a refused first load always did. Callers tell a refusal from a success by what they got
	// (ControlCommandsPlugin.cpp:231 and InstrumentLayers.cpp:225 compare its descriptor name with the request).
	if (m_instrument == nullptr)
	{
		m_instrument = new DummyInstrument( this );
		emit instrumentChanged();
	}
	return m_instrument;
}



#ifdef LMMS_TESTING
void InstrumentTrack::setInstrumentForTest( Instrument* instrument )
{
	silenceAllNotes( true );
	lock();
	Engine::audioEngine()->requestChangeInModel();
	destroyInstrument();
	m_preservedInstrument = QDomElement();
	Engine::audioEngine()->doneChangeInModel();
	m_instrument = instrument;
	// Q050-359: an instrument built beside the live one reported to itself only; the old one's teardown zeroed the track's.
	if (instrument != nullptr) { audioBusHandle()->setSourceLatencyFrames(instrument->lastReportedLatencyFrames()); }
	unlock();
	emit instrumentChanged();
}
#endif



InstrumentTrack *InstrumentTrack::s_autoAssignedTrack = nullptr;

/*! \brief Automatically assign a midi controller to this track, based on the midiautoassign setting
 *
 *  \param assign set to true to connect the midi device, set to false to disconnect
 */
void InstrumentTrack::autoAssignMidiDevice(bool assign)
{
	if (assign)
	{
		if (s_autoAssignedTrack)
		{
			s_autoAssignedTrack->autoAssignMidiDevice(false);
		}
		s_autoAssignedTrack = this;
	}

	const QString &device = ConfigManager::inst()->value("midi", "midiautoassign");
	if ( Engine::audioEngine()->midiClient()->isRaw() && device != "none" )
	{
		m_midiPort.setReadable( assign );
		m_hasAutoMidiDev = assign;
		return;
	}

	// Check if the device exists
	if ( Engine::audioEngine()->midiClient()->readablePorts().indexOf(device) >= 0 )
	{
		m_midiPort.subscribeReadablePort(device, assign);
		m_hasAutoMidiDev = assign;
	}
}


} // namespace lmms
