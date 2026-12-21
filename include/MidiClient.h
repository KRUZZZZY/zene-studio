/*
 * MidiClient.h - base-class for MIDI clients like ALSA-sequencer-client
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_MIDI_CLIENT_H
#define LMMS_MIDI_CLIENT_H

#include <QStringList>
#include <mutex>
#include <vector>


#include "MidiEvent.h"
#include "MidiReconnect.h"
#include "RetroMidiCapture.h"

class QObject;


namespace lmms
{

class MidiPort;
class TimePos;


// base-class for all MIDI-clients
class MidiClient
{
public:
	MidiClient():
		m_reconnect( this )
	{
	}

	virtual ~MidiClient();

	// to be implemented by sub-classes
	virtual void processOutEvent( const MidiEvent & _me,
						const TimePos & _time,
						const MidiPort * _port ) = 0;

	//! 0.5.0 W4: @a event, produced @a offset frames into the engine period. A client that can
	//! place an event inside its output cycle overrides this (MidiJack); every other client sends
	//! it exactly as processOutEvent() does, so their output is unchanged.
	virtual void processOutEventAt( const MidiEvent& event, const TimePos& time, const MidiPort* port, f_cnt_t offset )
	{
		(void) offset;
		processOutEvent( event, time, port );
	}

	/*! Q050-277: sends @a event on @a port from a thread that is NOT the audio thread (the MIDI clock's capture sender),
	 *  merged into this client's output WITHOUT becoming a second producer of whatever the audio thread feeds through
	 *  processOutEvent(). Callers are serialized by a mutex the audio thread never takes, so whatever a client does in
	 *  processNonAudioOutEvent() has exactly one non-audio producer at a time. False: the client refused it (its
	 *  off-audio queue is full, or it cannot carry this event beside the audio thread's); nothing was sent and the
	 *  caller may retry. May lock and wait: never call it from the audio thread. */
	bool sendFromNonAudioThread( const MidiEvent& event, const MidiPort* port );

	// inheriting classes can re-implement this for being able to update
	// their internal port-structures etc.
	virtual void applyPortMode( MidiPort * _port );
	virtual void applyPortName( MidiPort * _port );

	virtual void addPort( MidiPort * _port );

	// re-implemented methods HAVE to call removePort() of base-class!!
	virtual void removePort( MidiPort * _port );


	// returns whether client works with raw-MIDI, only needs to be
	// re-implemented by MidiClientRaw for returning true
	virtual bool isRaw() const
	{
		return false;
	}

	//! Whether this client can carry output to a DEVICE at all (cluster new-p10-241).
	/*! True for every client that writes somewhere: a sequencer, a raw device, JACK.
	 *  MidiDummy - the engine's fallback when no MIDI backend can be opened - overrides
	 *  it to false, because its sendByte() discards what it is handed and it has no
	 *  device behind it. A consumer that reports whether output is possible
	 *  (MidiClock::masterPortReady) has to ask this rather than isRaw(), which the dummy
	 *  shares with the device-backed raw clients. */
	virtual bool hasOutputDevice() const
	{
		return true;
	}

	// if not raw-client, return all readable/writable ports
	virtual QStringList readablePorts() const
	{
		return QStringList();
	}
	virtual QStringList writablePorts() const
	{
		return QStringList();
	}

	// return name of port which specified MIDI event came from
	virtual QString sourcePortName( const MidiEvent & ) const
	{
		return QString();
	}


	// (un)subscribe given MidiPort to/from destination-port
	virtual void subscribeReadablePort( MidiPort * _port,
						const QString & _dest,
						bool _subscribe = true );
	virtual void subscribeWritablePort( MidiPort * _port,
						const QString & _dest,
						bool _subscribe = true );

	//! Whether the subscription between \a _port and the port named
	//! \a _portName still exists in this backend (cluster new-p12-129).
	/*!
	 * The port LIST cannot answer this: a device that unplugs and replugs
	 * between two inventory polls reappears under the very same name while
	 * the connection itself died with the old client. MidiReconnect asks
	 * this before trusting "same name, still live", so such a loss is
	 * detected independently of any name-list difference.
	 *
	 * The base answers true - "trust the list" is the previous behaviour,
	 * kept for every backend that cannot query its connections. Only
	 * MidiAlsaSeq overrides it (snd_seq_get_port_subscription()). Called
	 * from MidiReconnect::reconcile() on the thread that owns the port
	 * list, never from the audio or MIDI-receive thread.
	 */
	virtual bool subscriptionPresent( MidiPort * _port, bool _readable,
						const QString & _portName )
	{
		(void) _port;
		(void) _readable;
		(void) _portName;
		return true;
	}

	// qobject-derived classes can use this for make a slot being
	// connected to signal of non-raw-MIDI-client if port-lists change
	virtual void connectRPChanged( QObject *, const char * )
	{
	}

	virtual void connectWPChanged( QObject *, const char * )
	{
	}

	//! Whether this client class PUBLISHES a port-list change at all
	//! (0.3.0 feature-list row 18, OWNER-31 item 7).
	/*!
	 * \c true only for a client that re-reads its port inventory on its own and
	 * acts when it differs - MidiAlsaSeq's one-second poll of the sequencer's
	 * client and port tables, and MidiWinMM's two-second poll of the WinMM
	 * device list (cluster new-p14-180). It is the engine's own answer to "does
	 * this backend expose hotplug notice", so a backend whose changes this build
	 * does not consume cannot be reported as one that does: the base returns
	 * false and no other client class in this build overrides it.
	 */
	virtual bool noticesPortChanges() const
	{
		return false;
	}

	//! Stops delivering input to the ports (Q050-488). When it returns, no input
	//! dispatch is in flight and none can start, so the ports may be destroyed.
	//! Idempotent. Engine::destroy() calls it before the project's tracks - the
	//! owners of the ports - are cleared. Output keeps working. The base does
	//! nothing: a client with no input has nothing to stop. Clients with a worker
	//! join it (MidiAlsaRaw, MidiAlsaSeq); clients called back on a foreign thread
	//! close a MidiInputGate (MidiJack, MidiWinMM, MidiApple). MidiOss and MidiSndio
	//! are being retired (Q050-479) and still stop only in their destructors.
	virtual void stopInput()
	{
	}

	//! Number of realtime MIDI output events refused by this client queue.
	virtual std::uint64_t outputQueueOverflowCount() const noexcept
	{
		return 0;
	}

	//! This client's controller-assignment memory (include/MidiReconnect.h).
	/*!
	 * Every MidiPort registers its subscriptions here through
	 * MidiPort::subscribeReadablePort/subscribeWritablePort, and a client that
	 * notices port changes calls reconnect().reconcile() after publishing them,
	 * which is what re-establishes an assignment whose device came back.
	 */
	MidiReconnect& reconnect()
	{
		return m_reconnect;
	}

	const MidiReconnect& reconnect() const
	{
		return m_reconnect;
	}

	// tries to open either MIDI-driver from config-file or (if it fails)
	// any other working
	static MidiClient * openMidiClient();

	// Retrospective MIDI capture (owner item 14, docs/MIDI-RETRO-CAPTURE.md):
	// one bounded recent-event ring for this client, off by default. The client's
	// own receive paths record into it (MidiClientRaw::processParsedEvent() and
	// MidiAlsaSeq::run()); the GUI/control thread reads it.
	RetroMidiCapture& retroCapture()
	{
		return m_retroCapture;
	}

	const RetroMidiCapture& retroCapture() const
	{
		return m_retroCapture;
	}

