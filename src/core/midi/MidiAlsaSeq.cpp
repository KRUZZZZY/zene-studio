/*
 * MidiAlsaSeq.cpp - ALSA sequencer client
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

#include "MidiAlsaSeq.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "Song.h"
#include "MidiClock.h"
#include "MidiLearn.h"
#include "MidiPort.h"
#include "RenderPeriodClock.h"

#include <cerrno>
#include <chrono>
#include <cstring>

#ifdef LMMS_HAVE_ALSA

#include <fcntl.h>
#include <unistd.h>

namespace lmms
{

const int EventPollTimeOut = 250;


// static helper functions
static QString portName( snd_seq_client_info_t * _cinfo,
								snd_seq_port_info_t * _pinfo )
{
	return QString( "%1:%2 %3:%4" ).
					arg( snd_seq_port_info_get_client( _pinfo ) ).
					arg( snd_seq_port_info_get_port( _pinfo ) ).
					arg( snd_seq_client_info_get_name( _cinfo ) ).
					arg( snd_seq_port_info_get_name( _pinfo ) );
}

static QString portName( snd_seq_t * _seq, const snd_seq_addr_t * _addr )
{
	snd_seq_client_info_t * cinfo;
	snd_seq_port_info_t * pinfo;

	snd_seq_client_info_malloc( &cinfo );
	snd_seq_port_info_malloc( &pinfo );

	snd_seq_get_any_port_info( _seq, _addr->client, _addr->port, pinfo );
	snd_seq_get_any_client_info( _seq, _addr->client, cinfo );

	const QString name = portName( cinfo, pinfo );

	snd_seq_client_info_free( cinfo );
	snd_seq_port_info_free( pinfo );

	return name;
}

//! The MidiEvent the retrospective MIDI capture records for one received
//! sequencer event (owner item 14, docs/MIDI-RETRO-CAPTURE.md).
/*!
 * It exists because the capture hook sits above the destination-port lookup and
 * above the event-type switch of run(), so an event addressed to a port this
 * client does not know - the "I played it and nothing was armed" case - is still
 * recorded. The switch below builds its own MidiEvent for the port, unchanged
 * and with the per-type TimePos the capture does not need; only the event types
 * the capture stores are mapped here, and anything else (clock, sensing, ...)
 * arrives as MidiActiveSensing and is not recorded.
 */
static MidiEvent retroCaptureEvent( const snd_seq_event_t * _ev, const snd_seq_addr_t * _source )
{
	switch( _ev->type )
	{
		case SND_SEQ_EVENT_NOTEON:
			return MidiEvent( MidiNoteOn, _ev->data.note.channel,
					_ev->data.note.note, _ev->data.note.velocity, _source );
		case SND_SEQ_EVENT_NOTEOFF:
			return MidiEvent( MidiNoteOff, _ev->data.note.channel,
					_ev->data.note.note, _ev->data.note.velocity, _source );
		case SND_SEQ_EVENT_KEYPRESS:
			return MidiEvent( MidiKeyPressure, _ev->data.note.channel,
					_ev->data.note.note, _ev->data.note.velocity, _source );
		case SND_SEQ_EVENT_CONTROLLER:
			return MidiEvent( MidiControlChange, _ev->data.control.channel,
					_ev->data.control.param, _ev->data.control.value, _source );
		case SND_SEQ_EVENT_PGMCHANGE:
			return MidiEvent( MidiProgramChange, _ev->data.control.channel,
					_ev->data.control.value, 0, _source );
		case SND_SEQ_EVENT_CHANPRESS:
			return MidiEvent( MidiChannelPressure, _ev->data.control.channel,
					_ev->data.control.param, _ev->data.control.value, _source );
		case SND_SEQ_EVENT_PITCHBEND:
			return MidiEvent( MidiPitchBend, _ev->data.control.channel,
					_ev->data.control.value + 8192, 0, _source );
		case SND_SEQ_EVENT_SYSEX:
			return MidiEvent( MidiSysEx, "", 0 );
		default:
			return MidiEvent( MidiActiveSensing );
	}
}



