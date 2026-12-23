/*
 * MidiOss.cpp - OSS raw MIDI client
 *
 * Copyright (c) 2005-2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#include "MidiOss.h"

#ifdef LMMS_HAVE_OSS

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <QtGlobal>

#include "ConfigManager.h"


extern "C" ssize_t zeneOssDeviceWrite( int, const void*, std::size_t );
extern "C" int zeneOssDeviceClose( int );
extern "C" int zeneOssDevicePoll( struct pollfd*, nfds_t, int );
extern "C" ssize_t zeneOssPipeWrite( int, const void*, std::size_t );

namespace lmms
{


//! How long teardown waits for the writer to drain before it abandons a stalled write.
static constexpr auto writerTeardownGrace = std::chrono::milliseconds( 1000 );

//! How long stopWorker() waits for the reader before it says so; it then keeps waiting,
//! because the reader is only ever joined, never terminated (cluster new-p9-279).
static constexpr unsigned long StopWarnAfterMs = 2000;

/*! The reader's device-poll timeout. The wake pipe is the shutdown path, so this is only
 *  the backstop: an idle device is left as soon as a wake byte arrives, and this bound
 *  keeps a lost wake byte (a full pipe drops nothing, but a failed write is silent) from
 *  turning teardown into an unbounded wait. */
static constexpr int IdleTimeoutMs = 100;


//! The writer's share of the output path: the device fd and the read end of the pipe.
//! The writer OWNS the device descriptor: it closes it when it has written everything it
//! was given. A teardown that abandons a stalled write therefore cannot close a
//! descriptor the writer is still using, so a queued byte can never land on a closed -
//! or, worse, a reused - descriptor.
struct MidiOss::OutputWriter
{
	int fd = -1;
	int readFd = -1;
	std::promise<void> finished;
	//! Output bytes never delivered: refused by sendByte() (pipe full or a failed
	//! pipe write) or read by the writer but never taken by the device. Producers
	//! (possibly the audio thread) only ever increment it on the refusal path, so
	//! it must stay lock-free; the writer increments it for its own losses.
	std::atomic<std::uint64_t> dropped{0};

	static_assert( std::atomic<std::uint64_t>::is_always_lock_free,
		"sendByte() must never take a lock for the refused-byte count" );
};


//! Creates the output pipe. Its write end is non-blocking, so sendByte() never waits on it.
bool MidiOss::openOutputPipe( int fds[2] )
{
	if( ::pipe( fds ) != 0 )
	{
		return false;
	}
	if( ::fcntl( fds[1], F_SETFL, ::fcntl( fds[1], F_GETFL ) | O_NONBLOCK ) < 0 )
	{
		::close( fds[0] );
		::close( fds[1] );
		fds[0] = -1;
		fds[1] = -1;
		return false;
	}
	return true;
}


//! The stop pipe: the write end is non-blocking, so a stop request never waits.
bool MidiOss::openWakePipe( int fds[2] )
{
	if( ::pipe( fds ) != 0 )
	{
		fds[0] = -1;
		fds[1] = -1;
		return false;
	}
	if( ::fcntl( fds[1], F_SETFL, ::fcntl( fds[1], F_GETFL ) | O_NONBLOCK ) < 0 )
	{
		::close( fds[0] );
		::close( fds[1] );
		fds[0] = -1;
		fds[1] = -1;
		return false;
	}
	return true;
}


void MidiOss::closeWakePipe()
{
	for( int& fd : m_wakePipe )
	{
		if( fd >= 0 )
		{
			::close( fd );
			fd = -1;
		}
	}
}


void MidiOss::wakeWorker()
{
	if( m_wakePipe[1] >= 0 )
	{
		const char wake = 1;
		[[maybe_unused]] const ssize_t written = ::write( m_wakePipe[1], &wake, 1 );
	}
}


void MidiOss::stopWorker()
{
	if( !isRunning() )
	{
		return;
	}
	m_quit.store( true );
	wakeWorker();
	if( !wait( StopWarnAfterMs ) )
	{
		qWarning( "MidiOss: the reader did not stop within %lu ms; waiting for it instead of "
			"terminating it", StopWarnAfterMs );
		wait();
	}
}


