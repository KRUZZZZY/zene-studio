/*
 * MidiJack.cpp - MIDI client for Jack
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

#include "MidiJack.h"

#include <algorithm>
#include <limits>

#ifdef LMMS_HAVE_JACK

#include <QMessageBox>

#include "AudioEngine.h"
#include "AudioJack.h"
#include "ConfigManager.h"
#include "GuiApplication.h"
#include "Engine.h"
#include "MainWindow.h"

//! The worker's wait on its stop event. A weak seam so a test can hold the wait and see
//! which semaphore it was handed and how it ended (cluster new-p9-279).
extern "C" bool zeneJackStopWait( QSemaphore*, int );

namespace lmms
{

//! How long stopWorker() waits for the worker before it says so; it then keeps waiting,
//! because the worker is only ever joined, never terminated (cluster new-p9-279).
static constexpr unsigned long StopWarnAfterMs = 2000;

/*! The worker's wait slice. The stop event wakes it at once; this bound is the backstop,
 *  so a lost wake-up can never leave the worker asleep through a close (cluster
 *  new-p9-279). */
static constexpr int StopWaitSliceMs = 1000;

/* callback functions for jack */
static int JackMidiProcessCallback(jack_nframes_t nframes, void *arg)
{
	auto jmd = (MidiJack*)arg;

	if (nframes <= 0)
		return (0);

	jmd->JackMidiRead(nframes);
	jmd->JackMidiWrite(nframes);

	return (0);
}

static void JackMidiShutdown(void *arg)
{
        //: When JACK(JACK Audio Connection Kit) disconnects, it will show the following message (title)
	QString msg_short = MidiJack::tr("JACK server down");
        //: When JACK(JACK Audio Connection Kit) disconnects, it will show the following message (dialog message)
	QString msg_long = MidiJack::tr("The JACK server seems to be shut down.");
	QMessageBox::information(gui::getGUI()->mainWindow(), msg_short, msg_long);
}

namespace
{

#ifdef LMMS_TESTING
// cluster new-p9-275: the seam behind usePortStandInForNextConstruction() below. A test cannot
// make jack_port_register() fail on demand - the host may run a JACK server - so it supplies the
// ports the constructor is to treat as registered.
jack_port_t* g_standInInput = nullptr;
jack_port_t* g_standInOutput = nullptr;
AudioJack* g_standInAudioJack = nullptr;
bool g_standInPending = false;
void (*g_publicationProbe)( void*, jack_port_t*, jack_port_t* ) = nullptr;
void* g_publicationProbeContext = nullptr;
#endif

//! True when a test installed a construction stand-in; consumes it and hands its parts back.
bool takeConstructionStandIn( jack_port_t*& input, jack_port_t*& output, AudioJack*& audioJack )
{
#ifdef LMMS_TESTING
	if( !g_standInPending ) { return false; }
	g_standInPending = false;
	input = g_standInInput;
	output = g_standInOutput;
	audioJack = g_standInAudioJack;
	return true;
#else
	(void)input;
	(void)output;
	(void)audioJack;
	return false;
#endif
}

} // namespace

MidiJack::MidiJack() :
	MidiClientRaw(),
	m_jackClient( nullptr ),
	m_input_port( nullptr ),
	m_output_port( nullptr ),
	m_quit( false )
{
	// if jack is currently used for audio then we share the connection
	// AudioJack creates and maintains the jack connection
	// and also handles the callback, we pass it our address
	// so that we can also process during the callback

	m_jackAudio = dynamic_cast<AudioJack*>(Engine::audioEngine()->audioDev());

	jack_port_t* standInInput = nullptr;
	jack_port_t* standInOutput = nullptr;
	AudioJack* standInAudioJack = nullptr;
	const bool hasStandIn = takeConstructionStandIn( standInInput, standInOutput, standInAudioJack );
	if( standInAudioJack != nullptr ) { m_jackAudio = standInAudioJack; }

	if( !hasStandIn && m_jackAudio == nullptr )
	{
		m_jackClient = jack_client_open(probeDevice().toLatin1().data(),
										JackNoStartServer, nullptr);

		if(m_jackClient)
		{
			jack_set_process_callback(m_jackClient,
							JackMidiProcessCallback, this);
			jack_on_shutdown(m_jackClient,
							JackMidiShutdown, 0);
		}
	}

	if( hasStandIn )
	{
		// cluster new-p9-275: stand-ins take the place of what the registrations below return,
		// at the same point in this constructor - which is what the publication order is held
		// against - but without a client, so a test needs no JACK server.
		m_output_port = standInOutput;
		m_input_port = standInInput;
	}
	else if( jackClient() )
	{
		// 0.5.0 (engine audit E25): MIDI out - the messages processOutEvent() queues are
		// written to this port by JackMidiWrite() in the JACK process callback.
		m_output_port = jack_port_register(
				jackClient(), "MIDI out", JACK_DEFAULT_MIDI_TYPE,
				JackPortIsOutput, 0);

		m_input_port = jack_port_register(
				jackClient(), "MIDI in", JACK_DEFAULT_MIDI_TYPE,
				JackPortIsInput, 0);

		if(jack_activate(jackClient()) == 0 )
		{
			// only start thread, if we have an active jack client.
			start( QThread::LowPriority );
		}
	}

	// cluster new-p9-275: last, so AudioJack's process callback cannot reach a port that is not
	// there yet. The destructor has always had the matching order - removeMidiClient() first,
	// then unregister.
	publishToAudioJack();
}