MidiAlsaSeq::MidiAlsaSeq() :
	MidiClient(),
	m_seqMutex(),
	m_seqHandle( nullptr ),
	m_queueID( -1 ),
	m_quit( false ),
	m_portListUpdateTimer( this )
{
	if (int err = snd_seq_open(&m_seqHandle, probeDevice().toLatin1().constData(), SND_SEQ_OPEN_DUPLEX, 0); err < 0)
	{
		fprintf( stderr, "cannot open sequencer: %s\n",
							snd_strerror( err ) );
		return;
	}
	if( int err = snd_seq_set_client_name( m_seqHandle, "Zene Studio" ); err < 0 )
	{
		qCritical( "MidiAlsaSeq: cannot set client name: %s", snd_strerror( err ) );
		snd_seq_close( m_seqHandle );
		m_seqHandle = nullptr;
		return;
	}

	m_queueID = snd_seq_alloc_queue( m_seqHandle );
	if( m_queueID < 0 )
	{
		qCritical( "MidiAlsaSeq: cannot allocate queue: %s", snd_strerror( m_queueID ) );
		snd_seq_close( m_seqHandle );
		m_seqHandle = nullptr;
		return;
	}
	snd_seq_queue_tempo_t * tempo = nullptr;
	if( int err = snd_seq_queue_tempo_malloc( &tempo ); err < 0 )
	{
		qCritical( "MidiAlsaSeq: cannot allocate queue tempo: %s", snd_strerror( err ) );
		snd_seq_free_queue( m_seqHandle, m_queueID );
		snd_seq_close( m_seqHandle );
		m_queueID = -1;
		m_seqHandle = nullptr;
		return;
	}
	snd_seq_queue_tempo_set_tempo( tempo, 6000000 /
					Engine::getSong()->getTempo() );
	snd_seq_queue_tempo_set_ppq( tempo, 16 );
	if( int err = snd_seq_set_queue_tempo( m_seqHandle, m_queueID, tempo ); err < 0 )
	{
		qCritical( "MidiAlsaSeq: cannot configure queue tempo: %s", snd_strerror( err ) );
		snd_seq_queue_tempo_free( tempo );
		snd_seq_free_queue( m_seqHandle, m_queueID );
		snd_seq_close( m_seqHandle );
		m_queueID = -1;
		m_seqHandle = nullptr;
		return;
	}
	snd_seq_queue_tempo_free( tempo );

	// Q050-246: the queue delivers a scheduled event on its timer's tick. The default tick is 1 ms, which put
	// up to a whole millisecond of jitter on every frame-placed event; ask for 4 kHz (0.25 ms). A sequencer that
	// refuses keeps its default timer - the events still go out, on the coarser grid.
	snd_seq_queue_timer_t * queueTimer = nullptr;
	if( snd_seq_queue_timer_malloc( &queueTimer ) >= 0 )
	{
		if( snd_seq_get_queue_timer( m_seqHandle, m_queueID, queueTimer ) >= 0 )
		{
			snd_seq_queue_timer_set_resolution( queueTimer, QueueTimerHz );
			snd_seq_set_queue_timer( m_seqHandle, m_queueID, queueTimer );
		}
		snd_seq_queue_timer_free( queueTimer );
	}

	if( int err = snd_seq_start_queue( m_seqHandle, m_queueID, nullptr ); err < 0 )
	{
		qCritical( "MidiAlsaSeq: cannot start queue: %s", snd_strerror( err ) );
		snd_seq_free_queue( m_seqHandle, m_queueID );
		snd_seq_close( m_seqHandle );
		m_queueID = -1;
		m_seqHandle = nullptr;
		return;
	}
	changeQueueTempo( Engine::getSong()->getTempo() );
	connect( Engine::getSong(), SIGNAL(tempoChanged(lmms::bpm_t)),
			this, SLOT(changeQueueTempo(lmms::bpm_t)), Qt::DirectConnection );

	// initial list-update
	updatePortList();

	connect( &m_portListUpdateTimer, SIGNAL(timeout()),
					this, SLOT(updatePortList()));
	// we check for port-changes every second
	m_portListUpdateTimer.start( 1000 );

	// use a pipe to detect shutdown
	if( pipe( m_pipe ) == -1 )
	{
		qCritical( "MidiAlsaSeq: pipe failed: %s", strerror( errno ) );
		// No worker will ever run, so release everything acquired above, like
		// the other partial-startup failures: stop the port-list timer and the
		// tempo connection before they can touch the closed handle, then
		// stop/free the started queue and close the sequencer. The factory
		// already drops a client that is not running.
		m_pipe[0] = m_pipe[1] = -1;
		m_portListUpdateTimer.stop();
		disconnect( Engine::getSong(), SIGNAL(tempoChanged(lmms::bpm_t)),
				this, SLOT(changeQueueTempo(lmms::bpm_t)) );
		snd_seq_stop_queue( m_seqHandle, m_queueID, nullptr );
		snd_seq_free_queue( m_seqHandle, m_queueID );
		snd_seq_close( m_seqHandle );
		m_queueID = -1;
		m_seqHandle = nullptr;
		m_readablePorts.clear();
		m_writablePorts.clear();
		return;
	}
	// Cluster 5129: the write end is written from the audio path (processOutEvent), so it must never block.
	fcntl( m_pipe[1], F_SETFL, fcntl( m_pipe[1], F_GETFL ) | O_NONBLOCK );

	start( QThread::IdlePriority );
}

#ifdef LMMS_TESTING
MidiAlsaSeq::MidiAlsaSeq(PipeOnlyForTesting) :
	MidiClient(),
	m_seqMutex(),
	m_seqHandle(nullptr),
	m_queueID(-1),
	m_quit(false),
	m_portListUpdateTimer(this)
{
	if (pipe(m_pipe) == -1) { m_pipe[0] = m_pipe[1] = -1; return; }
	for (const int fd : m_pipe)
	{
		fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	}
}
#endif




MidiAlsaSeq::~MidiAlsaSeq()
{
	stopWorker();
	drainOutQueue();
	if( m_seqHandle != nullptr )
	{
		QMutexLocker locker( &m_seqMutex );
		if( m_queueID >= 0 )
		{
			if( int err = snd_seq_stop_queue( m_seqHandle, m_queueID, nullptr ); err < 0 )
			{
				qWarning( "MidiAlsaSeq: cannot stop queue: %s", snd_strerror( err ) );
			}
			if( int err = snd_seq_free_queue( m_seqHandle, m_queueID ); err < 0 )
			{
				qWarning( "MidiAlsaSeq: cannot free queue: %s", snd_strerror( err ) );
			}
			m_queueID = -1;
		}
		snd_seq_close( m_seqHandle );
		m_seqHandle = nullptr;
	}
	for( int& fd : m_pipe )
	{
		if( fd >= 0 )
		{
			close( fd );
			fd = -1;
		}
	}
}




void MidiAlsaSeq::stopWorker()
{
	m_quit = true;
	if( m_pipe[1] >= 0 )
	{
		// The poll set's first entry: the worker returns at once instead of after EventPollTimeOut.
		// Non-blocking; a full pipe already holds a wake.
		const char wake = 0;
		const ssize_t written = ::write( m_pipe[1], &wake, 1 );
		static_cast<void>( written );
	}
	// Join without a deadline. The budget here was EventPollTimeOut*2 (500 ms)
	// and it is the same defect the engine's own workers had: when the budget
	// expired the thread was still running, and this object IS a QThread - so
	// ~QThread destroyed it while its thread ran and Qt answered with
	//   qFatal("QThread: Destroyed while thread is still running")
	// i.e. an unconditional SIGABRT during shutdown, blamed on whatever was
	// closing. Measured: 1 abort in a 3-run suite sweep from
	// tests/control-shutdown.py under load, with the QFATAL stack naming
	// Engine::destroy -> ~AudioEngine -> delete m_midiClient -> ~MidiAlsaSeq.
	// run() leaves its loop within one dispatch of m_quit being set, so
	// wait() terminates; the trade is the engine workers' trade - a thread
	// that never returns now blocks the shutdown instead of aborting it.
	wait();
	m_workerStopped = true;
}




