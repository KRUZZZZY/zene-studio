/*
 * MidiClient.cpp - base-class for MIDI-clients like ALSA-sequencer-client
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * This file partly contains code from Fluidsynth, Peter Hanappe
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

#include "MidiClient.h"

#include <array>

#include "MidiLearn.h"
#include "MidiClock.h"
#include "MidiPort.h"
#include "TimePos.h"

namespace lmms
{

MidiClient::~MidiClient()
{
	//TODO: noteOffAll(); / clear all ports
	for (MidiPort* port : m_midiPorts)
	{
		port->invalidateCilent();
	}
}




bool MidiClient::sendFromNonAudioThread( const MidiEvent& event, const MidiPort* port )
{
	std::lock_guard<std::mutex> lock( m_nonAudioOutMutex );
	return processNonAudioOutEvent( event, port );
}




bool MidiClient::processNonAudioOutEvent( const MidiEvent& event, const MidiPort* port )
{
	processOutEvent( event, TimePos(), port );
	return true;
}




bool MidiClientRaw::processNonAudioOutEvent( const MidiEvent& event, const MidiPort* port )
{
	switch( event.type() )
	{
		case MidiSync:
		case MidiStart:
		case MidiContinue:
		case MidiStop:
			processOutEvent( event, TimePos(), port );
			return true;
		default:
			return false;
	}
}




void MidiClient::applyPortMode( MidiPort* )
{
}




void MidiClient::applyPortName( MidiPort* )
{
}




void MidiClient::addPort( MidiPort* port )
{
	// A port registers itself once, from its constructor. A second add of the
	// same pointer would strand a duplicate entry that the destructor's single
	// removePort cannot pair with, leaving ~MidiClient to touch freed memory
	// (new-p21-239). Refuse the duplicate so add/remove stay one-to-one.
	if( std::find( m_midiPorts.begin(), m_midiPorts.end(), port ) == m_midiPorts.end() )
	{
		m_midiPorts.push_back( port );
	}
}




void MidiClient::removePort( MidiPort* port )
{
	if( ! port )
	{
		return;
	}

	// Erase every entry for this port, not just the first: a duplicate left
	// by an older double-add must not dangle for ~MidiClient to touch
	// (new-p21-239). Subclass overrides still dispatch here unchanged.
	m_midiPorts.erase(
		std::remove( m_midiPorts.begin(), m_midiPorts.end(), port ),
		m_midiPorts.end() );
}




void MidiClient::subscribeReadablePort( MidiPort*, const QString& , bool )
{
}




void MidiClient::subscribeWritablePort( MidiPort* , const QString& , bool )
{
}







void MidiClientRaw::parseData( const unsigned char c )
{
	/*********************************************************************/
	/* 'Process' system real-time messages                               */
	/*********************************************************************/
	/* There are not too many real-time messages that are of interest here.
	 * They can occur anywhere, even in the middle of a noteon message!
	 * Real-time range: 0xF8 .. 0xFF
	 * Note: Real-time does not affect (running) status.
	 */
	if( c >= 0xF8 )
	{
		if( c == MidiSystemReset )
		{
			/* System Reset is a real-time message too (cluster new-p18-55):
			 * dispatch it like the clock family below and leave the running
			 * status untouched, exactly as the rule at the top of this
			 * function states. Clearing m_status here discarded the next
			 * running-status message (and aborted a message the reset was
			 * interleaved into) while every other real-time byte resumed
			 * the surrounding message. */
			m_midiParseData.m_midiEvent.setType( MidiSystemReset );
			processParsedEvent();
			return;
		}
		/* SYSTEM REAL-TIME (0xF8..0xFF) - MIDI clock, transport control and
		 * active sensing (0.3.0, the `clock.*` group's slave half). The spec
		 * allows these to arrive BETWEEN the bytes of another message, so they
		 * are dispatched here and the running status is left untouched. Until
		 * this change the whole range was dropped (except a reset) and clock
		 * could not reach the engine at all. A byte outside the clock family
		 * maps to None and is counted nowhere, so 0xF9/0xFE keep behaving
		 * exactly as they did. Q050-026: the source is an EMPTY name, and that
		 * is the whole truth about a raw client: it opened ONE device, so there
		 * is nothing to tell apart, and a follower with a source chosen does not
		 * follow this (clock.get_state counts the dropped messages). A client
		 * that can name its inputs - MidiAlsaSeq - passes the sender's port. */
		MidiClock::instance()->handleInputMessage(
			midiClockMessageOfByte( c ), 0, MidiClock::nowNs(), QString() );
		return;
	}

	/*********************************************************************/
	/* 'Process' system common messages (again, just skip them)          */
	/*********************************************************************/
	/* There are no system common messages that are of interest here.
	 * System common range: 0xF0 .. 0xF7
	 */
	if( c > 0xF0 )
	{
	/* MIDI spec say: To ignore a non-real-time message, just discard all
	 * data up to the next status byte.  And our parser will ignore data
	 * that is received without a valid status.
	 * Note: system common cancels running status. */
		m_midiParseData.m_status = 0;
		beginSystemCommon( c );
		return;
	}

	/*********************************************************************/
	/* Process voice category messages:                                  */
	/*********************************************************************/
	/* Now that we have handled realtime and system common messages, only
	 * voice messages are left.
	 * Only a status byte has bit # 7 set.
	 * So no matter the status of the parser (in case we have lost sync),
	 * as soon as a byte >= 0x80 comes in, we are dealing with a status byte
	 * and start a new event.
	 */
	if( c & 0x80 )
	{
		// A status byte cancels a system-common message that was interrupted
		// before its payload was complete, exactly as it cancels running status.
		m_midiParseData.m_commonStatus = 0;
		m_midiParseData.m_commonBytes = 0;
		m_midiParseData.m_channel = c & 0x0F;
		m_midiParseData.m_status = c & 0xF0;
		/* The event consumes x bytes of data...
					(subtract 1 for the status byte) */
		m_midiParseData.m_bytesTotal = eventLength( m_midiParseData.m_status ) - 1;
		/* of which we have read 0 at this time. */
		m_midiParseData.m_bytes = 0;
		return;
	}

	/*********************************************************************/
	/* Process data                                                      */
	/*********************************************************************/
	/* A pending TIME CODE / SONG POSITION takes its payload bytes before the
	 * voice-event path can see them (0.3.0, `clock.*`): the message that owns
	 * the byte is the one that was started, not the last voice event. */
	if( m_midiParseData.m_commonBytes > 0 )
	{
		consumeSystemCommon( c );
		return;
	}

	/* If we made it this far, then the received char belongs to the data
	 * of the last event. */
	if( m_midiParseData.m_status == 0 )
	{
		/* We are not interested in the event currently received.
							Discard the data. */
		return;
	}

	/* Store the first couple of bytes */
	if( m_midiParseData.m_bytes < RAW_MIDI_PARSE_BUF_SIZE )
	{
		m_midiParseData.m_buffer[m_midiParseData.m_bytes] = c;
	}
	++m_midiParseData.m_bytes;

	/* Do we still need more data to get this event complete? */
	if( m_midiParseData.m_bytes < m_midiParseData.m_bytesTotal )
	{
		return;
	}

	/*********************************************************************/
	/* Send the event                                                    */
	/*********************************************************************/
	/* The event is ready-to-go.  About 'running status':
	 *
	 * The MIDI protocol has a built-in compression mechanism. If several
	 * similar events are sent in-a-row, for example note-ons, then the
	 * event type is only sent once. For this case, the last event type
	 * (status) is remembered.
	 * We simply keep the status as it is, just reset the parameter counter.
	 * If another status byte comes in, it will overwrite the status.
	 */
	m_midiParseData.m_midiEvent.setType(static_cast<MidiEventTypes>(m_midiParseData.m_status));
	m_midiParseData.m_midiEvent.setChannel(m_midiParseData.m_channel);
	m_midiParseData.m_bytes = 0; /* Related to running status! */
	switch (m_midiParseData.m_midiEvent.type())
	{
		case MidiNoteOff:
		case MidiNoteOn:
		case MidiKeyPressure:
			m_midiParseData.m_midiEvent.setKey(m_midiParseData.m_buffer[0]);
			m_midiParseData.m_midiEvent.setVelocity(m_midiParseData.m_buffer[1]);
			break;

		case MidiChannelPressure:
		case MidiProgramChange:
			m_midiParseData.m_midiEvent.setParam(0, m_midiParseData.m_buffer[0]);
			break;

		case MidiControlChange:
			m_midiParseData.m_midiEvent.setControllerNumber(m_midiParseData.m_buffer[0]);
			m_midiParseData.m_midiEvent.setControllerValue( m_midiParseData.m_buffer[1]);
			break;

		case MidiPitchBend:
			// Pitch-bend is transmitted with 14-bit precision.
			// Note: '|' does here the same as '+' (no common bits),
			// but might be faster
			m_midiParseData.m_midiEvent.setPitchBend((m_midiParseData.m_buffer[1] * 128) | m_midiParseData.m_buffer[0]);
			break;

		default:
			// Unlikely
			return;
	}

	processParsedEvent();
}




