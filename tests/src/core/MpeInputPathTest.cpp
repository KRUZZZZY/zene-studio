/*
 * MpeInputPathTest.cpp - MPE capture through the real MIDI input path (task #601)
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
 *
 */

//! MPE (task #601) is per-note expression: the controller gives every note its
//! own MIDI channel, and the bend / channel pressure / CC74 arriving on that
//! channel belongs to that note (docs/MPE.md). This half drives the *real* input path
//! (InstrumentTrack::processInEvent) end to end, which needs a live Engine.

#include <QtTest>

#include <QDomDocument>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <thread>
#include <vector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "BufferManager.h"
#include "Engine.h"
#include "Instrument.h"
// Cluster 2268: the CC-rack regression installs an in-process instrument probe and switches the
// track's own MIDI CC rack on, both of which are the track's private state (the same access
// tests/src/core/InstrumentRoutingTest.cpp takes for its probe).
#define private public
#include "InstrumentTrack.h"
#undef private
#include "Midi.h"
#include "MidiEvent.h"
#include "MpeExpression.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PlayHandle.h"
#include "RealtimeScope.h"
#include "Song.h"
#include "Track.h"

namespace
{

const lmms::Plugin::Descriptor s_midiRecordingProbeDescriptor{
	"midirecordingprobe", "MIDI recording probe", "Test probe",
	"Zene Studio test suite", 0x0100, lmms::Plugin::Type::Instrument, nullptr, nullptr, nullptr};

//! Cluster 2268: what a track handed its instrument, event by event. A CC74 the track's own MIDI
//! CC rack sends is meant for the instrument; one an MPE controller sends on a member channel is
//! the sounding note's timbre and never reaches it.
class MidiRecordingProbe final : public lmms::Instrument
{
public:
	explicit MidiRecordingProbe(lmms::InstrumentTrack* track) :
		Instrument(track, &s_midiRecordingProbeDescriptor)
	{
	}

	QString nodeName() const override { return QStringLiteral("midirecordingprobe"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	lmms::gui::PluginView* instantiateView(QWidget*) override { return nullptr; }

	bool handleMidiEvent(const lmms::MidiEvent& event, const lmms::TimePos&, lmms::f_cnt_t) override
	{
		m_events.push_back(event);
		return true;
	}

	const std::vector<lmms::MidiEvent>& events() const { return m_events; }

protected:
	void playNoteImpl(lmms::NotePlayHandle*, std::span<lmms::SampleFrame>) override {}

private:
	std::vector<lmms::MidiEvent> m_events;
};

//! Swaps a recording probe in for the track's own instrument for the length of one slot, so the
//! assertions are about what the track SENT rather than what the real plugin does with it.
class MidiRecordingProbeInstall
{
public:
	explicit MidiRecordingProbeInstall(lmms::InstrumentTrack& track) :
		m_track(track), m_original(track.m_instrument), m_probe(new MidiRecordingProbe(&track))
	{
		m_track.m_instrument = m_probe;
	}
	~MidiRecordingProbeInstall()
	{
		m_track.m_instrument = m_original;
		delete m_probe;
	}
	MidiRecordingProbeInstall(const MidiRecordingProbeInstall&) = delete;
	MidiRecordingProbeInstall& operator=(const MidiRecordingProbeInstall&) = delete;

	const MidiRecordingProbe& probe() const { return *m_probe; }

private:
	lmms::InstrumentTrack& m_track;
	lmms::Instrument* m_original;
	MidiRecordingProbe* m_probe;
};

//! How many of the probe's events are a control change on @a controller.
int controlChangeCount(const MidiRecordingProbe& probe, int controller)
{
	const auto& events = probe.events();
	return static_cast<int>(std::count_if(events.begin(), events.end(),
		[controller](const lmms::MidiEvent& event)
		{
			return event.type() == lmms::MidiControlChange
				&& event.controllerNumber() == controller;
		}));
}

//! The last control change on @a controller the probe saw, or nullptr when it saw none.
const lmms::MidiEvent* lastControlChange(const MidiRecordingProbe& probe, int controller)
{
	const auto& events = probe.events();
	for (auto it = events.rbegin(); it != events.rend(); ++it)
	{
		if (it->type() == lmms::MidiControlChange && it->controllerNumber() == controller)
		{
			return &*it;
		}
	}
	return nullptr;
}

//! The value of the last control change on @a controller the probe saw, or -1 when it saw none.
int lastControlChangeValue(const MidiRecordingProbe& probe, int controller)
{
	const lmms::MidiEvent* const event = lastControlChange(probe, controller);
	return event == nullptr ? -1 : static_cast<int>(event->controllerValue());
}

//! The channel of the last control change on @a controller the probe saw, or -1 when it saw none.
int lastControlChangeChannel(const MidiRecordingProbe& probe, int controller)
{
	const lmms::MidiEvent* const event = lastControlChange(probe, controller);
	return event == nullptr ? -1 : static_cast<int>(event->channel());
}

} // namespace

class MpeInputPathTest : public QObject
{
	Q_OBJECT

private:
	bool m_engineUp = false;

private slots:
	void initTestCase()
	{
		using namespace lmms;
		Engine::init( true );
		Engine::audioEngine()->audioDev()->stopProcessing();
		BufferManager::init( Engine::audioEngine()->framesPerPeriod() );
		NotePlayHandleManager::init();
		m_engineUp = true;
		// MPE input is off by default; every slot that needs it turns it on
		// and turns it back off.
		QVERIFY( !MpeExpression::isEnabled() );
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		MpeExpression::setEnabled( false );
		if ( m_engineUp )
		{
			Engine::getSong()->clearProject();
			Engine::destroy();
			m_engineUp = false;
		}
	}