void MidiAlsaSeq::drainOutQueue()
{
	MidiOutQueue::Command command;
	ScheduleAnchor anchor;
	while( m_outQueue.pop( command ) )
	{
		processQueuedOutEvent( command, &anchor );
	}
}




QString MidiAlsaSeq::probeDevice()
{
	QString dev = ConfigManager::inst()->value( "Midialsaseq", "device" );
	if( dev.isEmpty() )
	{
		if( getenv( "MIDIDEV" ) != nullptr )
		{
			return getenv( "MIDIDEV" );
		}
		return "default";
	}
	return dev;
}




void MidiAlsaSeq::processOutEvent( const MidiEvent& event, const TimePos& time, const MidiPort* port )
{
	enqueueOutEvent( event, time, port, 0 );
}




void MidiAlsaSeq::processOutEventAt( const MidiEvent& event, const TimePos& time, const MidiPort* port,
					f_cnt_t offset )
{
	// Q050-246: the event's real-time due point. Inside a render period (the render thread or one of its
	// workers) that is the period's start plus the frame offset; anywhere else (a test, a control thread) the
	// offset counts from now. One clock read and integer arithmetic: nothing here allocates, locks or waits.
	const auto start = RenderPeriodClock::inPeriod() ? RenderPeriodClock::periodStart()
		: std::chrono::steady_clock::now();
	const sample_rate_t rate = Engine::audioEngine() != nullptr ? Engine::audioEngine()->outputSampleRate() : 0;
	const std::int64_t offsetNs = rate > 0
		? static_cast<std::int64_t>( offset ) * 1000000000LL / static_cast<std::int64_t>( rate ) : 0;
	const std::int64_t dueNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
		start.time_since_epoch() ).count() + offsetNs;
	enqueueOutEvent( event, time, port, dueNs > 0 ? dueNs : 1 );
}




void MidiAlsaSeq::enqueueOutEvent( const MidiEvent& event, const TimePos& time, const MidiPort* port,
					std::int64_t dueNs )
{
	// This is called from the audio path for a note, and from the main thread for a patch change
	// (MidiPort::sendOutputPatch): both only enqueue, and the queue takes both. The sequencer thread
	// owns all ALSA calls and the mutex; enqueueing is bounded, lock-free, and allocation-free.
	// Cluster 5129: the sequencer thread sleeps in poll() for up to EventPollTimeOut, so the first
	// push after each drain writes one byte to the wake pipe. One non-blocking write per drain, not per event.
	if( m_outQueue.pushAndRequestWake( event, time, port, dueNs ) )
	{
		if( m_pipe[1] >= 0 )
		{
			const char wake = 0;
			// A full pipe already holds a pending wake, so a short or refused write loses nothing.
			const ssize_t written = ::write( m_pipe[1], &wake, 1 );
			static_cast<void>( written );
		}
		return;
	}
	// Q3244: refused. That is the only failure the queue has, and it counts it for
	// outputQueueOverflowCount(). A note-off no longer lands here for a full queue: the queue keeps
	// its last Capacity slots for note-offs, so only Capacity pending note-offs can still refuse one.
	// Nothing here may wait for room or call ALSA (this is the audio thread), so the refusal is left
	// to that counter - and nothing is left for the sequencer thread to drain, hence no wake.
}


bool MidiAlsaSeq::processNonAudioOutEvent( const MidiEvent& event, const MidiPort* port )
{
	// Not m_outQueue (Q050-277): the off-audio stream keeps a queue of its own, with its own refusal count, so a
	// capture-clock burst cannot take the audio path's room for notes. The caller holds MidiClient's off-audio
	// mutex, so this queue has one producer; the sequencer thread drains it beside m_outQueue.
	if( !m_nonAudioQueue.push( event, TimePos(), port, 0 ) ) { return false; }
	// Off the audio thread, so one wake byte per event is affordable (a full pipe already holds a pending wake).
	if( m_pipe[1] >= 0 )
	{
		const char wakeByte = 0;
		const ssize_t written = ::write( m_pipe[1], &wakeByte, 1 );
		static_cast<void>( written );
	}
	return true;
}


std::int64_t MidiAlsaSeq::workerNowNs() const
{
#ifdef LMMS_TESTING
	const std::int64_t injected = m_nowNsForTesting.load(std::memory_order_relaxed);
	if( injected != 0 ) { return injected; }
#endif
	return std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::steady_clock::now().time_since_epoch() ).count();
}



std::int64_t MidiAlsaSeq::anchoredDeliverNs(const MidiOutQueue::Command& command, std::int64_t nowNs,
						ScheduleAnchor* anchor)
{
	// A due point in the future delivers there, as before. A due point already passed - the worker woke
	// late - delivers now, and the rest of the batch keeps its spacing from that instant instead of
	// collapsing onto it: deliver = max(due, now, prevDeliver + (due - prevDue)). Timely events are
	// unaffected (their due point wins), a single late event still goes out at once, and the anchor is
	// per drain batch, so a shift never propagates into later, on-time batches.
	std::int64_t deliverNs = command.dueNs > nowNs ? command.dueNs : nowNs;
	if( anchor != nullptr && anchor->active )
	{
		const std::int64_t spacingNs = command.dueNs > anchor->prevDueNs ? command.dueNs - anchor->prevDueNs : 0;
		const std::int64_t anchoredNs = anchor->prevDeliverNs + spacingNs;
		if( anchoredNs > deliverNs ) { deliverNs = anchoredNs; }
	}
	if( anchor != nullptr )
	{
		anchor->active = true;
		anchor->prevDueNs = command.dueNs;
		anchor->prevDeliverNs = deliverNs;
	}
	return deliverNs;
}