void MidiClientRaw::processParsedEvent()
{
	// Global MIDI learn sees the event before the ports do, so an armed learn can
	// bind a control that no MidiPort is listening to yet. No-op when unarmed.
	MidiLearn::instance()->handleMidiEvent(m_midiParseData.m_midiEvent);

	// Retrospective MIDI capture (owner item 14, docs/MIDI-RETRO-CAPTURE.md) takes
	// the same event set as MIDI learn on this path - every parsed event, before the
	// per-port loop, so an event no port is subscribed to is still recorded. A raw
	// client has no tick of its own, so the engine's per-period transport tick is
	// the stamp, and it has no ALSA address either: its source identity is the
	// default one (backend Raw, client 0, port 0), which no sequencer address can
	// equal (cluster new-p14-243). The guard is outside capture() so that while
	// nothing is armed this is one relaxed atomic load per event and the tick load
	// is not even evaluated.
	if (m_retroCapture.isArmed())
	{
		m_retroCapture.capture(m_midiParseData.m_midiEvent, RetroMidiCapture::publishedTick());
	}

	for (const auto& midiPort : m_midiPorts)
	{
		midiPort->processInEvent(m_midiParseData.m_midiEvent);
	}
}




void MidiClientRaw::beginSystemCommon( const unsigned char status )
{
	/* Only the two system-common messages the engine has a consumer for are
	 * assembled; every other one (a song select, a tune request, a sysex) is
	 * discarded here exactly as the whole range was before (0.3.0, `clock.*`). */
	m_midiParseData.m_commonStatus = 0;
	m_midiParseData.m_commonBytes = 0;
	if( status == MidiTimeCode )
	{
		m_midiParseData.m_commonStatus = status;
		m_midiParseData.m_commonBytes = 1;
	}
	else if( status == MidiSongPosition )
	{
		m_midiParseData.m_commonStatus = status;
		m_midiParseData.m_commonBytes = 2;
	}
}