protected:
	/*! The client half of sendFromNonAudioThread(), called with its mutex held (one caller at a time, never the audio
	 *  thread). The base hands the event to processOutEvent(): right for a client whose processOutEvent() is safe beside
	 *  the audio thread's own calls because it ends in a thread-safe system call and only READS its port maps - Core MIDI
	 *  (MIDISend) and WinMM (midiOutShortMsg). A client that queues the off-audio event beside the audio path
	 *  (MidiAlsaSeq) overrides it with a second queue its one consumer also drains; MidiClientRaw narrows it to the
	 *  one-byte System Real-Time messages, the only ones a raw byte stream can carry from a second thread. */
	virtual bool processNonAudioOutEvent( const MidiEvent& event, const MidiPort* port );

	std::vector<MidiPort *> m_midiPorts;

	RetroMidiCapture m_retroCapture;

	//! The controller-assignment memory (0.3.0 row 18): the identity of every
	//! port this client's MidiPorts are subscribed to, so a device that is
	//! unplugged and replugged at a NEW sequencer address is re-attached.
	MidiReconnect m_reconnect;

private:
	//! Serializes sendFromNonAudioThread() (Q050-277). Never taken by the audio thread.
	std::mutex m_nonAudioOutMutex;

} ;




const uint32_t RAW_MIDI_PARSE_BUF_SIZE = 16;