MidiOss::MidiOss() :
	MidiClientRaw(),
	m_fd( -1 ),
	m_quit( false ),
	m_outPipe{ -1, -1 },
	m_wakePipe{ -1, -1 }
{
	QString dev = probeDevice();

	// The descriptor is shared by the reader and the output writer and is opened
	// non-blocking: the reader only reads after poll() reported input, so a
	// blocking read could still park it there (a spurious POLLIN, or a byte
	// landing between poll and read), where neither the quit flag nor the wake
	// pipe can reach it. Non-blocking, that read answers EAGAIN at once and the
	// loop re-checks the flag. The writer retries a write the device refuses
	// with EAGAIN/EWOULDBLOCK instead of dropping it (see runWriter()).
	m_fd = ::open( dev.toLocal8Bit().constData(), O_RDWR | O_NONBLOCK );
	if( m_fd < 0 )
	{
		m_fd = ::open( dev.toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK );
	}
	if( m_fd < 0 )
	{
		return;
	}

	if( !openOutputPipe( m_outPipe ) )
	{
		zeneOssDeviceClose( m_fd );
		m_fd = -1;
		return;
	}

	if( !openWakePipe( m_wakePipe ) )
	{
		::close( m_outPipe[0] );
		::close( m_outPipe[1] );
		m_outPipe[0] = -1;
		m_outPipe[1] = -1;
		zeneOssDeviceClose( m_fd );
		m_fd = -1;
		return;
	}

	start( QThread::LowPriority );

	m_output = std::make_shared<OutputWriter>();
	m_output->fd = m_fd;
	m_output->readFd = m_outPipe[0];
	m_writerDone = m_output->finished.get_future();
	m_writer = std::thread( &MidiOss::runWriter, m_output );
}




MidiOss::~MidiOss()
{
	// Joined, never terminated: the wake pipe ends an idle poll at once, and the idle
	// timeout is the backstop (cluster new-p9-279).
	stopWorker();

	if( m_output )
	{
		// Closing the write end is the end of the queue: the writer writes what is still
		// queued, then closes the device descriptor it owns.
		::close( m_outPipe[1] );
		m_outPipe[1] = -1;

		// A writer blocked inside the device write cannot be stopped from outside without
		// corrupting the device state, so it is abandoned instead of terminated. It keeps
		// its own descriptor and closes it when the write returns; nothing here touches it
		// again, so the bytes queued behind the stalled write are still delivered to the
		// device they were meant for.
		if( m_writerDone.wait_for( writerTeardownGrace ) == std::future_status::ready )
		{
			m_writer.join();
		}
		else
		{
			m_writer.detach();
		}

		// The descriptor belongs to the writer from here on: it closes it when it is done
		// with it. The reader thread above has stopped, so nothing else uses it.
		m_fd = -1;
	}
	else if( m_fd >= 0 )
	{
		// No writer ever took the descriptor (the output path was never opened), so it
		// is closed here.
		zeneOssDeviceClose( m_fd );
		m_fd = -1;
	}

	// The reader is joined, so nothing polls the wake pipe any more.
	closeWakePipe();
}




QString MidiOss::probeDevice()
{
	QString dev = ConfigManager::inst()->value( "midioss", "device" );
	if( dev.isEmpty() )
	{
		if( getenv( "MIDIDEV" ) != nullptr )
		{
			return getenv( "MIDIDEV" );
		}
#ifdef __NetBSD__
		return "/dev/rmidi0";
#else
		return "/dev/midi";
#endif
	}
	return dev;
}




void MidiOss::sendByte( const unsigned char c )
{
	if( m_fd < 0 || m_outPipe[1] < 0 )
	{
		return;
	}

	// The pipe's write end is non-blocking (openOutputPipe()), so this never waits
	// for space - the caller may be the audio thread. A write interrupted by a
	// signal wrote nothing and the same byte is retried at once; any other failure
	// (EAGAIN when the pipe is full, or a dead pipe) refuses the byte and counts
	// it, as the full bounded queues of MidiAlsaRaw/MidiSndio count theirs. No
	// allocation, lock or log on this path.
	while( true )
	{
		const ssize_t queued = zeneOssPipeWrite( m_outPipe[1], &c, 1 );
		if( queued == 1 )
		{
			return;
		}
		if( queued < 0 && errno == EINTR )
		{
			continue;
		}
		if( m_output )
		{
			m_output->dropped.fetch_add( 1, std::memory_order_relaxed );
		}
		return;
	}
}


std::uint64_t MidiOss::outputQueueOverflowCount() const noexcept
{
	return m_output ? m_output->dropped.load( std::memory_order_relaxed ) : 0;
}




extern "C" __attribute__((weak)) ssize_t zeneOssDeviceWrite( int fd, const void* buf, size_t size )
{
	return ::write( fd, buf, size );
}

