/*
 * MidiJack.h - MIDI client for Jack
 *
 * Copyright (c) 2015 Shane Ambler <develop/at/shaneware.biz>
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

#ifndef LMMS_MIDI_JACK_H
#define LMMS_MIDI_JACK_H

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_JACK
#ifndef LMMS_HAVE_WEAKJACK
#include <jack/jack.h>
#include <jack/midiport.h>
#else
#include <weak_libjack.h>
#endif

#include <QSemaphore>
#include <QThread>

#include <array>
#include <atomic>
#include <cstdint>

#include "MidiClient.h"
#include "MidiInputGate.h"
#include "MidiJackOutSchedule.h"
#include "MpscQueue.h"


namespace lmms
{

constexpr size_t JACK_MIDI_BUFFER_MAX = 64; /* events */

class AudioJack;

class MidiJack : public QThread, public MidiClientRaw
{
        Q_OBJECT
public:
	MidiJack();
	~MidiJack() override;

	jack_client_t* jackClient();

	static QString probeDevice();

	inline static QString name()
	{
		return( QT_TRANSLATE_NOOP( "MidiSetupWidget",
			"Jack-MIDI" ) );
	}

	//! Refuses later input and waits out a JackMidiRead() in flight; output keeps flowing (Q050-488).
	void stopInput() override
	{
		m_inputGate.close();
	}

#ifdef LMMS_TESTING
	int inputReadsForTesting() const noexcept { return m_inputReadsForTesting.load(); }

	/*! Cluster new-p9-570: installs a hold every JackMidiRead() runs at its start, before the gate,
	 *  so a regression can keep the process callback INSIDE the client it took while a removal runs.
	 *  Null (one relaxed load) unless a test sets a hold; absent from a build without LMMS_TESTING. */
	static void setReadHoldForTesting(void (*hold)()) noexcept;

	/*! cluster new-p9-275: what the next construction is to take as its registered ports, in
	 *  place of jack_port_register(), with no client opened and nothing activated, and -
	 *  when @a audioJack is not null - as the engine's JACK device, so the shared-audio
	 *  publication runs into a real AudioJack (which accepts the client for a test). The host may
	 *  well run a JACK server, so a test cannot rely on registration failing; this holds both the
	 *  "both ports exist" and the "no port yet" states on any box. One shot. */
	static void useStandInForNextConstruction( jack_port_t* input, jack_port_t* output, AudioJack* audioJack );

	/*! cluster new-p9-275: runs inside publishToAudioJack(), with the ports registered by then.
	 *  A test records them, so restoring the early publication - the client becoming visible to
	 *  AudioJack's process callback before its ports exist - makes the coverage fail. */
	static void setPublicationProbeForTesting( void (*probe)( void* context, jack_port_t* input, jack_port_t* output ), void* context );
#endif

	void JackMidiWrite(jack_nframes_t nframes);
	void JackMidiRead(jack_nframes_t nframes);

	/*! 0.5.0 W4: @a event, produced @a offset frames into the engine period, is written to the
	 *  JACK output port at that frame of the cycle instead of at frame 0. The MIDI path reaches it
	 *  through processOutEvent() (offset 0) until MidiPort hands the offset on (see the request in
	 *  the W4 report: MidiClient::processOutEventAt, which this then overrides). The frame is
	 *  exact when the engine period and the JACK cycle coincide (the usual setup, AudioJack); with
	 *  a different period the message keeps its place in the order of its period. */
	void processOutEventAt( const MidiEvent& event, const TimePos& time, const MidiPort* port, f_cnt_t offset ) override;


	inline static QString configSection()
	{
		return "MidiJack";
	}


protected:
	void sendByte( const unsigned char c ) override;
	//! Encodes the event with MidiClientRaw's own encoder into this thread's buffer, then queues
	//! the whole message, so two senders never interleave bytes.
	void processOutEvent( const MidiEvent& event, const TimePos& time, const MidiPort* port ) override;
	void run() override;


private:
	MidiInputGate m_inputGate;
#ifdef LMMS_TESTING
	std::atomic<int> m_inputReadsForTesting{0};
#endif
	AudioJack *m_jackAudio;
	jack_client_t *m_jackClient;
	jack_port_t *m_input_port;
	jack_port_t *m_output_port;
	uint8_t m_jack_buffer[JACK_MIDI_BUFFER_MAX * 4];

	//! Senders (the audio thread, the GUI) -> the JACK process callback. Bounded, lock-free
	//! (0.5.0 engine audit E25); each message carries its source cycle and frame (W4).
	MpscQueue<midijack::OutMessage, 1024> m_outQueue;
	std::atomic<std::uint64_t> m_outDropped{0};
	//! Current engine/JACK callback period, stamped on producer messages for deferred ordering.
	std::atomic<std::uint64_t> m_outCycleId{0};
	//! The JACK process callback's bounded list, ordered by source cycle then frame.
	std::array<midijack::OutMessage, midijack::MaxOutPerCycle> m_outCycle{};

	//! cluster new-p9-275: makes this client visible to AudioJack's process callback. Both ports
	//! must exist by the time it runs - that callback reads them from this moment on.
	void publishToAudioJack();

	void JackMidiOutEvent(uint8_t *buf, uint8_t len);
	void lock();
	void unlock();

	void getPortInfo( const QString& sPortName, int& nClient, int& nPort );

	/*! Asks the worker to leave its wait, wakes it and joins it. Idempotent, and it never
	 *  terminates the thread: the stop event returns the wait at once, and its periodic
	 *  timeout is the backstop (cluster new-p9-279). */
	void stopWorker();

	std::atomic<bool> m_quit;
	//! The worker's wait. One permit wakes it: the destructor releases it.
	QSemaphore m_stopEvent;

};


} // namespace lmms

#endif // LMMS_HAVE_JACK

#endif // LMMS_MIDI_JACK_H
