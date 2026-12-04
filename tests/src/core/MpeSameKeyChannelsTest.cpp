/*
 * MpeSameKeyChannelsTest.cpp - cluster 5078: live MIDI notes are identified by channel AND key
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

//! With MPE on, every sounding note owns a member channel, so the same key may sound on two
//! channels at once and a note-off belongs to the channel it arrived on. With MPE off the track
//! keeps its older rule: one live voice per key, whichever channel the message came on.

#include <QtTest>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "BufferManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Midi.h"
#include "MidiEvent.h"
#include "MpeExpression.h"
#include "NotePlayHandle.h"
#include "Song.h"
#include "Track.h"

namespace
{
constexpr int kKey = 60;
constexpr int kFirstChannel = 1;
constexpr int kSecondChannel = 2;
}

class MpeSameKeyChannelsTest : public QObject
{
	Q_OBJECT

private:
	lmms::InstrumentTrack* m_track = nullptr;

	void noteOn( int channel )
	{
		m_track->processInEvent( lmms::MidiEvent( lmms::MidiNoteOn, channel, kKey, 100 ) );
	}

	void noteOff( int channel )
	{
		m_track->processInEvent( lmms::MidiEvent( lmms::MidiNoteOff, channel, kKey, 64 ) );
	}

	//! The held note on kKey must be a live, unreleased note of \a channel.
	void expectHeldOn( int channel )
	{
		lmms::NotePlayHandle* note = m_track->playingNote( kKey );
		QVERIFY( note != nullptr );
		QCOMPARE( note->midiChannel(), channel );
		QVERIFY( !note->isReleased() );
	}

private slots:
	void initTestCase()
	{
		using namespace lmms;
		Engine::init( true );
		Engine::audioEngine()->audioDev()->stopProcessing();
		BufferManager::init( Engine::audioEngine()->framesPerPeriod() );
		NotePlayHandleManager::init();
		QVERIFY( !MpeExpression::isEnabled() );
	}

	void init()
	{
		using namespace lmms;
		Song* song = Engine::getSong();
		song->clearProject();
		m_track = dynamic_cast<InstrumentTrack*>( Track::create( Track::Type::Instrument, song ) );
		QVERIFY( m_track != nullptr );
	}

	void cleanup()
	{
		lmms::MpeExpression::setEnabled( false );
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		MpeExpression::setEnabled( false );
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	//! The second channel's note-on is not dropped: it outlives the first channel's release.
	void secondChannelVoiceIsNotDropped()
	{
		lmms::MpeExpression::setEnabled( true );
		noteOn( kFirstChannel );
		noteOn( kSecondChannel );
		expectHeldOn( kFirstChannel );

		noteOff( kFirstChannel );
		expectHeldOn( kSecondChannel );

		noteOff( kSecondChannel );
		QVERIFY( m_track->playingNote( kKey ) == nullptr );
	}

	//! A note-off on the second channel releases only the second channel's voice.
	void noteOffOnOtherChannelLeavesTheFirstVoice()
	{
		lmms::MpeExpression::setEnabled( true );
		noteOn( kFirstChannel );
		noteOn( kSecondChannel );

		noteOff( kSecondChannel );
		expectHeldOn( kFirstChannel );

		noteOff( kFirstChannel );
		QVERIFY( m_track->playingNote( kKey ) == nullptr );
	}

	//! A note-off on a channel that holds nothing on the key releases nothing.
	void noteOffOnIdleChannelReleasesNothing()
	{
		lmms::MpeExpression::setEnabled( true );
		noteOn( kFirstChannel );
		noteOff( kSecondChannel );
		expectHeldOn( kFirstChannel );
	}

	//! A note that started while MPE was on is still released after MPE is switched off.
	void noteStartedUnderMpeIsReleasedAfterMpeIsOff()
	{
		lmms::MpeExpression::setEnabled( true );
		noteOn( kSecondChannel );
		lmms::MpeExpression::setEnabled( false );
		noteOff( kSecondChannel );
		QVERIFY( m_track->playingNote( kKey ) == nullptr );
	}

	//! MPE off keeps the old rule: one voice per key, and any channel's note-off releases it.
	void withMpeOffOneVoicePerKeyAsBefore()
	{
		noteOn( kFirstChannel );
		noteOn( kSecondChannel );
		expectHeldOn( kFirstChannel );

		noteOff( kSecondChannel );
		QVERIFY( m_track->playingNote( kKey ) == nullptr );
	}
};

QTEST_GUILESS_MAIN( MpeSameKeyChannelsTest )
#include "MpeSameKeyChannelsTest.moc"
