/*
 * MidiWinMMDeviceRefresh.h - the portable half of a WinMM device-list refresh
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

#ifndef LMMS_MIDI_WINMM_DEVICE_REFRESH_H
#define LMMS_MIDI_WINMM_DEVICE_REFRESH_H

#include <iterator>

#include <QStringList>

#include "MidiClient.h"

namespace lmms
{

/*! Cluster new-p14-180: what MidiWinMM::updateDeviceList() does once the devices are reopened.
 *
 *  The WinMM client closes every handle, reopens the current device list and publishes the
 *  reopened outputs to its MidiWinMMOutput, then calls \c apply() BEFORE it starts any reopened
 *  input, so no WinMM callback reads \a inputSubs while it is edited. Everything here runs on
 *  the GUI thread (the device watch's timer); nothing runs on the audio thread.
 *
 *  The steps are portable on purpose: MidiWinMM.cpp is compiled only on Windows, and the
 *  regression drives this same code through a fake client with real MidiPorts.
 */
class MidiWinMMDeviceRefresh
{
public:
	/*! @param client       the refreshed client; its readablePorts()/writablePorts() are the
	 *                      reopened input/output device names
	 *  @param inputSubs    the client's input subscriptions, keyed by device name
	 *  @param emitChanged  emits the client's readablePortsChanged()/writablePortsChanged()
	 *  @return the subscriptions the client's reconnect memory re-established */
	template<typename SubMap, typename EmitChanged>
	static int apply( MidiClient& client, SubMap& inputSubs, EmitChanged emitChanged )
	{
		// (a) A subscription whose device is gone is dropped, as the port drops its selection in
		// (b); one whose device is still present stays. The output side does the same in
		// MidiWinMMOutput::setDevices().
		retainPresent( inputSubs, client.readablePorts() );
		// (b) The ports re-read the lists (MidiPort::updateReadablePorts/updateWritablePorts).
		emitChanged();
		// (c) A device that was lost and is back is re-subscribed through the port.
		return client.reconnect().reconcile( client.readablePorts(), client.writablePorts() );
	}

	//! Erases every entry of @a subs whose device name is not in @a present.
	template<typename SubMap>
	static void retainPresent( SubMap& subs, const QStringList& present )
	{
		for( auto it = subs.begin(); it != subs.end(); )
		{
			it = present.contains( it.key() ) ? std::next( it ) : subs.erase( it );
		}
	}
};

} // namespace lmms

#endif // LMMS_MIDI_WINMM_DEVICE_REFRESH_H