void MidiAlsaSeq::processQueuedOutEvent(const MidiOutQueue::Command& command, ScheduleAnchor* anchor)
{
	const MidiEvent& event = command.event;
	const TimePos& time = command.time;
	const MidiPort* port = command.port;

	// HACK!!! - need a better solution which isn't that easy since we
	// cannot store const-ptrs in our map because we need to call non-const
	// methods of MIDI-port - it's a mess...
	auto p = const_cast<MidiPort*>(port);

	// new-p15-114: the mutex is held from this lookup through
	// snd_seq_event_output below. removePort() and applyPortMode() delete
	// the ALSA port under the same mutex, so with the lock dropped in
	// between a removal could free (and ALSA reuse) the id this event is
	// then submitted from - losing the event to a dead port, or sending
	// it from another port altogether. Holding it here serializes the
	// submission against the deletion: the event leaves from the live
	// port, or the port is already gone and the event is dropped above.
	QMutexLocker locker( &m_seqMutex );
	const auto it = m_portIDs.constFind( p );
	if( it == m_portIDs.cend() ) { return; }
	const int sourcePort = it.value()[1] != -1 ? it.value()[1] : it.value()[0];
	if( sourcePort < 0 ) { return; }

#ifdef LMMS_TESTING
	if( m_afterPortLookupHookForTesting != nullptr )
	{
		m_afterPortLookupHookForTesting();
	}
#endif

	snd_seq_event_t ev;
	snd_seq_ev_clear( &ev );
	snd_seq_ev_set_source( &ev, sourcePort );
	snd_seq_ev_set_subs( &ev );
	/* The MIDI-clock family is delivered DIRECT and not on the tick queue
	 * (0.3.0, the `clock.*` group's master half): a clock that waited behind
	 * the note events this client has already scheduled would arrive late by
	 * however far ahead the queue runs, which is the one thing a clock cannot
	 * do, and a system real-time message has no tick position to be scheduled
	 * AT. Everything else keeps the scheduling it has always had. */
	const MidiClockMessage clockMessage =
		midiClockMessageOfByte( static_cast<unsigned char>( event.type() ) );
	if( clockMessage != MidiClockMessage::None )
	{
		snd_seq_ev_set_direct( &ev );
	}
	else if( command.dueNs != 0 )
	{
		// Q050-246: scheduled at its own frame inside the period, in real time relative to now. The
		// integer tick below loses everything under one tick - at 120 BPM a whole 10 ms - so every event of
		// a period left at the period's drain instead of at its frame. A due point already passed (the
		// worker woke late) is anchored by anchoredDeliverNs: the batch keeps its spacing from the wake
		// instant instead of collapsing onto it, on the same queue, which keeps the events' order.
		const std::int64_t nowNs = workerNowNs();
		const std::int64_t delayNs = anchoredDeliverNs(command, nowNs, anchor) - nowNs;
		snd_seq_real_time_t delay;
		delay.tv_sec = static_cast<unsigned int>( delayNs / 1000000000LL );
		delay.tv_nsec = static_cast<unsigned int>( delayNs % 1000000000LL );
		snd_seq_ev_schedule_real( &ev, m_queueID, 1, &delay );
		ev.queue = m_queueID;
	}
	else
	{
		snd_seq_ev_schedule_tick( &ev, m_queueID, 1, static_cast<int>( time ) );
		ev.queue =  m_queueID;
	}
	switch( event.type() )
	{
		case MidiNoteOn:
			snd_seq_ev_set_noteon( &ev,
						event.channel(),
						event.key(),
						event.velocity() );
			break;

		case MidiNoteOff:
			snd_seq_ev_set_noteoff( &ev,
						event.channel(),
						event.key(),
						event.velocity() );
			break;

		case MidiKeyPressure:
			snd_seq_ev_set_keypress( &ev,
						event.channel(),
						event.key(),
						event.velocity() );
			break;

		case MidiControlChange:
			snd_seq_ev_set_controller( &ev,
						event.channel(),
						event.controllerNumber(),
						event.controllerValue() );
			break;

		case MidiProgramChange:
			snd_seq_ev_set_pgmchange( &ev,
						event.channel(),
						event.program() );
			break;

		case MidiChannelPressure:
			snd_seq_ev_set_chanpress( &ev,
						event.channel(),
						event.channelPressure() );
			break;

		case MidiPitchBend:
			snd_seq_ev_set_pitchbend( &ev,
						event.channel(),
						event.param( 0 ) - 8192 );
			break;

		/* The MIDI-clock family (0.3.0, the `clock.*` group's master half).
		 * These were "unhandled output event" warnings until this change. The
		 * sequencer's own event types carry them; none of these has a channel,
		 * and the two with a payload are the assembled 14-bit position and the
		 * quarter-frame nibble. */
		case MidiSync:
			ev.type = SND_SEQ_EVENT_CLOCK;
			break;

		case MidiStart:
			ev.type = SND_SEQ_EVENT_START;
			break;

		case MidiContinue:
			ev.type = SND_SEQ_EVENT_CONTINUE;
			break;

		case MidiStop:
			ev.type = SND_SEQ_EVENT_STOP;
			break;

		case MidiTimeCode:
			ev.type = SND_SEQ_EVENT_QFRAME;
			ev.data.control.value = event.param( 0 ) & 0x7F;
			break;

		case MidiSongPosition:
			ev.type = SND_SEQ_EVENT_SONGPOS;
			ev.data.control.value = ( event.param( 0 ) & 0x7F )
				| ( ( event.param( 1 ) & 0x7F ) << 7 );
			break;

		default:
			qWarning( "MidiAlsaSeq: unhandled output event %d\n", (int) event.type() );
			return;
	}

	// The mutex taken at the lookup above is still held: see there.
	if( int err = snd_seq_event_output( m_seqHandle, &ev ); err < 0 )
	{
		qCritical( "MidiAlsaSeq: cannot queue outbound MIDI event: %s", snd_strerror( err ) );
		return;
	}
	if( int err = snd_seq_drain_output( m_seqHandle ); err < 0 )
	{
		qCritical( "MidiAlsaSeq: cannot drain outbound MIDI events: %s", snd_strerror( err ) );
	}

}