void MidiJack::publishToAudioJack()
{
#ifdef LMMS_TESTING
	if( g_publicationProbe != nullptr )
	{
		g_publicationProbe( g_publicationProbeContext, m_input_port, m_output_port );
	}
#endif
	if( m_jackAudio != nullptr )
	{
		// if a jack connection has been created for audio we use that
		m_jackAudio->addMidiClient( this );
	}
}

#ifdef LMMS_TESTING
void MidiJack::useStandInForNextConstruction( jack_port_t* input, jack_port_t* output, AudioJack* audioJack )
{
	g_standInInput = input;
	g_standInOutput = output;
	g_standInAudioJack = audioJack;
	g_standInPending = true;
}

void MidiJack::setPublicationProbeForTesting( void (*probe)( void*, jack_port_t*, jack_port_t* ), void* context )
{
	g_publicationProbe = probe;
	g_publicationProbeContext = context;
}
#endif

MidiJack::~MidiJack()
{
	if(jackClient())
	{
		if (m_jackAudio) {
			// remove ourselves first (atomically), so we will not get called again
			m_jackAudio->removeMidiClient();
		}

		if( jack_port_unregister( jackClient(), m_input_port) != 0){
			printf("Failed to unregister jack midi input\n");
		}

		if( m_output_port != nullptr && jack_port_unregister( jackClient(), m_output_port) != 0){
			printf("Failed to unregister jack midi output\n");
		}

		if(m_jackClient)
		{
			// an m_jackClient means we are handling the jack connection
			if( jack_deactivate(m_jackClient) != 0){
				printf("Failed to deactivate jack midi client\n");
			}

			if( jack_client_close(m_jackClient) != 0){
				printf("Failed close jack midi client\n");
			}
		}
	}
	if( isRunning() )
	{
		// Joined, never terminated (cluster new-p9-279).
		stopWorker();
	}
}


void MidiJack::stopWorker()
{
	if( !isRunning() )
	{
		return;
	}
	m_quit.store( true, std::memory_order_relaxed );
	m_stopEvent.release( 1 );
	if( !wait( StopWarnAfterMs ) )
	{
		// Never terminated: the worker is waited out, so it can leave its wait and its
		// clean-up runs (cluster new-p9-279).
		qWarning( "MidiJack: the worker did not stop within %lu ms; waiting for it", StopWarnAfterMs );
		wait();
	}
}

jack_client_t* MidiJack::jackClient()
{
	if( m_jackAudio == nullptr && m_jackClient == nullptr)
		return nullptr;

	if( m_jackAudio == nullptr && m_jackClient )
		return m_jackClient;

	return m_jackAudio->jackClient();
}

QString MidiJack::probeDevice()
{
	// The client name lives under the "zene" attribute; the pre-rename "lmms"
	// attribute is still read so an adopted config keeps the user's device.
	QString jid = ConfigManager::inst()->value( "midijack", "zene" );
	if( jid.isEmpty() )
	{
		jid = ConfigManager::inst()->value( "midijack", "lmms" );
	}
	if( jid.isEmpty() )
	{
		return "Zene Studio";
	}
	return jid;
}

#ifdef LMMS_TESTING
namespace
{

//! The hold setReadHoldForTesting() installs; null unless a test holds a read (cluster new-p9-570).
std::atomic<void (*)()> t_readHold{nullptr};

} // namespace


void MidiJack::setReadHoldForTesting(void (*hold)()) noexcept
{
	t_readHold.store(hold, std::memory_order_relaxed);
}
#endif