extern "C" __attribute__((weak)) int zeneOssDevicePoll( struct pollfd* fds, nfds_t count, int timeoutMs )
{
	return ::poll( fds, count, timeoutMs );
}

extern "C" __attribute__((weak)) int zeneOssDeviceClose( int fd )
{
	return ::close( fd );
}

extern "C" __attribute__((weak)) ssize_t zeneOssPipeWrite( int fd, const void* buf, size_t size )
{
	return ::write( fd, buf, size );
}

//! The only thread that writes to the device, so a blocking write() here cannot hold up the caller.
void MidiOss::runWriter( std::shared_ptr<OutputWriter> out )
{
	char buf[0x100];
	while( true )
	{
		const ssize_t n = ::read( out->readFd, buf, sizeof( buf ) );
		if( n < 0 && errno == EINTR )
		{
			continue;
		}
		if( n <= 0 )
		{
			break;
		}
		for( size_t done = 0; done < static_cast<size_t>( n ); )
		{
			const ssize_t written = zeneOssDeviceWrite( out->fd, buf + done, static_cast<size_t>( n ) - done );
			if( written <= 0 )
			{
				if( errno == EINTR )
				{
					continue;
				}
				if( errno == EAGAIN || errno == EWOULDBLOCK )
				{
					// The descriptor is non-blocking (so the reader's read cannot
					// park shutdown): a full device buffer refuses this write for
					// now. Retry the same bytes after a short pause instead of
					// dropping them; a device that never drains leaves this thread
					// in the retry, which teardown abandons exactly as it abandoned
					// a writer blocked in a blocking write.
					std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
					continue;
				}
				// The device never took the rest of this batch: count it as
				// undelivered instead of discarding it silently.
				out->dropped.fetch_add(
					static_cast<std::uint64_t>( static_cast<size_t>( n ) - done ),
					std::memory_order_relaxed );
				break;
			}
			done += static_cast<size_t>( written );
		}
	}
	::close( out->readFd );
	// The writer owns the device descriptor and closes it, and only it. A teardown that
	// abandoned a stalled write must not close it: the writer may still be writing to it.
	zeneOssDeviceClose( out->fd );
	out->finished.set_value();
}




//! True when poll() reports that the device has failed or vanished; says so once.
static bool reportDeviceFailure( short revents )
{
	if( ( revents & ( POLLERR | POLLHUP | POLLNVAL ) ) == 0 )
	{
		return false;
	}
	qWarning( "MidiOss: the MIDI input device failed or was disconnected (poll events 0x%x); "
		"input is stopped", static_cast<unsigned>( revents ) );
	return true;
}




void MidiOss::run()
{
	while( m_quit.load() == false && m_fd >= 0 )
	{
		// The device, and the stop pipe as the last entry: a stop request returns this
		// poll at once instead of after IdleTimeoutMs (cluster new-p9-279).
		struct pollfd fds[2];
		fds[0].fd = m_fd;
		fds[0].events = POLLIN;
		fds[0].revents = 0;
		const bool watchWake = m_wakePipe[0] >= 0;
		if( watchWake )
		{
			fds[1].fd = m_wakePipe[0];
			fds[1].events = POLLIN;
			fds[1].revents = 0;
		}
		int ret = zeneOssDevicePoll( fds, watchWake ? 2 : 1, IdleTimeoutMs );
		if( ret < 0 )
		{
			if( errno == EINTR )
			{
				continue;
			}
			qWarning( "MidiOss: polling the MIDI input device failed (errno %d); input is stopped", errno );
			break;
		}
		if( watchWake && fds[1].revents != 0 )
		{
			// The stop pipe: the destructor asked for the reader to finish.
			break;
		}
		if( ret == 0 )
		{
			continue;
		}
		if( !( fds[0].revents & POLLIN ) )
		{
			// POLLHUP / POLLERR / POLLNVAL without POLLIN: the device is gone and poll()
			// reports it again at once, so polling on would spin. Stop reading.
			if( reportDeviceFailure( fds[0].revents ) )
			{
				break;
			}
			continue;
		}
		char buf[0x100];
		ssize_t n = ::read( m_fd, buf, sizeof( buf ) );
		if( n < 0 )
		{
			if( errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK )
			{
				continue;
			}
			qWarning( "MidiOss: MIDI input read failed (errno %d); input is stopped", errno );
			break;
		}
		if( n == 0 )
		{
			break;
		}
		for( ssize_t i = 0; i < n; ++i )
		{
			parseData( static_cast<unsigned char>( buf[i] ) );
		}
	}
}


} // namespace lmms

#endif // LMMS_HAVE_OSS