void MidiAlsaSeq::applyPortMode( MidiPort * _port )
{
	// After stopInput() nothing else sends the queue, and a queued event of a port whose
	// sequencer port is gone is dropped: ~MidiPort disables the port's modes before it
	// removes it, so here and in removePort() a track's last note-offs still leave first.
	if( m_workerStopped ) { drainOutQueue(); }

	m_seqMutex.lock();

	// determine port-capabilities
	auto caps = std::array<unsigned int, 2>{};

	switch( _port->mode() )
	{
		case MidiPort::Mode::Duplex:
			caps[1] |= SND_SEQ_PORT_CAP_READ |
						SND_SEQ_PORT_CAP_SUBS_READ;

		case MidiPort::Mode::Input:
			caps[0] |= SND_SEQ_PORT_CAP_WRITE |
						SND_SEQ_PORT_CAP_SUBS_WRITE;
			break;

		case MidiPort::Mode::Output:
			caps[1] |= SND_SEQ_PORT_CAP_READ |
						SND_SEQ_PORT_CAP_SUBS_READ;
			break;

		default:
			break;
	}

	for( int i = 0; i < 2; ++i )
	{
		if( caps[i] != 0 )
		{
			// no port there yet?
			if( m_portIDs[_port][i] == -1 )
			{
				// then create one;
				const int portID = snd_seq_create_simple_port(
					m_seqHandle,
					_port->displayName().toUtf8().constData(),
					caps[i],
					SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION );
				if( portID < 0 )
				{
					qCritical( "MidiAlsaSeq: cannot create port %s: %s",
						qPrintable( _port->displayName() ), snd_strerror( portID ) );
					m_portIDs[_port][i] = -1;
				}
				else
				{
					m_portIDs[_port][i] = portID;
				}
				continue;
			}
			snd_seq_port_info_t * port_info = nullptr;
			if( int err = snd_seq_port_info_malloc( &port_info ); err < 0 )
			{
				qCritical( "MidiAlsaSeq: cannot allocate port info: %s", snd_strerror( err ) );
				continue;
			}
			if( int err = snd_seq_get_port_info( m_seqHandle, m_portIDs[_port][i],
							port_info ); err < 0 )
			{
				qCritical( "MidiAlsaSeq: cannot read port info: %s", snd_strerror( err ) );
				snd_seq_port_info_free( port_info );
				continue;
			}
			snd_seq_port_info_set_capability( port_info, caps[i] );
			if( int err = snd_seq_set_port_info( m_seqHandle, m_portIDs[_port][i],
							port_info ); err < 0 )
			{
				qCritical( "MidiAlsaSeq: cannot set port info: %s", snd_strerror( err ) );
			}
			snd_seq_port_info_free( port_info );
		}
		// still a port there although no caps? ( = dummy port)
		else if( m_portIDs[_port][i] != -1 )
		{
			// then remove this port
			if( int err = snd_seq_delete_simple_port( m_seqHandle,
							m_portIDs[_port][i] ); err < 0 )
			{
				qCritical( "MidiAlsaSeq: cannot delete port: %s", snd_strerror( err ) );
			}
			m_portIDs[_port][i] = -1;
		}
	}

	m_seqMutex.unlock();
}




void MidiAlsaSeq::applyPortName( MidiPort * _port )
{
	m_seqMutex.lock();

	for( int i = 0; i < 2; ++i )
	{
		if( m_portIDs[_port][i] == -1 )
		{
			continue;
		}
		snd_seq_port_info_t * port_info;
		snd_seq_port_info_malloc( &port_info );
		snd_seq_get_port_info( m_seqHandle, m_portIDs[_port][i],
							port_info );
		snd_seq_port_info_set_name( port_info,
				_port->displayName().toUtf8().constData() );
		snd_seq_set_port_info( m_seqHandle, m_portIDs[_port][i],
							port_info );
		snd_seq_port_info_free( port_info );
	}

	m_seqMutex.unlock();
}




void MidiAlsaSeq::removePort( MidiPort * _port )
{
	if( m_workerStopped ) { drainOutQueue(); }

	QMutexLocker locker( &m_seqMutex );
	const auto it = m_portIDs.find( _port );
	if( it != m_portIDs.end() )
	{
		for( int i = 0; i < 2; ++i )
		{
			if( it.value()[i] >= 0 )
			{
				if( int err = snd_seq_delete_simple_port( m_seqHandle, it.value()[i] ); err < 0 )
				{
					qCritical( "MidiAlsaSeq: cannot delete port: %s", snd_strerror( err ) );
				}
			}
		}
		m_portIDs.erase( it );
	}
	locker.unlock();
	MidiClient::removePort( _port );
}




QString MidiAlsaSeq::sourcePortName( const MidiEvent & _event ) const
{
	if( _event.sourcePort() )
	{
		const auto addr = static_cast<const snd_seq_addr_t*>(_event.sourcePort());
		// cluster new-p18-53: the lookup uses the shared handle, which every other
		// user serializes on m_seqMutex; the const method locks the mutable mutex.
		QMutexLocker locker( &m_seqMutex );
		return portName( m_seqHandle, addr );
	}
	return MidiClient::sourcePortName( _event );
}




void MidiAlsaSeq::subscribeReadablePort( MidiPort * _port,
						const QString & _dest,
						bool _subscribe )
{
	if( !m_portIDs.contains( _port ) || m_portIDs[_port][0] < 0 )
	{
		return;
	}

	m_seqMutex.lock();

	snd_seq_addr_t sender;
	if( snd_seq_parse_address( m_seqHandle, &sender,
			_dest.section( ' ', 0, 0 ).toLatin1().constData() ) )
	{
		fprintf( stderr, "error parsing sender-address!\n" );

		m_seqMutex.unlock();
		return;
	}
	snd_seq_port_info_t * port_info;
	snd_seq_port_info_malloc( &port_info );
	snd_seq_get_port_info( m_seqHandle, m_portIDs[_port][0], port_info );
	const snd_seq_addr_t * dest = snd_seq_port_info_get_addr( port_info );
	snd_seq_port_subscribe_t * subs;
	snd_seq_port_subscribe_malloc( &subs );
	snd_seq_port_subscribe_set_sender( subs, &sender );
	snd_seq_port_subscribe_set_dest( subs, dest );
	if( _subscribe )
	{
		snd_seq_subscribe_port( m_seqHandle, subs );
	}
	else
	{
		snd_seq_unsubscribe_port( m_seqHandle, subs );
	}
	snd_seq_port_subscribe_free( subs );
	snd_seq_port_info_free( port_info );

	m_seqMutex.unlock();
}