// we read data from jack
void MidiJack::JackMidiRead(jack_nframes_t nframes)
{
#ifdef LMMS_TESTING
	// Cluster new-p9-570: the hold runs at the very start of this client's read, before the input
	// gate and the missing-port return, so a test can keep the process callback inside the object
	// it took. Nothing is set in a normal run: one relaxed null load.
	if (auto* const hold = t_readHold.load(std::memory_order_relaxed)) { hold(); }
#endif
	const MidiInputGate::Scope dispatch(m_inputGate);
	if (!dispatch) { return; }
	// cluster new-p9-275: never hand JACK a port we do not have. AudioJack's process callback
	// reaches this from the moment the client is published, and jack_port_register() can fail,
	// so there may be no input port. This runs on the realtime thread: one compare, no lock.
	if (m_input_port == nullptr) { return; }
#ifdef LMMS_TESTING
	m_inputReadsForTesting.fetch_add(1);
#endif

	void* port_buf = jack_port_get_buffer(m_input_port, nframes);
	jack_midi_event_t in_event;
	jack_nframes_t event_index = 0;
	jack_nframes_t event_count = jack_midi_get_event_count(port_buf);

	int rval = jack_midi_event_get(&in_event, port_buf, 0);
	if (rval == 0 /* 0 = success */)
	{
		for (unsigned int i = 0; i < nframes; i++)
		{
			while((in_event.time == i) && (event_index < event_count))
			{
				// lmms is setup to parse bytes coming from a device
				// parse it byte by byte as it expects
				for (unsigned int b = 0; b < in_event.size; b++)
					parseData( *(in_event.buffer + b) );

				event_index++;
				if(event_index < event_count)
					jack_midi_event_get(&in_event, port_buf, event_index);
			}
		}
	}
}

namespace
{

//! The message processOutEvent() is assembling on this thread (MidiClientRaw writes it byte by
//! byte through sendByte()); per thread, so concurrent senders never interleave.
thread_local uint8_t t_outBytes[3];
thread_local uint8_t t_outLength = 0;

} // namespace

void MidiJack::processOutEvent( const MidiEvent& event, const TimePos& time, const MidiPort* port )
{
	processOutEventAt( event, time, port, 0 );
}

void MidiJack::processOutEventAt( const MidiEvent& event, const TimePos& time, const MidiPort* port, f_cnt_t offset )
{
	t_outLength = 0;
	MidiClientRaw::processOutEvent( event, time, port );
	if( t_outLength == 0 ) { return; }
	midijack::OutMessage message{};
	std::copy( t_outBytes, t_outBytes + t_outLength, message.bytes );
	message.length = t_outLength;
	message.frame = static_cast<std::uint32_t>( std::min<f_cnt_t>( offset, std::numeric_limits<std::uint32_t>::max() ) );
	message.cycle = m_outCycleId.load( std::memory_order_relaxed );
	t_outLength = 0;
	if( !m_outQueue.push( message ) ) { m_outDropped.fetch_add( 1, std::memory_order_relaxed ); }
}

void MidiJack::sendByte( const unsigned char c )
{
	// Collected into this thread's message; longer messages (SysEx) are not carried by this port.
	if( t_outLength < sizeof( t_outBytes ) ) { t_outBytes[t_outLength++] = c; }
}

// we write data to jack
void MidiJack::JackMidiWrite(jack_nframes_t nframes)
{
	const std::uint64_t cycle = m_outCycleId.load( std::memory_order_relaxed );
	// The JACK process callback (realtime): each queued message goes out at its own frame of this
	// cycle (0.5.0 W4; it was frame 0 for all), in cycle/frame order, as jack_midi_event_write
	// requires (MidiJackOutSchedule.h). Up to MaxOutPerCycle per cycle; the rest stay queued for the
	// next. A deferred event keeps its old cycle and is written at frame 0 when it is finally taken.
	// jack_midi_event_write copies into the port buffer; nothing allocates or locks.
	if( m_output_port != nullptr )
	{
		void* buffer = jack_port_get_buffer( m_output_port, nframes );
		jack_midi_clear_buffer( buffer );
		const std::size_t count = midijack::drainByFrame( m_outQueue, m_outCycle.data(), m_outCycle.size() );
		for( std::size_t i = 0; i < count; ++i )
		{
			const midijack::OutMessage& message = m_outCycle[i];
			const jack_nframes_t frame = midijack::cycleFrame( message, cycle, nframes );
			if( jack_midi_event_write( buffer, frame, message.bytes, message.length ) != 0 )
			{
				m_outDropped.fetch_add( 1, std::memory_order_relaxed );
			}
		}
	}
	m_outCycleId.fetch_add( 1, std::memory_order_relaxed );
}

void MidiJack::run()
{
	// The stop event is the shutdown path: the destructor stores the flag and releases
	// one permit, so an idle worker leaves the wait at once. The slice is the backstop,
	// so a lost wake-up still ends within it (cluster new-p9-279).
	while( !m_quit.load(std::memory_order_relaxed) )
	{
		// midi processing is handled by jack server callbacks
		zeneJackStopWait( &m_stopEvent, StopWaitSliceMs );
	}
}

} // namespace lmms

extern "C" __attribute__((weak)) bool zeneJackStopWait( QSemaphore* stopEvent, int sliceMs )
{
	return stopEvent->tryAcquire( 1, sliceMs );
}

#endif // LMMS_HAVE_JACK