void MidiClientRaw::consumeSystemCommon( const unsigned char data )
{
	const uint8_t status = m_midiParseData.m_commonStatus;
	const uint8_t remaining = m_midiParseData.m_commonBytes;
	/* The payload byte goes into the slot the completion below READS, so the
	 * slot is counted from this message's own length: index 0 then 1 for the
	 * two bytes of a song position, index 0 for the single nibble of a time
	 * code. Counting from the buffer's capacity instead (`2 - remaining`) agreed
	 * with the reader only for the two-byte message - the one-byte one wrote
	 * index 1 and was reported from index 0, i.e. as a stale byte left by an
	 * earlier song position, or as zero. */
	const uint8_t total = (status == MidiSongPosition) ? 2 : 1;
	m_midiParseData.m_commonBuffer[total - remaining] = data & 0x7F;
	m_midiParseData.m_commonBytes = static_cast<uint8_t>( remaining - 1 );
	if( m_midiParseData.m_commonBytes > 0 )
	{
		return;
	}
	m_midiParseData.m_commonStatus = 0;
	/* 0xF2 carries its position LSB-first (MIDI 1.0); a time-code quarter frame
	 * carries one nibble. Both are reported to the clock, which counts them and
	 * exposes the last value - neither moves the transport in this release
	 * (docs/KNOWN-LIMITATIONS.md states that bound). The source is empty here for
	 * the reason parseData() gives (Q050-026): this client has one input and
	 * cannot name it. */
	quint32 value = m_midiParseData.m_commonBuffer[0];
	if( midiClockMessageOfByte( status ) == MidiClockMessage::SongPosition )
	{
		value |= static_cast<quint32>( m_midiParseData.m_commonBuffer[1] ) << 7;
	}
	MidiClock::instance()->handleInputMessage(
		midiClockMessageOfByte( status ), value, MidiClock::nowNs(), QString() );
}