void MidiAlsaSeq::subscribeWritablePort( MidiPort * _port,
						const QString & _dest,
						bool _subscribe )
{
	if( !m_portIDs.contains( _port ) )
	{
		return;
	}
	const int pid = m_portIDs[_port][1] < 0 ? m_portIDs[_port][0] :
							m_portIDs[_port][1];
	if( pid < 0 )
	{
		return;
	}

	m_seqMutex.lock();

	snd_seq_addr_t dest;
	if( snd_seq_parse_address( m_seqHandle, &dest,
			_dest.section( ' ', 0, 0 ).toLatin1().constData() ) )
	{
		fprintf( stderr, "error parsing dest-address!\n" );
		m_seqMutex.unlock();
		return;
	}
	snd_seq_port_info_t * port_info;
	snd_seq_port_info_malloc( &port_info );
	snd_seq_get_port_info( m_seqHandle, pid, port_info );
	const snd_seq_addr_t * sender = snd_seq_port_info_get_addr( port_info );
	snd_seq_port_subscribe_t * subs;
	snd_seq_port_subscribe_malloc( &subs );
	snd_seq_port_subscribe_set_sender( subs, sender );
	snd_seq_port_subscribe_set_dest( subs, &dest );
	if( _subscribe )
	{
		snd_seq_subscribe_port( m_seqHandle, subs );
	}
	else
	{
		snd_seq_unsubscribe_port( m_seqHandle, subs );
	}
	snd_seq_port_subscribe_free( subs );
	snd_seq_port_info_free( port_info );
	m_seqMutex.unlock();
}




bool MidiAlsaSeq::subscriptionPresent( MidiPort * _port, bool _readable,
					const QString & _portName )
{
	if( _port == nullptr || !m_portIDs.contains( _port ) )
	{
		return true;
	}
	const int pid = _readable ? m_portIDs[_port][0] :
		( m_portIDs[_port][1] < 0 ? m_portIDs[_port][0] : m_portIDs[_port][1] );
	if( pid < 0 )
	{
		return true;
	}

	m_seqMutex.lock();

	snd_seq_addr_t external;
	if( snd_seq_parse_address( m_seqHandle, &external,
			_portName.section( ' ', 0, 0 ).toLatin1().constData() ) )
	{
		fprintf( stderr, "error parsing address!\n" );
		m_seqMutex.unlock();
		return true;
	}
	snd_seq_port_info_t * port_info;
	snd_seq_port_info_malloc( &port_info );
	snd_seq_get_port_info( m_seqHandle, pid, port_info );
	const snd_seq_addr_t * ours = snd_seq_port_info_get_addr( port_info );
	snd_seq_port_subscribe_t * subs;
	snd_seq_port_subscribe_malloc( &subs );
	if( _readable )
	{
		snd_seq_port_subscribe_set_sender( subs, &external );
		snd_seq_port_subscribe_set_dest( subs, ours );
	}
	else
	{
		snd_seq_port_subscribe_set_sender( subs, ours );
		snd_seq_port_subscribe_set_dest( subs, &external );
	}
	// 0 exactly when the kernel still holds this connection - the test
	// aconnect applies before subscribing again. A device that cycled
	// between one-second polls drops it while keeping the same name in
	// the list, which is the loss reconcile() cannot see from names alone.
	const bool present = snd_seq_get_port_subscription( m_seqHandle, subs ) == 0;
	snd_seq_port_subscribe_free( subs );
	snd_seq_port_info_free( port_info );

	m_seqMutex.unlock();
	return present;
}



/*! The name of the sequencer port \a addr sends from, resolved ONCE per address
 *  (Q050-026). The same device sends every clock pulse, and resolving per pulse
 *  would put two allocations and an ioctl in front of 24 messages a second. The
 *  cache is function-local and thread-local; only MidiAlsaSeq::run() - the
 *  reader thread, the one thread that may call this - does, which is what makes
 *  an unguarded cache correct here. A cached name therefore survives a device
 *  being renumbered while Zene runs: the follower's lock then drops on its own
 *  after lock_timeout_ms, which is stated in docs/KNOWN-LIMITATIONS.md.
 *  The caller holds m_seqMutex around the call (cluster new-p18-53): resolving a
 *  name queries the shared handle, which the port-list timer and the port
 *  management methods use under that mutex. */
static QString clockSenderName( snd_seq_t * seq, const snd_seq_addr_t & addr )
{
	static thread_local bool resolved = false;
	static thread_local unsigned char cachedClient = 0;
	static thread_local unsigned char cachedPort = 0;
	static thread_local QString cachedName;
	if( ! resolved || addr.client != cachedClient || addr.port != cachedPort )
	{
		cachedClient = addr.client;
		cachedPort = addr.port;
		cachedName = portName( seq, &addr );
		resolved = true;
	}
	return cachedName;
}



/*! The clock-family message an incoming sequencer event carries, or None for
 *  every event outside the family (0.3.0, the `clock.*` group's slave half). */
static MidiClockMessage sequencerClockMessage( const snd_seq_event_t* ev )
{
	switch( ev->type )
	{
		case SND_SEQ_EVENT_CLOCK:    return MidiClockMessage::Clock;
		case SND_SEQ_EVENT_START:    return MidiClockMessage::Start;
		case SND_SEQ_EVENT_CONTINUE: return MidiClockMessage::Continue;
		case SND_SEQ_EVENT_STOP:     return MidiClockMessage::Stop;
		case SND_SEQ_EVENT_SONGPOS:  return MidiClockMessage::SongPosition;
		case SND_SEQ_EVENT_QFRAME:   return MidiClockMessage::TimeCode;
		default:                     return MidiClockMessage::None;
	}
}