class MidiClientRaw : public MidiClient
{
public:
	MidiClientRaw() = default;
	~MidiClientRaw() override = default;

	// we are raw-clients for sure!
	bool isRaw() const override
	{
		return true;
	}


protected:
	// generic raw-MIDI-parser which generates appropriate MIDI-events
	void parseData( const unsigned char c );

	// to be implemented by actual client-implementation
	virtual void sendByte( const unsigned char c ) = 0;

	// the raw encoder: one event as its bytes through sendByte(). Protected (0.5.0) so a client
	// can wrap it - MidiJack assembles the bytes into whole messages for its JACK output port.
	void processOutEvent( const MidiEvent& event, const TimePos& time, const MidiPort* port ) override;

	/*! Q050-277: only a one-byte System Real-Time message (0xF8..0xFF: the clock's pulse, START, CONTINUE, STOP) is
	 *  sent from a second thread. MIDI 1.0 lets such a byte stand anywhere in a stream, even between the bytes of
	 *  another message, and each client writes it as one unit - MidiOss/MidiSndio one write() of one byte into a pipe
	 *  (atomic below PIPE_BUF), MidiAlsaRaw one message on its multi-producer output queue (cluster new-p12-118: it
	 *  was one snd_rawmidi_write() of one byte, on the calling thread), MidiJack one message on its
	 *  multi-producer queue - so it cannot split or corrupt what the audio thread is sending. Anything longer is refused. */
	bool processNonAudioOutEvent( const MidiEvent& event, const MidiPort* port ) override;


private:
	// this does MIDI-event-process
	void processParsedEvent();

	// small helper function returning length of a certain event - this
	// is necessary for parsing raw-MIDI-data
	static int eventLength( const unsigned char event );


	// data being used for parsing
	struct midiParserData
	{
		/* Initialised HERE, and not only for the three system-common fields
		 * below: this struct has no constructor, MidiClientRaw's is defaulted
		 * and nothing else zeroes this parser state, so a field left without
		 * an initialiser kept whatever the client's memory held. A raw device
		 * that is opened in the middle of another device's message delivers a
		 * DATA byte first, and parseData() then reads m_status to decide
		 * whether that byte belongs to an event: with m_status left over it
		 * assembled an event out of the leftover channel, byte counter and
		 * payload instead of discarding the byte. Zero is the parser's own
		 * "no event in progress" state (parseData() tests it, and every status
		 * byte it stores is non-zero). Held by
		 * tests/src/core/MidiClockTest.cpp::aFreshParserDiscardsALeadingDataByte. */
		uint8_t m_status = 0;	// identifies the type of event, that
					// is currently received ('Noteon',
					// 'Pitch Bend' etc).
		uint8_t m_channel = 0;	// The channel of the event that is
					// received (in case of a channel event)
		uint32_t m_bytes = 0;		// How many bytes have been read for
					// the current event?
		uint32_t m_bytesTotal = 0;	// How many bytes does the current
					// event type include?
		uint32_t m_buffer[RAW_MIDI_PARSE_BUF_SIZE] = {};
					// buffer for incoming data
		MidiEvent m_midiEvent;	// midi-event
		/* System-common assembly (0.3.0, the `clock.*` group's slave half).
		 * A TIME CODE (0xF1) carries one 7-bit payload byte and a SONG
		 * POSITION (0xF2) carries two, and both must be reassembled before
		 * they mean anything: before this, the parser cancelled running status
		 * and dropped them, so a position pointer could not reach the engine.
		 * m_commonStatus is 0 when no common message is pending, and it is
		 * CANCELLED by any status byte - which is what the MIDI spec says to do
		 * with a message that is interrupted. Initialised here rather than
		 * trusted: this struct has no constructor and the pre-existing fields
		 * are not zeroed anywhere. */
		uint8_t m_commonStatus = 0;
		uint8_t m_commonBytes = 0;	// payload bytes still expected
		uint8_t m_commonBuffer[2] = {0, 0};
	} m_midiParseData;

	//! Begin (or abandon) a system-common message for \a status. A status other
	//! than TimeCode/SongPosition, or any message this parser has no consumer
	//! for, is discarded with no state left behind.
	void beginSystemCommon( unsigned char status );
	//! Feed one payload byte to the pending system-common message and dispatch
	//! it once its payload is complete.
	void consumeSystemCommon( unsigned char data );

} ;

} // namespace lmms

#endif // LMMS_MIDI_CLIENT_H