	//! (h) The real input path: an MPE stream through
	//! InstrumentTrack::processInEvent lands on the right note handles and not
	//! on the others.
	void inputPathStampsTheRightNotes()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );

		// MPE input mode is off by default; the last third of this slot turns it
		// back off and re-checks that nothing is captured then.
		MpeExpression::setEnabled( true );

		// Note-on on member channel 2 (index 1), before any bend.
		track->processInEvent( MidiEvent( MidiNoteOn, 1, 60, 100 ) );
		NotePlayHandle* note60 = track->playingNote( 60 );
		QVERIFY( note60 != nullptr );
		QVERIFY( note60->hasMpeExpression() );
		QCOMPARE( note60->mpePitchCents(), 0 );

		// Cluster 3192: the capture is published by the input path and reaches the handle on the
		// note's own render period, so the note is rendered once before its values are read.
		std::vector<SampleFrame> period( Engine::audioEngine()->framesPerPeriod(),
			SampleFrame( 0.f, 0.f ) );

		// The note's own channel bends: only that note moves, and the
		// instrument's channel-wide pitch stays put (otherwise every note on
		// the track would bend).
		track->processInEvent( MidiEvent( MidiPitchBend, 1, 12288 ) );
		renderOnePeriodOf( note60, period );
		QCOMPARE( note60->mpePitchCents(), 2400 );
		QCOMPARE( note60->mpeExpression().pitchSemitones(), 24.f );
		QCOMPARE( track->pitchModel()->value(), 0.f );
		QCOMPARE( track->mpeExpression().current( 1 ).pitchCents, 2400 );

		track->processInEvent( MidiEvent( MidiChannelPressure, 1, 90 ) );
		renderOnePeriodOf( note60, period );
		QCOMPARE( note60->mpePressure(), 90 );
		track->processInEvent( MidiEvent( MidiControlChange, 1, MpeTimbreController, 44 ) );
		renderOnePeriodOf( note60, period );
		QCOMPARE( note60->mpeTimbre(), 44 );

		// A second note on a second member channel is untouched by the first.
		track->processInEvent( MidiEvent( MidiNoteOn, 2, 64, 100 ) );
		NotePlayHandle* note64 = track->playingNote( 64 );
		QVERIFY( note64 != nullptr );
		QCOMPARE( note64->mpePitchCents(), 0 );
		QCOMPARE( note64->mpePressure(), 0 );
		QCOMPARE( note64->mpeTimbre(), 0 );
		track->processInEvent( MidiEvent( MidiPitchBend, 2, 4096 ) );
		renderOnePeriodOf( note64, period );
		QCOMPARE( note64->mpePitchCents(), -2400 );
		QCOMPARE( note60->mpePitchCents(), 2400 );

		// A master-channel bend is still channel-wide (the pre-MPE path), and
		// it does not disturb the captured per-note expression.
		track->processInEvent( MidiEvent( MidiPitchBend, static_cast<int8_t>( 0 ), 12288 ) );
		QVERIFY( track->pitchModel()->value() != 0.f );
		QCOMPARE( note60->mpePitchCents(), 2400 );
		QCOMPARE( note64->mpePitchCents(), -2400 );

		// Release drops the channel binding, keeping the captured values.
		track->processInEvent( MidiEvent( MidiNoteOff, 1, 60 ) );
		QCOMPARE( track->mpeExpression().activeNoteCount( 1 ), 0 );
		QCOMPARE( note60->mpePitchCents(), 2400 );

		// With MPE off (the default, and every project that never enabled it)
		// the same stream captures nothing at all.
		MpeExpression::setEnabled( false );
		track->processInEvent( MidiEvent( MidiNoteOn, 3, 67, 100 ) );
		NotePlayHandle* note67 = track->playingNote( 67 );
		QVERIFY( note67 != nullptr );
		QVERIFY( !note67->hasMpeExpression() );
		QCOMPARE( note67->mpePitchCents(), 0 );
		QCOMPARE( track->mpeExpression().activeNoteCount( 3 ), 0 );
		// ... and the old channel-wide bend behaviour is back.
		track->processInEvent( MidiEvent( MidiPitchBend, 3, 16383 ) );
		QVERIFY( track->pitchModel()->value() > 0.f );
		QVERIFY( !note67->hasMpeExpression() );

		song->clearProject();
	}