/*! The payload the two events that have one carry: a position in MIDI beats, or
 *  a time-code quarter-frame nibble. The one-byte messages have none. */
static quint32 sequencerClockValue( const snd_seq_event_t* ev, MidiClockMessage message )
{
	if( message == MidiClockMessage::SongPosition || message == MidiClockMessage::TimeCode )
	{
		return static_cast<quint32>( ev->data.control.value ) & 0x3FFF;
	}
	return 0;
}


void MidiAlsaSeq::run()
{
	// watch the pipe and sequencer input events
	// cluster new-p18-53: these queries use the shared handle too, so they take
	// the same mutex as every other handle user (the port-list timer can be due
	// while this thread is starting).
	int pollfd_count;
	struct pollfd * pollfd_set = nullptr;
	{
		QMutexLocker locker( &m_seqMutex );
		pollfd_count = snd_seq_poll_descriptors_count( m_seqHandle, POLLIN );
		pollfd_set = new struct pollfd[pollfd_count + 1];
		snd_seq_poll_descriptors( m_seqHandle, pollfd_set + 1, pollfd_count, POLLIN );
	}
	pollfd_set[0].fd = m_pipe[0];
	pollfd_set[0].events = POLLIN;
	++pollfd_count;

	while( m_quit == false )
	{
		// Cluster 5129: acknowledge before draining, so a push that lands after this point asks for a wake.
		m_outQueue.acknowledgeWake();
		MidiOutQueue::Command command;
		ScheduleAnchor anchor;
		while (m_outQueue.pop(command))
		{
			processQueuedOutEvent(command, &anchor);
		}
		// Q050-277: the off-audio queue (the clock's capture sender), drained by this same thread - one consumer.
		ScheduleAnchor nonAudioAnchor;
		while (m_nonAudioQueue.pop(command))
		{
			processQueuedOutEvent(command, &nonAudioAnchor);
		}

#ifdef LMMS_TESTING
		m_pollWaitActiveForTesting.store(true, std::memory_order_release);
#endif
		int pollRet = poll( pollfd_set, pollfd_count, EventPollTimeOut );
#ifdef LMMS_TESTING
		m_pollWaitActiveForTesting.store(false, std::memory_order_release);
#endif
		if( pollRet == 0 )
		{
			continue;
		}
		else if( pollRet == -1 )
		{
			// gdb may interrupt the poll
			if( errno == EINTR )
			{
				continue;
			}
			qCritical( "error while polling ALSA sequencer handle" );
			break;
		}
		// Cluster 5129: consume the wake byte(s); poll() reported the pipe readable, so this read does not block.
		if( pollfd_set[0].revents & POLLIN )
		{
			char wakeBytes[64];
			const ssize_t consumed = ::read( m_pipe[0], wakeBytes, sizeof wakeBytes );
			static_cast<void>( consumed );
		}
		// shutdown?
		if( m_quit )
		{
			break;
		}

		// Process one input operation per lock scope. Dispatching below may
		// re-enter port management, and every path (including continue/error)
		// must release exactly the lock it acquired. A stop ends the batch, so a
		// device that never stops sending cannot hold the join back (Q050-488).
		while( !m_quit )
		{
			snd_seq_event_t * ev = nullptr;
			int pending = 0;
			{
				QMutexLocker locker( &m_seqMutex );
				pending = snd_seq_event_input_pending( m_seqHandle, true );
				if( pending > 0 )
				{
					const int err = snd_seq_event_input( m_seqHandle, &ev );
					if( err < 0 )
					{
						qCritical( "MidiAlsaSeq: error while fetching MIDI event: %s",
							snd_strerror( err ) );
						break;
					}
				}
			}
			if( pending <= 0 ) { break; }

			/* The clock family is SYSTEM-wide - a pulse names no port of ours -
			 * so it is dispatched before the destination lookup (0.3.0,
			 * `clock.*`, Q050-026). It still names the SENDER, and that name is
			 * what the follower filters on: MidiClock::setSlaveSourcePort stores
			 * exactly this vocabulary (midi.device_list's `readable`), so a
			 * follower with a source chosen follows that port alone. Every other
			 * event keeps the routing below, including the `continue` when no
			 * destination matched. */
			{
				const MidiClockMessage clockMessage = sequencerClockMessage( ev );
				if( clockMessage != MidiClockMessage::None )
				{
					// cluster new-p18-53: resolving the sender queries the shared
					// handle, so it runs under m_seqMutex like the port-list timer
					// and port management. The lock is released before the dispatch:
					// dispatch may re-enter port management (see the batch comment).
					QString senderName;
					{
						QMutexLocker locker( &m_seqMutex );
						senderName = clockSenderName( m_seqHandle, ev->source );
					}
					MidiClock::instance()->handleInputMessage( clockMessage,
						sequencerClockValue( ev, clockMessage ), MidiClock::nowNs(),
						senderName );
					continue;
				}
			}

			snd_seq_addr_t * source = nullptr;
			MidiPort * dest = nullptr;
			QMap<MidiPort *, Ports> portSnapshot;
			{
				QMutexLocker locker( &m_seqMutex );
				portSnapshot = m_portIDs;
			}
			for( auto it = portSnapshot.cbegin(); it != portSnapshot.cend(); ++it )
			{
				if( it.value()[0] == ev->dest.port )
				{
					dest = it.key();
				}
				if( ( it.value()[1] != -1 && it.value()[1] == ev->source.port ) ||
						it.value()[0] == ev->source.port )
				{
					source = &ev->source;
				}
			}

			// Retrospective MIDI capture (owner item 14, docs/MIDI-RETRO-CAPTURE.md):
			// every received event is recorded once, here - above the destination-port
			// lookup's `continue` below and above the event-type switch - so an event
			// addressed to a port this client does not know is captured too. The
			// sequencer's own time stamp is the tick, and the source is the sender's
			// whole (client, port) address: ports are numbered per client, so the port
			// alone named several sources (cluster new-p14-243). While nothing is armed
			// this costs one relaxed atomic load per event: the guard is outside, so the
			// mapping below is not even evaluated.
			if( m_retroCapture.isArmed() )
			{
				m_retroCapture.capture( retroCaptureEvent( ev, source ),
						ev->time.tick, RetroMidiSource{ RetroMidiBackend::AlsaSequencer,
								static_cast<std::uint16_t>( ev->source.client ),
								static_cast<std::uint16_t>( ev->source.port ) } );
			}

			if( dest == nullptr )
			{
				continue;
			}

			switch( ev->type )
			{
				case SND_SEQ_EVENT_NOTEON:
					dest->processInEvent( MidiEvent( MidiNoteOn,
								ev->data.note.channel,
								ev->data.note.note,
								ev->data.note.velocity,
								source
								),
							TimePos( ev->time.tick ) );
					break;

				case SND_SEQ_EVENT_NOTEOFF:
					dest->processInEvent( MidiEvent( MidiNoteOff,
								ev->data.note.channel,
								ev->data.note.note,
								ev->data.note.velocity,
								source
								),
							TimePos( ev->time.tick) );
					break;

				case SND_SEQ_EVENT_KEYPRESS:
					dest->processInEvent( MidiEvent(
									MidiKeyPressure,
								ev->data.note.channel,
								ev->data.note.note,
								ev->data.note.velocity,
								source
								), TimePos() );
					break;

				case SND_SEQ_EVENT_CONTROLLER:
				{
					// Global MIDI learn gets the control-change before the port
					// mask is applied, so a control can be bound while nothing is
					// listening on this channel yet. No-op when unarmed.
					const MidiEvent ccEvent(
						MidiControlChange,
						ev->data.control.channel,
						ev->data.control.param,
						ev->data.control.value, source );
					MidiLearn::instance()->handleMidiEvent( ccEvent );
					dest->processInEvent( ccEvent, TimePos() );
					break;
				}

				case SND_SEQ_EVENT_PGMCHANGE:
					dest->processInEvent( MidiEvent(
							MidiProgramChange,
							ev->data.control.channel,
							ev->data.control.value,	0,
							source ),
								TimePos() );
					break;

				case SND_SEQ_EVENT_CHANPRESS:
					dest->processInEvent( MidiEvent(
								MidiChannelPressure,
							ev->data.control.channel,
							ev->data.control.param,
							ev->data.control.value, source ),
									TimePos() );
					break;

				case SND_SEQ_EVENT_PITCHBEND:
					dest->processInEvent( MidiEvent( MidiPitchBend,
							ev->data.control.channel,
							ev->data.control.value + 8192, 0, source ),
									TimePos() );
					break;

				case SND_SEQ_EVENT_SENSING:
				case SND_SEQ_EVENT_CLOCK:
					break;

				default:
					fprintf( stderr,
						"ALSA-sequencer: unhandled input "
							"event %d\n", ev->type );
					break;
			}	// end switch

		}	// end while

	}

	delete[] pollfd_set;
}




