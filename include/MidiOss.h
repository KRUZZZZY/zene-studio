/*
 * MidiOss.h - OSS raw MIDI client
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

#ifndef LMMS_MIDI_OSS_H
#define LMMS_MIDI_OSS_H

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_OSS

#include <atomic>
#include <cstdint>
#include <future>
#include <memory>
#include <thread>

#include <QThread>

#include "MidiClient.h"


namespace lmms
{


class MidiOss : public QThread, public MidiClientRaw
{
	Q_OBJECT
public:
	MidiOss();
	~MidiOss() override;

	static QString probeDevice();

	/*! The output bytes that were not delivered: refused because the (non-blocking) output
	 *  pipe was full or its write failed, or read by the writer but never taken by the
	 *  device. Counted, never lost silently, as in MidiAlsaRaw and MidiSndio. */
	std::uint64_t outputQueueOverflowCount() const noexcept override;

	inline static QString name()
	{
		return( QT_TRANSLATE_NOOP( "MidiSetupWidget",
			"OSS Raw-MIDI (Open Sound System)" ) );
	}

	inline static QString configSection()
	{
		return "midioss";
	}

protected:
	void sendByte( const unsigned char c ) override;
	void run() override;


private:
	struct OutputWriter;
	static void runWriter( std::shared_ptr<OutputWriter> out );

	static bool openOutputPipe( int fds[2] );

	int m_fd;
	std::atomic<bool> m_quit;
	int m_outPipe[2];
	std::shared_ptr<OutputWriter> m_output;
	std::thread m_writer;
	std::future<void> m_writerDone;
} ;


} // namespace lmms


#endif // LMMS_HAVE_OSS

#endif // LMMS_MIDI_OSS_H
