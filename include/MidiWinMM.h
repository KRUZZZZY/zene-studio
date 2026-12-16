/*
 * MidiWinMM.h - WinMM MIDI client
 *
 * Copyright (c) 2008-2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_MIDI_WINMM_H
#define LMMS_MIDI_WINMM_H

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_WINMM
#include <windows.h>
#include <mmsystem.h>

#include <QStringList>
#include <QTimer>

#include "MidiClient.h"
#include "MidiInputGate.h"
#include "MidiPort.h"
#include "MidiWinMMDeviceWatch.h"
#include "MidiWinMMOutput.h"


class QLineEdit;


namespace lmms
{


class MidiWinMM : public QObject, public MidiClient
{
	Q_OBJECT
public:
	MidiWinMM();
	virtual ~MidiWinMM();

	//! Refuses later input and waits out a callback in flight (Q050-488).
	void stopInput() override
	{
		m_inputGate.close();
	}

	inline static QString probeDevice()
	{
		return QString(); // no midi device name
	}


	inline static QString name()
	{
		return QT_TRANSLATE_NOOP( "MidiSetupWidget", "WinMM MIDI" );
	}

	inline static QString configSection()
	{
		return QString(); // no configuration settings
	}



	virtual void processOutEvent( const MidiEvent & _me,
						const TimePos & _time,
						const MidiPort * _port );

	virtual void applyPortMode( MidiPort * _port );
	virtual void removePort( MidiPort * _port );


	// list devices as ports
	virtual QStringList readablePorts() const
	{
		return m_inputDevices.values();
	}

	virtual QStringList writablePorts() const
	{
		return m_outputDevices.values();
	}

	// return name of port which specified MIDI event came from
	virtual QString sourcePortName( const MidiEvent & ) const;

	// (un)subscribe given MidiPort to/from destination-port
	virtual void subscribeReadablePort( MidiPort * _port,
						const QString & _dest,
						bool _subscribe = true );
	virtual void subscribeWritablePort( MidiPort * _port,
						const QString & _dest,
						bool _subscribe = true );
	virtual void connectRPChanged( QObject * _receiver,
							const char * _member )
	{
		connect( this, SIGNAL( readablePortsChanged() ),
							_receiver, _member );
	}

	virtual void connectWPChanged( QObject * _receiver,
							const char * _member )
	{
		connect( this, SIGNAL( writablePortsChanged() ),
							_receiver, _member );
	}

	virtual bool isRaw() const
	{
		return false;
	}

	//! Cluster new-p14-180: the device watch re-reads the WinMM device list every two seconds
	//! and a change refreshes the ports and runs the reconnect memory (MidiWinMMDeviceRefresh).
	bool noticesPortChanges() const override
	{
		return true;
	}

	//! Cluster new-p9-276: realtime output is handed to a bounded queue; the worker drains it.
	//! Cluster new-p15-126: an event WinMM has no short message for (SysEx) is refused and
	//! counted here too, so the refusal is visible through the MIDI status the client already
	//! reports instead of only happening.
	std::uint64_t outputQueueOverflowCount() const noexcept override
	{
		return m_output.overflowCount();
	}


private:// slots:
	//! Closes and reopens every device, then lets MidiWinMMDeviceRefresh bring the subscriptions,
	//! the port lists and the reconnect memory up to date (cluster new-p14-180).
	//! Reached from the device watch's timer on the GUI thread.
	void updateDeviceList();

	//! "in:" / "out:" prefixed names of every WinMM device, in index order: the watch's probe.
	QStringList probeDeviceNames() const;


private:
	//! Opens every device and publishes the outputs; the inputs are not started yet.
	void openDevices();
	//! midiInStart() on every opened input, once the subscriptions are final.
	void startInputDevices();
	void closeDevices();

	static void WINAPI CALLBACK inputCallback( HMIDIIN _hm, UINT _msg,
						DWORD_PTR _inst,
						DWORD_PTR _param1,
							DWORD_PTR _param2 );
	void handleInputEvent( HMIDIIN _hm, DWORD _ev );

	//! Cluster new-p9-276: the WinMM device side of the bounded output. It is only called by
	//! the MidiWinMMOutput worker, so a blocking midiOutShortMsg() is off the audio thread.
	class WinMMSink final : public MidiWinMMSink
	{
	public:
		void send( std::uintptr_t device, std::uint32_t message ) override
		{
			midiOutShortMsg( static_cast<HMIDIOUT>( reinterpret_cast<void*>( device ) ),
				static_cast<DWORD>( message ) );
		}
	};

	//! Declared before m_output so it outlives the output worker. Cluster new-p9-276.
	WinMMSink m_outputSink;
	MidiWinMMOutput m_output;

	MidiInputGate m_inputGate;

	//! WinMM sends no device-change notification, so the list is polled (GUI thread) and a
	//! change calls updateDeviceList(). Cluster new-p14-180.
	static constexpr int DeviceWatchIntervalMs = 2000;
	MidiWinMMDeviceWatch m_deviceWatch;
	QTimer m_deviceTimer;
	QMap<HMIDIIN, QString> m_inputDevices;
	QMap<HMIDIOUT, QString> m_outputDevices;

	// subscriptions
	using SubMap = QMap<QString, MidiPortList>;
	SubMap m_inputSubs;


signals:
	void readablePortsChanged();
	void writablePortsChanged();

} ;


} // namespace lmms

#endif // LMMS_HAVE_WINMM

#endif // LMMS_MIDI_WINMM_H