void MidiAlsaSeq::changeQueueTempo( bpm_t _bpm )
{
	m_seqMutex.lock();

	snd_seq_change_queue_tempo( m_seqHandle, m_queueID,
					60000000 / (int) _bpm, nullptr );
	snd_seq_drain_output( m_seqHandle );

	m_seqMutex.unlock();
}




void MidiAlsaSeq::updatePortList()
{
	QStringList readablePorts;
	QStringList writablePorts;

	// get input- and output-ports
	snd_seq_client_info_t * cinfo;
	snd_seq_port_info_t * pinfo;

	snd_seq_client_info_malloc( &cinfo );
	snd_seq_port_info_malloc( &pinfo );

	snd_seq_client_info_set_client( cinfo, -1 );

	m_seqMutex.lock();

	while( snd_seq_query_next_client( m_seqHandle, cinfo ) >= 0 )
	{
		int client = snd_seq_client_info_get_client( cinfo );

		snd_seq_port_info_set_client( pinfo, client );
		snd_seq_port_info_set_port( pinfo, -1 );
		while( snd_seq_query_next_port( m_seqHandle, pinfo ) >= 0 )
		{
			// we need both READ and SUBS_READ
			if( ( snd_seq_port_info_get_capability( pinfo )
			     & ( SND_SEQ_PORT_CAP_READ |
					SND_SEQ_PORT_CAP_SUBS_READ ) ) ==
					( SND_SEQ_PORT_CAP_READ |
					  	SND_SEQ_PORT_CAP_SUBS_READ ) )
			{
				readablePorts.push_back( portName( cinfo, pinfo ) );
			}
			if( ( snd_seq_port_info_get_capability( pinfo )
			     & ( SND_SEQ_PORT_CAP_WRITE |
					SND_SEQ_PORT_CAP_SUBS_WRITE ) ) ==
					( SND_SEQ_PORT_CAP_WRITE |
					  	SND_SEQ_PORT_CAP_SUBS_WRITE ) )
			{
				writablePorts.push_back( portName( cinfo, pinfo ) );
			}
		}
	}

	m_seqMutex.unlock();


	snd_seq_client_info_free( cinfo );
	snd_seq_port_info_free( pinfo );

	if( m_readablePorts != readablePorts )
	{
		m_readablePorts = readablePorts;
		emit readablePortsChanged();
	}

	if( m_writablePorts != writablePorts )
	{
		m_writablePorts = writablePorts;
		emit writablePortsChanged();
	}

	// Re-attach anything whose device came back at a new address; see
	// include/MidiReconnect.h and include/MidiAlsaSeq.h (noticesPortChanges).
	m_reconnect.reconcile( m_readablePorts, m_writablePorts );
}



} // namespace lmms

#endif // LMMS_HAVE_ALSA