void MidiClientRaw::processOutEvent(const MidiEvent& event, const TimePos&, const MidiPort* port)
{
	// TODO: also evaluate _time and queue event if necessary
	switch (event.type())
	{
		case MidiNoteOn:
		case MidiNoteOff:
		case MidiKeyPressure:
			sendByte(event.type() | event.channel());
			sendByte(event.key());
			sendByte(event.velocity());
			break;

		/* A control-change is three bytes on the wire: status (0xB0 | channel),
		 * controller number, value. This is the path LED/feedback output takes
		 * BACK to a controller - `controller.feedback`, feature row 19 - and it
		 * was the `default:` warning below until that group landed: enabling
		 * feedback reached this client and produced a qWarning per write instead
		 * of a byte. The note path above is the same shape, so a raw client
		 * needs no new machinery for it. */
		case MidiControlChange:
			sendByte(MidiControlChange | event.channel());
			sendByte(event.controllerNumber());
			sendByte(event.controllerValue());
			break;

		case MidiProgramChange:
			sendByte(MidiProgramChange | event.channel());
			sendByte(event.program());
			break;

		case MidiChannelPressure:
			sendByte(MidiChannelPressure | event.channel());
			sendByte(event.channelPressure());
			break;

		case MidiPitchBend:
			sendByte(MidiPitchBend | event.channel());
			sendByte(static_cast<unsigned char>(event.pitchBend() & 0x7F));
			sendByte(static_cast<unsigned char>((event.pitchBend() >> 7) & 0x7F));
			break;

		/* The MIDI-clock family (0.3.0, the `clock.*` group's master half).
		 * These are the same raw byte path a note takes - sendByte() - because
		 * that IS this client's output: a raw client writes to its one device.
		 * They were "unhandled" (a qWarning per pulse, i.e. 24 warnings a
		 * second at 120 BPM) until this change. Note the absence of a channel
		 * here: a system real-time message has none, and OR-ing one in would
		 * make it some other message entirely. */
		case MidiSync:
		case MidiStart:
		case MidiContinue:
		case MidiStop:
			sendByte(static_cast<unsigned char>(event.type()));
			break;

		case MidiTimeCode:
			sendByte(MidiTimeCode);
			sendByte(static_cast<unsigned char>(event.param(0) & 0x7F));
			break;

		case MidiSongPosition:
			sendByte(MidiSongPosition);
			sendByte(static_cast<unsigned char>(event.param(0) & 0x7F));   // LSB first
			sendByte(static_cast<unsigned char>(event.param(1) & 0x7F));   // then MSB
			break;

		default:
			qWarning("MidiClientRaw: unhandled MIDI-event %d\n", (int)event.type());
			break;
	}
}






// Taken from Nagano Daisuke's USB-MIDI driver
static const auto REMAINS_F0F6 = std::array<unsigned char, 7>
{
	0,	/* 0xF0 */
	2,	/* 0XF1 */
	3,	/* 0XF2 */
	2,	/* 0XF3 */
	2,	/* 0XF4 (Undefined by MIDI Spec, and subject to change) */
	2,	/* 0XF5 (Undefined by MIDI Spec, and subject to change) */
	1	/* 0XF6 */
} ;

static const auto REMAINS_80E0 = std::array<unsigned char, 7>
{
	3,	/* 0x8X Note Off */
	3,	/* 0x9X Note On */
	3,	/* 0xAX Poly-key pressure */
	3,	/* 0xBX Control Change */
	2,	/* 0xCX Program Change */
	2,	/* 0xDX Channel pressure */
	3 	/* 0xEX PitchBend Change */
} ;



// Returns the length of the MIDI message starting with _event.
// Taken from Nagano Daisuke's USB-MIDI driver
int MidiClientRaw::eventLength( const unsigned char event )
{
	if ( event < 0xF0 )
	{
		return REMAINS_80E0[( ( event - 0x80 ) >> 4 ) & 0x0F];
	}
	else if ( event < 0xF7 )
	{
		return REMAINS_F0F6[event - 0xF0];
	}
	return 1;
}

} // namespace lmms
