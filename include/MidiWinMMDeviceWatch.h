/*
 * MidiWinMMDeviceWatch.h - notices a change of the WinMM device list and asks for a refresh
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

#ifndef LMMS_MIDI_WINMM_DEVICE_WATCH_H
#define LMMS_MIDI_WINMM_DEVICE_WATCH_H

#include <functional>
#include <utility>

#include <QStringList>

namespace lmms
{

/*! Cluster new-p14-180: the notification half of a WinMM device refresh.
 *
 *  WinMM sends no device-change callback, so MidiWinMM polls the device names from a timer on
 *  the GUI thread and hands each reading to \c poll(). The first reading is only remembered
 *  (the client has just opened exactly those devices); a later reading that differs triggers
 *  the refresh callback once, and an identical reading does nothing, so a steady list never
 *  closes and reopens a device or discards queued output.
 *
 *  Both callbacks run on the thread that calls \c poll() (the GUI thread), so there is no
 *  locking here and nothing runs on the audio thread. The class is portable on purpose: the
 *  Windows translation unit only supplies the probe and the refresh, and a regression drives
 *  the same \c poll() with scripted device lists.
 */
class MidiWinMMDeviceWatch
{
public:
	//! Names of the input devices followed by the output devices, in WinMM index order.
	using Probe = std::function<QStringList()>;
	using Refresh = std::function<void()>;

	MidiWinMMDeviceWatch( Probe probe, Refresh refresh ) :
		m_probe( std::move( probe ) ),
		m_refresh( std::move( refresh ) )
	{
	}

	//! Remembers the current list without refreshing (the client has just opened it).
	void prime()
	{
		m_last = m_probe();
		m_primed = true;
	}

	//! @return true if the list changed and the refresh callback ran.
	bool poll()
	{
		const QStringList now = m_probe();
		if( !m_primed )
		{
			m_last = now;
			m_primed = true;
			return false;
		}
		if( now == m_last )
		{
			return false;
		}
		m_last = now;
		m_refresh();
		return true;
	}

private:
	Probe m_probe;
	Refresh m_refresh;
	QStringList m_last;
	bool m_primed = false;
};

} // namespace lmms

#endif // LMMS_MIDI_WINMM_DEVICE_WATCH_H