	//! (j) Q050-039: an MPE note-off carries release velocity. The real input
	//! path stores it on the released note, the note keeps it through
	//! save -> load, and a zero-velocity note-off captures nothing. Since
	//! new-p16-87 a standard (non-MPE) note-off captures its velocity too
	//! (standardMidiNoteOffVelocityIsCapturedWithoutMpe below).
	void noteOffVelocityIsCapturedOnTheReleasedNote()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );

		// Set the port's base velocity to the note-volume default (100) so the
		// note's volume scale (0..200, 100 = default) and the MIDI velocity
		// scale agree: the captured value is the velocity itself.
		track->midiPort()->setBaseVelocity( DefaultVolume );

		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 3;
		constexpr int kVelocity = 96;   // non-default (0 means "no release velocity")

		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, 60, 100 ) );
		NotePlayHandle* note = track->playingNote( 60 );
		QVERIFY( note != nullptr );
		// Nothing captured before the note-off: the note has no release velocity.
		QCOMPARE( note->releaseVelocity(), -1 );

		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, 60, kVelocity ) );

		// (criterion 1) The released note carries the velocity the note-off sent.
		QCOMPARE( note->releaseVelocity(), kVelocity );
		QCOMPARE( note->midiReleaseVelocity( track->midiPort()->baseVelocity() ), kVelocity );

		// ... and that is what a SAVED note reads back: save -> load keeps it.
		QDomDocument doc;
		QDomElement parent = doc.createElement( "notes" );
		QDomElement element = note->saveState( doc, parent );
		QVERIFY( element.hasAttribute( "relvel" ) );
		QCOMPARE( element.attribute( "relvel" ).toInt(), kVelocity );
		Note saved;
		saved.restoreState( element );
		QCOMPARE( saved.releaseVelocity(), kVelocity );
		QCOMPARE( saved.midiReleaseVelocity( track->midiPort()->baseVelocity() ), kVelocity );

		// (criterion 3) A note-off carrying velocity 0 captures nothing: the
		// note keeps playing back a release velocity of 0, as before.
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, 64, 100 ) );
		NotePlayHandle* zero = track->playingNote( 64 );
		QVERIFY( zero != nullptr );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, 64, 0 ) );
		QCOMPARE( zero->releaseVelocity(), -1 );
		QCOMPARE( zero->midiReleaseVelocity( track->midiPort()->baseVelocity() ), 0 );

		// A note-off delivered as note-on velocity 0 (MidiClientRaw's spelling)
		// is the same zero-velocity case.
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, 65, 100 ) );
		NotePlayHandle* zeroOn = track->playingNote( 65 );
		QVERIFY( zeroOn != nullptr );
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, 65, 0 ) );
		QCOMPARE( zeroOn->releaseVelocity(), -1 );

		// With MPE disabled the same stream captures the note-off velocity
		// too (new-p16-87: standard MIDI note-off velocity is not MPE-only).
		MpeExpression::setEnabled( false );
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, 67, 100 ) );
		NotePlayHandle* nonMpe = track->playingNote( 67 );
		QVERIFY( nonMpe != nullptr );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, 67, kVelocity ) );
		QCOMPARE( nonMpe->releaseVelocity(), kVelocity );
		QCOMPARE( nonMpe->midiReleaseVelocity( track->midiPort()->baseVelocity() ), kVelocity );

		song->clearProject();
	}

	//! new-p16-87: an ordinary (standard MIDI) note-off's positive velocity
	//! is the note's release velocity, with MPE off and on the master
	//! channel alike. The channel-identity check and the zero-velocity
	//! "no release velocity" contract are retained, and the captured value
	//! survives save -> load like the MPE capture.
	void standardMidiNoteOffVelocityIsCapturedWithoutMpe()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		track->midiPort()->setBaseVelocity( DefaultVolume );
		QVERIFY( !MpeExpression::isEnabled() );

		// MPE off, master channel 0, the finding's velocity 72.
		track->processInEvent( MidiEvent( MidiNoteOn, 0, 60, 100 ) );
		NotePlayHandle* note = track->playingNote( 60 );
		QVERIFY( note != nullptr );
		QCOMPARE( note->releaseVelocity(), -1 );
		track->processInEvent( MidiEvent( MidiNoteOff, 0, 60, 72 ) );
		QCOMPARE( note->releaseVelocity(), 72 );
		QCOMPARE( note->midiReleaseVelocity( track->midiPort()->baseVelocity() ), 72 );
		QVERIFY( track->playingNote( 60 ) == nullptr );

		// ... and the saved note reads the same velocity back.
		QDomDocument doc;
		QDomElement parent = doc.createElement( "notes" );
		QDomElement element = note->saveState( doc, parent );
		QVERIFY( element.hasAttribute( "relvel" ) );
		QCOMPARE( element.attribute( "relvel" ).toInt(), 72 );
		Note saved;
		saved.restoreState( element );
		QCOMPARE( saved.midiReleaseVelocity( track->midiPort()->baseVelocity() ), 72 );

		// MPE on, but the master channel is not a member channel: captured.
		MpeExpression::setEnabled( true );
		track->processInEvent( MidiEvent( MidiNoteOn, 0, 61, 100 ) );
		NotePlayHandle* master = track->playingNote( 61 );
		QVERIFY( master != nullptr );
		track->processInEvent( MidiEvent( MidiNoteOff, 0, 61, 80 ) );
		QCOMPARE( master->releaseVelocity(), 80 );
		MpeExpression::setEnabled( false );

		// Velocity 0 still means "no release velocity to report".
		track->processInEvent( MidiEvent( MidiNoteOn, 0, 62, 100 ) );
		NotePlayHandle* zero = track->playingNote( 62 );
		QVERIFY( zero != nullptr );
		track->processInEvent( MidiEvent( MidiNoteOff, 0, 62, 0 ) );
		QCOMPARE( zero->releaseVelocity(), -1 );
		QCOMPARE( zero->midiReleaseVelocity( track->midiPort()->baseVelocity() ), 0 );

		// A note-off on another channel releases the key but stamps nothing:
		// the velocity belongs to the note on its own channel only.
		track->processInEvent( MidiEvent( MidiNoteOn, 0, 63, 100 ) );
		NotePlayHandle* wrongChannel = track->playingNote( 63 );
		QVERIFY( wrongChannel != nullptr );
		track->processInEvent( MidiEvent( MidiNoteOff, 1, 63, 90 ) );
		QCOMPARE( wrongChannel->releaseVelocity(), -1 );

		song->clearProject();
	}

	//! (review r1) Q050-039: the same capture at the port's DEFAULT base
	//! velocity (63), where one velocity step is 1.587 note-volume units: the
	//! velocity that arrived must be what the handle, the saved note and
	//! midiReleaseVelocity() all read back, with nothing set to 100 to make
	//! the scales agree.
	void noteOffVelocityIsExactAtTheDefaultBaseVelocity()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );

		// The premise of this slot, named: the port is at the base velocity
		// MidiPort's model is born with, and this slot does not touch it.
		QCOMPARE( track->midiPort()->baseVelocity(), MidiMaxVelocity / 2 );

		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 3;
		constexpr int kVelocity = 96;
		// The note-volume value the capture stores for 96 at base velocity 63:
		// 96 * 100 / 63 = 152.38, rounded to 152. Pinned so the exactness
		// assertions below say which conversion they are holding to.
		constexpr int kStored = 152;

		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, 60, 100 ) );
		NotePlayHandle* note = track->playingNote( 60 );
		QVERIFY( note != nullptr );

		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, 60, kVelocity ) );

		// The stored value, and the velocity it reads back as: exactly the
		// one the note-off carried, at the default base velocity.
		QCOMPARE( note->releaseVelocity(), kStored );
		QCOMPARE( note->midiReleaseVelocity( track->midiPort()->baseVelocity() ), kVelocity );

		// ... and the saved note keeps it: save -> load stores the volume
		// value, which still reads back as the velocity that arrived.
		QDomDocument doc;
		QDomElement parent = doc.createElement( "notes" );
		QDomElement element = note->saveState( doc, parent );
		QVERIFY( element.hasAttribute( "relvel" ) );
		QCOMPARE( element.attribute( "relvel" ).toInt(), kStored );
		Note saved;
		saved.restoreState( element );
		QCOMPARE( saved.releaseVelocity(), kStored );
		QCOMPARE( saved.midiReleaseVelocity( track->midiPort()->baseVelocity() ), kVelocity );

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

	//! (review r1) Q050-039: capture (Note::releaseVelocityFromMidi) and
	//! playback (Note::midiReleaseVelocity) are exact inverses for EVERY
	//! velocity the volume scale can name at the two base velocities this
	//! unit runs at - the port's default (63) and the scale's default (100) -
	//! so no other velocity hides the rounding the 96 in the slots above
	//! depends on.
	void releaseVelocityRoundTripsAtEveryRepresentableVelocity()
	{
		using namespace lmms;

		const int bases[] = { MidiMaxVelocity / 2, DefaultVolume };
		for( const int base : bases )
		{
			// The volume scale (0..200) names velocities up to twice the base
			// velocity, so at 63 MIDI's 127 saturates to it and only 0..126
			// can round-trip.
			const int top = std::min( MidiMaxVelocity,
				static_cast<int>( MaxVolume ) * base / DefaultVolume );
			for( int velocity = 1; velocity <= top; ++velocity )
			{
				Note note;
				note.setReleaseVelocity( Note::releaseVelocityFromMidi( velocity, base ) );
				QCOMPARE( note.midiReleaseVelocity( base ), velocity );
			}
		}
	}

	//! A zero base velocity is invalid but must not reach an integer divide by zero.
	void releaseVelocityFromMidiHandlesZeroBaseVelocity()
	{
		using namespace lmms;
		QCOMPARE( Note::releaseVelocityFromMidi( 96, 0 ), 0 );
	}

	//! Cluster 3192: the input side writes no note field at all - the capture is published for the
	//! render thread, so the value a period reads is never written by the thread that delivered
	//! the MIDI event (round-1 review: the guarded version waited, and wrote through a pointer it
	//! had read before the wait).
	void liveExpressionIsNotWrittenByTheInputThread()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 5;
		constexpr int kKey = 62;
		std::vector<SampleFrame> period( Engine::audioEngine()->framesPerPeriod(),
			SampleFrame( 0.f, 0.f ) );

		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		NotePlayHandle* note = track->playingNote( kKey );
		QVERIFY( note != nullptr );

		track->processInEvent( MidiEvent( MidiPitchBend, kMemberChannel, 12288 ) );
		track->processInEvent( MidiEvent( MidiChannelPressure, kMemberChannel, 64 ) );
		track->processInEvent( MidiEvent( MidiControlChange, kMemberChannel, MpeTimbreController, 32 ) );

		// The delivery wrote nothing: the handle still carries what it was born with.
		QCOMPARE( note->mpePitchCents(), 0 );
		QCOMPARE( note->mpePressure(), 0 );
		QCOMPARE( note->mpeTimbre(), 0 );

		// The note's own period is where the published capture reaches it.
		renderOnePeriodOf( note, period );
		QCOMPARE( note->mpePitchCents(), 2400 );
		QCOMPARE( note->mpePressure(), 64 );
		QCOMPARE( note->mpeTimbre(), 32 );

		// Cluster new-p9-298: once the last note on the channel ends, its
		// expression returns to neutral, so a later note on the same channel
		// is born neutral - and stays neutral on its first period, which is
		// where a stale published word would resurrect the old expression.
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 0 ) );
		QVERIFY( track->mpeExpression().current( kMemberChannel ).isNeutral() );
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		NotePlayHandle* again = track->playingNote( kKey );
		QVERIFY( again != nullptr );
		QCOMPARE( again->mpePitchCents(), 0 );
		QCOMPARE( again->mpePressure(), 0 );
		QCOMPARE( again->mpeTimbre(), 0 );
		renderOnePeriodOf( again, period );
		QCOMPARE( again->mpePitchCents(), 0 );
		QCOMPARE( again->mpePressure(), 0 );
		QCOMPARE( again->mpeTimbre(), 0 );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 0 ) );

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

	//! Cluster new-p9-298: expression captured on one note must not be born
	//! into the next note on the same member channel. The released note
	//! keeps the expression it had at its note-off; the next note starts
	//! neutral at birth and stays neutral through its first period (where
	//! the published live word is applied). A bend sent while the channel
	//! is idle - after that note-off - still seeds the following note.
	void expressionDoesNotCarryToTheNextNoteOnTheSameChannel()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 11;
		constexpr int kKey = 63;
		constexpr int kNextKey = 65;
		std::vector<SampleFrame> period( Engine::audioEngine()->framesPerPeriod(),
			SampleFrame( 0.f, 0.f ) );

		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		NotePlayHandle* note = track->playingNote( kKey );
		QVERIFY( note != nullptr );
		track->processInEvent( MidiEvent( MidiPitchBend, kMemberChannel, 12288 ) );
		track->processInEvent( MidiEvent( MidiChannelPressure, kMemberChannel, 100 ) );
		track->processInEvent( MidiEvent( MidiControlChange, kMemberChannel, MpeTimbreController, 30 ) );
		renderOnePeriodOf( note, period );
		QCOMPARE( note->mpePitchCents(), 2400 );
		QCOMPARE( note->mpePressure(), 100 );
		QCOMPARE( note->mpeTimbre(), 30 );

		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 0 ) );
		QCOMPARE( track->mpeExpression().activeNoteCount( kMemberChannel ), 0 );
		QVERIFY( track->mpeExpression().current( kMemberChannel ).isNeutral() );
		// The released note keeps what it captured.
		QCOMPARE( note->mpePitchCents(), 2400 );
		QCOMPARE( note->mpePressure(), 100 );
		QCOMPARE( note->mpeTimbre(), 30 );

		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kNextKey, 100 ) );
		NotePlayHandle* next = track->playingNote( kNextKey );
		QVERIFY( next != nullptr );
		QCOMPARE( next->mpePitchCents(), 0 );
		QCOMPARE( next->mpePressure(), 0 );
		QCOMPARE( next->mpeTimbre(), 0 );
		renderOnePeriodOf( next, period );
		QCOMPARE( next->mpePitchCents(), 0 );
		QCOMPARE( next->mpePressure(), 0 );
		QCOMPARE( next->mpeTimbre(), 0 );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kNextKey, 0 ) );

		// A bend sent while the channel is idle (after the note-off above)
		// is that channel's current gesture and seeds the next note.
		track->processInEvent( MidiEvent( MidiPitchBend, kMemberChannel, 4096 ) );
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		NotePlayHandle* seeded = track->playingNote( kKey );
		QVERIFY( seeded != nullptr );
		QCOMPARE( seeded->mpePitchCents(), -2400 );
		renderOnePeriodOf( seeded, period );
		QCOMPARE( seeded->mpePitchCents(), -2400 );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 0 ) );

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

	//! Cluster 3192: a live MPE update crosses from the thread that delivered it to the render
	//! thread through the track's published snapshot - never by writing the note handle from the
	//! input side. The JACK backend dispatches MIDI from its audio callback BEFORE the render
	//! owner scope is entered (src/core/audio/AudioJack.cpp:442 dispatch, :476 render), so the
	//! input path may not wait for the engine's model lock, and it may not reach into a handle the
	//! render thread can retire. Drives the pitch axis, channel pressure, CC74 and the note-off's
	//! release velocity, and covers note retirement.
	void liveExpressionReachesTheNoteOnTheRenderThread()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		// The note's volume scale and the MIDI velocity scale agree, so the captured release
		// velocity below is exactly the velocity the note-off carries (as in the slots above).
		track->midiPort()->setBaseVelocity( DefaultVolume );
		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 4;
		constexpr int kKey = 60;
		std::vector<SampleFrame> period( Engine::audioEngine()->framesPerPeriod(),
			SampleFrame( 0.f, 0.f ) );

		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		NotePlayHandle* note = track->playingNote( kKey );
		QVERIFY( note != nullptr );
		QCOMPARE( note->mpePitchCents(), 0 );

		// ---- (1) callback delivery. Pitch, pressure and CC74 arrive while another thread holds
		// the model the way a render period (or any control-thread edit) does: the delivery must
		// complete without waiting, and without allocating.
		std::atomic<bool> delivered{ false };
		bool completedWhileModelHeld = false;
		int waitersSeen = 0;
		{
			std::thread callback;
			{
				const auto modelOwner = Engine::audioEngine()->requestChangesGuard();
				callback = std::thread( [track, &delivered] {
					// The backend audio callback: AudioJack::processCallback dispatches MIDI here.
					const RealtimeScope callbackScope;
					track->processInEvent( MidiEvent( MidiPitchBend, kMemberChannel, 12288 ) );
					track->processInEvent( MidiEvent( MidiChannelPressure, kMemberChannel, 96 ) );
					track->processInEvent( MidiEvent( MidiControlChange, kMemberChannel,
						MpeTimbreController, 44 ) );
					delivered.store( true, std::memory_order_release );
				} );
				// Decided on the events, not on a clock: the delivery either finished while the
				// model was held, or it parked in AudioEngine::requestChangeInModel().
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
				while( !delivered.load( std::memory_order_acquire )
					&& Engine::audioEngine()->modelChangeWaiters() == 0
					&& std::chrono::steady_clock::now() < deadline )
				{
				}
				completedWhileModelHeld = delivered.load( std::memory_order_acquire );
				waitersSeen = Engine::audioEngine()->modelChangeWaiters();
			}
			callback.join();
		}
		QVERIFY2( completedWhileModelHeld, "an MPE expression event delivered on the audio callback "
			"waited for the engine's model lock" );
		QCOMPARE( waitersSeen, 0 );
		QVERIFY( delivered.load( std::memory_order_acquire ) );

		// ---- (2) the delivery wrote no note field: the values cross on the note's own period.
		QCOMPARE( note->mpePitchCents(), 0 );
		QCOMPARE( note->mpePressure(), 0 );
		QCOMPARE( note->mpeTimbre(), 0 );
		renderOnePeriodOf( note, period );
		QCOMPARE( note->mpePitchCents(), 2400 );
		QCOMPARE( note->mpeExpression().pitchSemitones(), 24.f );
		QCOMPARE( note->mpePressure(), 96 );
		QCOMPARE( note->mpeTimbre(), 44 );

		// ---- (3) a period with nothing new publishes nothing: the values are stable, not re-sent.
		renderOnePeriodOf( note, period );
		QCOMPARE( note->mpePitchCents(), 2400 );
		QCOMPARE( note->mpePressure(), 96 );

		// ---- (4) the note-off's release velocity is stored on the note the guarded note-off
		// resolves (see the dedicated slots below for the threaded, retired and clip-note cases).
		QCOMPARE( note->releaseVelocity(), -1 );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 96 ) );
		QCOMPARE( note->releaseVelocity(), 96 );
		QVERIFY( track->playingNote( kKey ) == nullptr );

		// ---- (5) note retirement. With no live note on the key, a velocity delivery is handed to
		// nobody, and a later note on the same key inherits no stale velocity.
		Engine::audioEngine()->removePlayHandlesOfTypes( track, PlayHandle::Type::NotePlayHandle );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 96 ) );
		// The channel's expression is a value, not an event: the next note is born with it.
		track->processInEvent( MidiEvent( MidiPitchBend, kMemberChannel, 4096 ) );
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		NotePlayHandle* next = track->playingNote( kKey );
		QVERIFY( next != nullptr );
		QCOMPARE( next->mpePitchCents(), -2400 );
		renderOnePeriodOf( next, period );
		QCOMPARE( next->mpePitchCents(), -2400 );
		QCOMPARE( next->releaseVelocity(), -1 );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 0 ) );
		QCOMPARE( next->releaseVelocity(), -1 );

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

	//! Cluster 3192 (round 3): a released note keeps the expression it had at its note-off through
	//! its release tail, as it did when the input path wrote only the notes still held on their
	//! key. The render thread applies the published capture to held notes only.
	void releasedNoteKeepsItsExpressionThroughTheReleaseTail()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 6;
		constexpr int kKey = 61;
		std::vector<SampleFrame> period( Engine::audioEngine()->framesPerPeriod(),
			SampleFrame( 0.f, 0.f ) );

		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		NotePlayHandle* note = track->playingNote( kKey );
		QVERIFY( note != nullptr );
		track->processInEvent( MidiEvent( MidiPitchBend, kMemberChannel, 12288 ) );
		track->processInEvent( MidiEvent( MidiChannelPressure, kMemberChannel, 50 ) );
		renderOnePeriodOf( note, period );
		QCOMPARE( note->mpePitchCents(), 2400 );
		QCOMPARE( note->mpePressure(), 50 );

		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 0 ) );
		QVERIFY( note->isReleased() );

		// The channel keeps moving (another note's gesture, or the controller settling): the
		// released note is in its release tail and takes none of it.
		track->processInEvent( MidiEvent( MidiPitchBend, kMemberChannel, 4096 ) );
		track->processInEvent( MidiEvent( MidiChannelPressure, kMemberChannel, 100 ) );
		track->processInEvent( MidiEvent( MidiControlChange, kMemberChannel, MpeTimbreController, 77 ) );
		renderOnePeriodOf( note, period );
		QCOMPARE( note->mpePitchCents(), 2400 );
		QCOMPARE( note->mpePressure(), 50 );
		QCOMPARE( note->mpeTimbre(), 0 );

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

	//! Cluster 3192 (round 3): an MPE note-off's release velocity belongs to the live input note
	//! the note-off resolves, never to a clip note that happens to share its key and channel and
	//! ends later (the first take at this published the velocity per key for "the next note that
	//! ends", which a clip note could take).
	void releaseVelocityIsNotHandedToAClipNote()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		track->midiPort()->setBaseVelocity( DefaultVolume );
		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 7;
		constexpr int kKey = 66;

		// A clip note on the same key and channel, not started from this track's input.
		NotePlayHandle* clip = NotePlayHandleManager::acquire( track, 0,
			Engine::audioEngine()->framesPerPeriod() * 64,
			Note( TimePos( 384 ), TimePos( 0 ), kKey ), nullptr, kMemberChannel,
			NotePlayHandle::Origin::MidiClip );
		QVERIFY( clip != nullptr );
		QCOMPARE( clip->midiChannel(), kMemberChannel );

		// An input note-off arrives for a key with no live INPUT note: nobody to hand it to.
		QVERIFY( track->playingNote( kKey ) == nullptr );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 96 ) );

		clip->noteOff( 0 );
		QCOMPARE( clip->releaseVelocity(), -1 );
		NotePlayHandleManager::release( clip );

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

	//! Cluster 3192 (round 3): the release velocity of a note-off delivered on another thread is
	//! visible to the thread that joins it. The read happens after join(), which is the
	//! synchronisation point; nothing is read while the writer may still be running.
	void threadedNoteOffStoresTheReleaseVelocity()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		track->midiPort()->setBaseVelocity( DefaultVolume );
		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 8;
		constexpr int kKey = 67;
		constexpr int kVelocity = 88;

		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		NotePlayHandle* note = track->playingNote( kKey );
		QVERIFY( note != nullptr );

		std::thread writer( [track] {
			track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, kVelocity ) );
		} );
		writer.join();

		QCOMPARE( note->releaseVelocity(), kVelocity );
		QVERIFY( note->isReleased() );
		QVERIFY( track->playingNote( kKey ) == nullptr );

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

	//! Cluster 3192 (round 3): a note-off whose note is retired while the note-off waits for the
	//! engine's model lock touches no retired handle. The note is resolved UNDER the guard: the
	//! writer parks on the lock (its arrival is observed, not timed), the note is retired while the
	//! lock is held (the destructor clears the track's slot), and the writer then finds the slot
	//! empty. Also the single-threaded form: a note-off after the handle was retired.
	void noteOffAfterRetirementTouchesNoRetiredHandle()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		track->midiPort()->setBaseVelocity( DefaultVolume );
		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 9;
		constexpr int kKey = 68;

		// ---- single-threaded: retired, then note-off.
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		QVERIFY( track->playingNote( kKey ) != nullptr );
		Engine::audioEngine()->removePlayHandlesOfTypes( track, PlayHandle::Type::NotePlayHandle );
		QVERIFY( track->playingNote( kKey ) == nullptr );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 96 ) );

		// ---- threaded: the writer is parked on the model lock while the note is retired.
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kKey, 100 ) );
		QVERIFY( track->playingNote( kKey ) != nullptr );
		bool writerParked = false;
		std::thread writer;
		{
			const auto modelOwner = Engine::audioEngine()->requestChangesGuard();
			writer = std::thread( [track] {
				track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kKey, 96 ) );
			} );
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
			while( Engine::audioEngine()->modelChangeWaiters() == 0
				&& std::chrono::steady_clock::now() < deadline )
			{
			}
			writerParked = Engine::audioEngine()->modelChangeWaiters() > 0;
			// The model lock is recursive on this thread: this is the render period retiring the
			// note while the writer waits.
			Engine::audioEngine()->removePlayHandlesOfTypes( track, PlayHandle::Type::NotePlayHandle );
		}
		writer.join();
		QVERIFY2( writerParked, "the note-off did not wait for the engine's model lock" );
		QVERIFY( track->playingNote( kKey ) == nullptr );

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

	//! Cluster 3192 (round 4): a note-off for a key this track is not holding has nothing to resolve
	//! and must not take the engine's model lock. JACK dispatches MIDI from its audio callback
	//! before the render owner scope is entered (AudioJack.cpp:442 vs :476), where
	//! requestChangeInModel() does not short-circuit, so a guard here would park the callback on
	//! the control threads. The base only took it for a held key. Covers a key that never had a
	//! note (a dropped note-on: monitoring Off, a key outside the track's range) and a duplicate
	//! note-off for a note that was already released.
	void noteOffForAnUnheldKeyTakesNoModelLock()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		MpeExpression::setEnabled( true );

		constexpr int kMemberChannel = 10;
		constexpr int kNeverHeldKey = 70;
		constexpr int kReleasedKey = 71;

		// A key that held a note, released through the ordinary path: the second note-off is a
		// duplicate for an empty slot.
		track->processInEvent( MidiEvent( MidiNoteOn, kMemberChannel, kReleasedKey, 100 ) );
		QVERIFY( track->playingNote( kReleasedKey ) != nullptr );
		track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kReleasedKey, 90 ) );
		QVERIFY( track->playingNote( kReleasedKey ) == nullptr );
		QVERIFY( track->playingNote( kNeverHeldKey ) == nullptr );

		std::atomic<bool> delivered{ false };
		bool completedWhileModelHeld = false;
		int waitersSeen = 0;
		{
			std::thread callback;
			{
				const auto modelOwner = Engine::audioEngine()->requestChangesGuard();
				callback = std::thread( [track, &delivered] {
					// The backend audio callback: AudioJack::processCallback dispatches MIDI here.
					const RealtimeScope callbackScope;
					track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kNeverHeldKey, 96 ) );
					track->processInEvent( MidiEvent( MidiNoteOff, kMemberChannel, kReleasedKey, 96 ) );
					delivered.store( true, std::memory_order_release );
				} );
				// Decided on the events, not on a clock: the delivery either finished while the
				// model was held, or it parked in AudioEngine::requestChangeInModel().
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
				while( !delivered.load( std::memory_order_acquire )
					&& Engine::audioEngine()->modelChangeWaiters() == 0
					&& std::chrono::steady_clock::now() < deadline )
				{
				}
				completedWhileModelHeld = delivered.load( std::memory_order_acquire );
				waitersSeen = Engine::audioEngine()->modelChangeWaiters();
			}
			callback.join();
		}
		QVERIFY2( completedWhileModelHeld, "a note-off for a key the track does not hold waited for "
			"the engine's model lock" );
		QCOMPARE( waitersSeen, 0 );
		QVERIFY( track->playingNote( kNeverHeldKey ) == nullptr );
		QVERIFY( track->playingNote( kReleasedKey ) == nullptr );

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

	//! Cluster 2268: MPE capture belongs to the live controller. The track's own MIDI CC rack
	//! sends its knobs as INTERNAL events (processCCEvent -> processInEvent with
	//! MidiEvent::Source::Internal, src/tracks/InstrumentTrack.cpp:346-359) precisely so the
	//! instrument - and the project export - receive them. On a member channel the capture took
	//! a CC74 as the sounding note's timbre and returned before the instrument, so the rack knob
	//! never arrived. It is captured only for external input now.
	void internalCc74OnAMemberChannelStillReachesTheInstrument()
	{
		using namespace lmms;

		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, song ) );
		QVERIFY( track != nullptr );
		// The rack sends on the port's real output channel (processCCEvent), so point that at a
		// member channel: wire channel 1, the MPE master being 0.
		track->midiPort()->setOutputChannel( 2 );
		MpeExpression::setEnabled( true );
		std::vector<SampleFrame> period( Engine::audioEngine()->framesPerPeriod(),
			SampleFrame( 0.f, 0.f ) );

		{
			MidiRecordingProbeInstall probe( *track );

			// (a) The controller's own CC74 on the member channel IS the note's timbre: captured,
			// and not handed to the instrument. The baseline the rack blocks are measured against.
			track->processInEvent( MidiEvent( MidiControlChange, 1, MpeTimbreController, 32 ) );
			QCOMPARE( track->mpeExpression().current( 1 ).timbre, 32 );
			QCOMPARE( controlChangeCount( probe.probe(), MpeTimbreController ), 0 );

			// (b) The rack's own knob on the same channel. The instrument must be handed it, and
			// the capture - the per-note timbre the controller owns - must not move.
			track->m_midiCCEnable->setValue( true );
			const int beforeRackKnob = controlChangeCount( probe.probe(), MpeTimbreController );
			track->midiCCModel( MpeTimbreController )->setValue( 64 );
			QCOMPARE( controlChangeCount( probe.probe(), MpeTimbreController ),
				beforeRackKnob + 1 );
			QCOMPARE( lastControlChangeValue( probe.probe(), MpeTimbreController ), 64 );
			QCOMPARE( lastControlChangeChannel( probe.probe(), MpeTimbreController ), 1 );
			const MidiEvent* const delivered = lastControlChange( probe.probe(), MpeTimbreController );
			QVERIFY( delivered != nullptr );
			QVERIFY( delivered->source() == MidiEvent::Source::Internal );
			QCOMPARE( track->mpeExpression().current( 1 ).timbre, 32 );

			// ... and a rack knob that is not the timbre controller was never captured at all.
			track->midiCCModel( 1 )->setValue( 20 );
			QCOMPARE( controlChangeCount( probe.probe(), 1 ), 1 );
			QCOMPARE( lastControlChangeValue( probe.probe(), 1 ), 20 );

			// (c) A note the controller holds on that channel is not re-stamped by the rack knob:
			// it keeps the timbre the controller sent for it, before and after a render period.
			track->processInEvent( MidiEvent( MidiNoteOn, 1, 60, 100 ) );
			NotePlayHandle* const note = track->playingNote( 60 );
			QVERIFY( note != nullptr );
			QCOMPARE( note->mpeTimbre(), 32 );
			const int whileHeld = controlChangeCount( probe.probe(), MpeTimbreController );
			track->midiCCModel( MpeTimbreController )->setValue( 5 );
			QCOMPARE( controlChangeCount( probe.probe(), MpeTimbreController ), whileHeld + 1 );
			QCOMPARE( lastControlChangeValue( probe.probe(), MpeTimbreController ), 5 );
			renderOnePeriodOf( note, period );
			QCOMPARE( note->mpeTimbre(), 32 );
			QCOMPARE( track->mpeExpression().current( 1 ).timbre, 32 );
			track->processInEvent( MidiEvent( MidiNoteOff, 1, 60, 0 ) );

			// (d) The master channel is not a member channel, so the rack knob there was always
			// handed to the instrument: the fix leaves that path exactly as it was.
			track->midiPort()->setOutputChannel( 1 );
			const int beforeMasterKnob = controlChangeCount( probe.probe(), MpeTimbreController );
			track->midiCCModel( MpeTimbreController )->setValue( 9 );
			QCOMPARE( controlChangeCount( probe.probe(), MpeTimbreController ),
				beforeMasterKnob + 1 );
			QCOMPARE( lastControlChangeValue( probe.probe(), MpeTimbreController ), 9 );
			QCOMPARE( lastControlChangeChannel( probe.probe(), MpeTimbreController ), 0 );
		}

		MpeExpression::setEnabled( false );
		song->clearProject();
	}

private:
	//! One render period of @a note on this thread - the period the audio thread would run,
	//! which is where a published MPE update reaches the handle.
	void renderOnePeriodOf( lmms::NotePlayHandle* note, std::vector<lmms::SampleFrame>& period )
	{
		QVERIFY( note != nullptr );
		std::fill( period.begin(), period.end(), lmms::SampleFrame( 0.f, 0.f ) );
		note->play( std::span<lmms::SampleFrame>( period ) );
	}

};

QTEST_GUILESS_MAIN(MpeInputPathTest)
#include "MpeInputPathTest.moc"
