/*
 * MidiPort.cpp - abstraction of MIDI-ports which are part of LMMS's MIDI-
 *                sequencing system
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

#include <QDomElement>

#include "MidiPort.h"
#include "MidiClient.h"
#include <algorithm>
#include <utility>

#include "MidiDummy.h"
#include "MidiEventProcessor.h"
#include "MidiReconnect.h"
#include "Note.h"
#include "Song.h"
#include "MidiController.h"


namespace lmms
{


static MidiDummy s_dummyClient;

//! CC 32: the low byte of a bank select (CC 0 is the high byte, MidiControllerBankSelect).
static constexpr int BankSelectLsb = 32;



MidiPort::MidiPort( const QString& name,
					MidiClient* client,
					MidiEventProcessor* eventProcessor,
					Model* parent,
					Mode mode ) :
	Model( parent ),
	m_readablePortsMenu( nullptr ),
	m_writablePortsMenu( nullptr ),
	m_midiClient( client ),
	m_midiEventProcessor( eventProcessor ),
	m_mode( static_cast<int>( mode ) ),
	m_inputChannelModel( 0, 0, MidiChannelCount, this, tr( "Input channel" ) ),
	m_outputChannelModel( 1, 0, MidiChannelCount, this, tr( "Output channel" ) ),
	m_inputControllerModel(MidiController::NONE, MidiController::NONE, MidiControllerCount - 1, this, tr( "Input controller" )),
	m_outputControllerModel(MidiController::NONE, MidiController::NONE, MidiControllerCount - 1, this, tr( "Output controller" )),
	m_fixedInputVelocityModel( -1, -1, MidiMaxVelocity, this, tr( "Fixed input velocity" ) ),
	m_fixedOutputVelocityModel( -1, -1, MidiMaxVelocity, this, tr( "Fixed output velocity" ) ),
	m_fixedOutputNoteModel( -1, -1, MidiMaxKey, this, tr( "Fixed output note" ) ),
	m_outputProgramModel( 1, 1, MidiProgramCount, this, tr( "Output MIDI program" ) ),
	m_outputBankMsbModel( -1, -1, MidiMaxVelocity, this, tr( "Output MIDI bank (MSB)" ) ),
	m_outputBankLsbModel( -1, -1, MidiMaxVelocity, this, tr( "Output MIDI bank (LSB)" ) ),
	m_baseVelocityModel( MidiMaxVelocity/2, 1, MidiMaxVelocity, this, tr( "Base velocity" ) ),
	m_readableModel( false, this, tr( "Receive MIDI-events" ) ),
	m_writableModel( false, this, tr( "Send MIDI-events" ) )
{
	m_midiClient->addPort( this );

	// The readable/writable flags are DEVICE-ASSIGNMENT state, not an edit the
	// user made: InstrumentTrack::autoAssignMidiDevice() flips them on every
	// track construction and destruction (InstrumentTrack.cpp:114, :213), on
	// every save (InstrumentTrack.cpp:1017, :1025), and from a piano-roll
	// click (PianoRoll.cpp:4299, PianoView.cpp:686). Journalled, those setValue
	// calls (AutomatableModel.cpp:317) each push an undo step for an assignment
	// nobody asked to undo - and on a machine with no ALSA sequencer the MIDI
	// client is the RAW MidiDummy (AudioEngine.cpp:1036, MidiClient.h:145), so
	// the save-time clear/restore pushed ONE step per render.render /
	// bounce.in_place / project.save and corrupted the undo contract
	// (tests/control-freeze-commands-transcript.py; the depth trace in
	// docs/UNDO-BOUNDS.md). Precedent for a model that is deliberately not
	// journalled: SongEditor.cpp:250 (zooming), AutomationEditor.cpp:115
	// (tension), AutomatableButton.cpp:220 (button-group members). Nothing is
	// lost by it: the flags are still written to the project by
	// MidiPort::saveSettings (:197-198) and still restored by loadSettings, and
	// a checkpoint taken on the PORT itself still captures them as attributes.
	m_readableModel.setJournalling( false );
	m_writableModel.setJournalling( false );

	// The constructor's \a mode parameter shadows mode() here, so read the word.
	const Mode initialMode = static_cast<Mode>( m_mode.load( std::memory_order_acquire ) );
	m_readableModel.setValue( initialMode == Mode::Input || initialMode == Mode::Duplex );
	m_writableModel.setValue( initialMode == Mode::Output || initialMode == Mode::Duplex );

	connect( &m_readableModel, SIGNAL(dataChanged()),
			this, SLOT(updateMidiPortMode()), Qt::DirectConnection );
	connect( &m_writableModel, SIGNAL(dataChanged()),
			this, SLOT(updateMidiPortMode()), Qt::DirectConnection );
	connect( &m_outputProgramModel, SIGNAL(dataChanged()),
			this, SLOT(updateOutputProgram()), Qt::DirectConnection );
	connect( &m_outputBankMsbModel, SIGNAL(dataChanged()),
			this, SLOT(updateOutputProgram()), Qt::DirectConnection );
	connect( &m_outputBankLsbModel, SIGNAL(dataChanged()),
			this, SLOT(updateOutputProgram()), Qt::DirectConnection );


	// when using with non-raw-clients we can provide buttons showing
	// our port-menus when being clicked
	if( m_midiClient->isRaw() == false )
	{
		updateReadablePorts();
		updateWritablePorts();

		// we want to get informed about port-changes!
		m_midiClient->connectRPChanged( this, SLOT(updateReadablePorts()));
		m_midiClient->connectWPChanged( this, SLOT(updateWritablePorts()));
	}

	updateMidiPortMode();
}




MidiPort::~MidiPort()
{
	// unsubscribe ports
	m_readableModel.setValue( false );
	m_writableModel.setValue( false );

	// and forget every assignment this port holds: a destroyed port must not
	// stay in the client's re-connection memory (0.3.0 row 18).
	m_midiClient->reconnect().forgetPort( this );

	// and finally unregister ourself
	m_midiClient->removePort( this );
}




void MidiPort::setName( const QString& name )
{
	setDisplayName( name );
	m_midiClient->applyPortName( this );
}




void MidiPort::setMode( Mode mode )
{
	// One release store: the event threads read this while the control thread
	// changes it (see MidiPort.h). Nothing here allocates or locks.
	m_mode.store( static_cast<int>( mode ), std::memory_order_release );
	m_midiClient->applyPortMode( this );
}




void MidiPort::setFeedbackWriteEnabled( bool enabled )
{
	if( enabled && !m_feedbackOutputRequested.exchange( true, std::memory_order_acq_rel ) )
	{
		// ONCE per port, not per toggle: the client sizes the port's capabilities
		// from capabilityMode(), which the flag above has just widened. The mode,
		// the channels and the subscriptions are not touched.
		m_midiClient->applyPortMode( this );
	}
	m_feedbackWrite.store( enabled, std::memory_order_release );
}




bool MidiPort::writeFeedback( const MidiEvent& event, const TimePos& time )
{
	// Same measurement as processOutEvent(): offered at the boundary this port
	// is, written only when the client was handed the event. Relaxed counters,
	// one acquire load: nothing here allocates, locks or logs.
	m_outputEventsOffered.fetch_add( 1, std::memory_order_relaxed );
	if( !m_feedbackWrite.load( std::memory_order_acquire ) ) { return false; }

	m_midiClient->processOutEventAt( event, time, this, 0 );
	m_outputEventsWritten.fetch_add( 1, std::memory_order_relaxed );
	return true;
}




void MidiPort::processInEvent( const MidiEvent& event, const TimePos& time )
{
	// mask event
	if( isInputEnabled() &&
		( inputChannel() == 0 || inputChannel()-1 == event.channel() ) )
	{
		MidiEvent inEvent = event;
		if( event.type() == MidiNoteOn ||
			event.type() == MidiNoteOff ||
			event.type() == MidiKeyPressure )
		{
			if( inEvent.key() < 0 || inEvent.key() >= NumKeys )
			{
				return;
			}

			if( fixedInputVelocity() >= 0 && inEvent.velocity() > 0 )
			{
				inEvent.setVelocity( fixedInputVelocity() );
			}
		}

		m_midiEventProcessor->processInEvent( inEvent, time );
	}
}




void MidiPort::processOutEvent( const MidiEvent& event, const TimePos& time, f_cnt_t offset )
{
	// The measurement, taken at the boundary this port is: an event was offered
	// to the output path, and - inside the gate below - the MIDI client was
	// actually handed it. Relaxed increments: no allocation, no lock, so the
	// audio path this runs on stays realtime-safe (see MidiPort.h).
	m_outputEventsOffered.fetch_add( 1, std::memory_order_relaxed );

	// When output is enabled, route midi events if the selected channel matches
	// the event channel or if there's no selected channel (value 0, represented by "--")
	if( isOutputEnabled() && ( outputChannel() == 0 || realOutputChannel() == event.channel() ) )
	{
		MidiEvent outEvent = event;

		if( fixedOutputVelocity() >= 0 && event.velocity() > 0 &&
			( event.type() == MidiNoteOn || event.type() == MidiKeyPressure ) )
		{
			outEvent.setVelocity( fixedOutputVelocity() );
		}

		if( fixedOutputNote() >= 0 &&
			( event.type() == MidiNoteOn || event.type() == MidiNoteOff || event.type() == MidiKeyPressure ) )
		{
			outEvent.setKey( fixedOutputNote() );
		}

		m_midiClient->processOutEventAt( outEvent, time, this, offset );
		m_outputEventsWritten.fetch_add( 1, std::memory_order_relaxed );
	}
}




void MidiPort::saveSettings( QDomDocument& doc, QDomElement& thisElement )
{
	m_inputChannelModel.saveSettings( doc, thisElement, "inputchannel" );
	m_outputChannelModel.saveSettings( doc, thisElement, "outputchannel" );
	m_inputControllerModel.saveSettings( doc, thisElement, "inputcontroller" );
	m_outputControllerModel.saveSettings( doc, thisElement, "outputcontroller" );
	m_fixedInputVelocityModel.saveSettings( doc, thisElement, "fixedinputvelocity" );
	m_fixedOutputVelocityModel.saveSettings( doc, thisElement, "fixedoutputvelocity" );
	m_fixedOutputNoteModel.saveSettings( doc, thisElement, "fixedoutputnote" );
	m_outputProgramModel.saveSettings( doc, thisElement, "outputprogram" );
	m_baseVelocityModel.saveSettings( doc, thisElement, "basevelocity" );
	// Q050-252.1: written only when set, so a project that never used a bank saves exactly the bytes it did before
	if( outputBankMsb() >= 0 ) { m_outputBankMsbModel.saveSettings( doc, thisElement, "outputbankmsb" ); }
	if( outputBankLsb() >= 0 ) { m_outputBankLsbModel.saveSettings( doc, thisElement, "outputbanklsb" ); }
	for( const DevicePreset& preset : m_devicePresets )
	{
		QDomElement element = doc.createElement( "devicepreset" );
		element.setAttribute( "name", preset.name );
		element.setAttribute( "port", preset.port );
		element.setAttribute( "channel", preset.channel );
		element.setAttribute( "bankmsb", preset.bankMsb );
		element.setAttribute( "banklsb", preset.bankLsb );
		element.setAttribute( "program", preset.program );
		thisElement.appendChild( element );
	}
	m_readableModel.saveSettings( doc, thisElement, "readable" );
	m_writableModel.saveSettings( doc, thisElement, "writable" );

	if( isInputEnabled() )
	{
		QString rp;
		for( Map::ConstIterator it = m_readablePorts.begin(); it != m_readablePorts.end(); ++it )
		{
			if( it.value() )
			{
				rp += it.key() + ",";
			}
		}
		// cut off comma
		if( rp.length() > 0 )
		{
			rp.truncate( rp.length() - 1 );
		}
		thisElement.setAttribute( "inports", rp );
	}

	// The destinations are written whether the output is on or off: switching it off keeps them (track.midi_out,
	// device.external_set's 'enabled' false), so a project saved then - and an undo step of the track journal,
	// which snapshots this element - must carry them. While it is off the map holds none of them; the port's own
	// record of the choice is m_writablePortsBeforeOff. A port that keeps none writes the attribute only while it
	// is on, exactly as before, so a project that never switched the output off saves the same bytes it did.
	const QStringList destinations = isOutputEnabled() ? selectedWritablePorts() : m_writablePortsBeforeOff;
	if( isOutputEnabled() || !destinations.isEmpty() )
	{
		thisElement.setAttribute( "outports", destinations.join( ',' ) );
	}
}




void MidiPort::loadSettings( const QDomElement& thisElement )
{
	m_inputChannelModel.loadSettings( thisElement, "inputchannel" );
	m_outputChannelModel.loadSettings( thisElement, "outputchannel" );
	m_inputControllerModel.loadSettings( thisElement, "inputcontroller" );
	m_outputControllerModel.loadSettings( thisElement, "outputcontroller" );
	m_fixedInputVelocityModel.loadSettings( thisElement, "fixedinputvelocity" );
	m_fixedOutputVelocityModel.loadSettings( thisElement, "fixedoutputvelocity" );
	m_fixedOutputNoteModel.loadSettings( thisElement, "fixedoutputnote" );
	// Bank and program load as ONE patch: a hardware synth is sent the result once, not each model's
	// intermediate state (an undo that changes the bank and the program must not step through a third patch)
	const int patchBefore[3] = { outputBankMsb(), outputBankLsb(), outputProgram() };
	m_patchBatch = true;
	m_outputProgramModel.loadSettings( thisElement, "outputprogram" );
	m_baseVelocityModel.loadSettings( thisElement, "basevelocity" );
	// Absent means "no bank" (an old project, or an undo back to before one was chosen): the value must be
	// put back to -1, not left at what the port held, so it is reset here rather than skipped
	for( auto [model, name] : { std::pair<IntModel*, const char*>{ &m_outputBankMsbModel, "outputbankmsb" },
		std::pair<IntModel*, const char*>{ &m_outputBankLsbModel, "outputbanklsb" } } )
	{
		if( thisElement.hasAttribute( name ) || !thisElement.namedItem( name ).isNull() ) { model->loadSettings( thisElement, name ); }
		else { model->setValue( -1 ); }
	}
	m_patchBatch = false;
	m_devicePresets.clear();
	for( QDomElement e = thisElement.firstChildElement( "devicepreset" ); !e.isNull() && m_devicePresets.size() < MaxDevicePresets;
		e = e.nextSiblingElement( "devicepreset" ) )
	{
		DevicePreset preset;
		preset.name = e.attribute( "name" ).left( MaxDevicePresetName );
		if( preset.name.isEmpty() || findDevicePreset( preset.name ) != nullptr ) { continue; }
		preset.port = e.attribute( "port" );
		preset.channel = std::clamp( e.attribute( "channel", "1" ).toInt(), 0, MidiChannelCount );
		preset.bankMsb = std::clamp( e.attribute( "bankmsb", "-1" ).toInt(), -1, MidiMaxVelocity );
		preset.bankLsb = std::clamp( e.attribute( "banklsb", "-1" ).toInt(), -1, MidiMaxVelocity );
		preset.program = std::clamp( e.attribute( "program", "1" ).toInt(), 1, MidiProgramCount );
		m_devicePresets.append( preset );
	}
	m_readableModel.loadSettings( thisElement, "readable" );
	m_writableModel.loadSettings( thisElement, "writable" );

	// restore connections

	if( isInputEnabled() )
	{
		QStringList rp = thisElement.attribute( "inports" ).split( ',' );
		for( Map::ConstIterator it = m_readablePorts.begin(); it != m_readablePorts.end(); ++it )
		{
			if( it.value() != ( rp.indexOf( it.key() ) != -1 ) )
			{
				subscribeReadablePort( it.key() );
			}
		}
		emit readablePortsChanged();
	}

	if( isOutputEnabled() )
	{
		QStringList wp = thisElement.attribute( "outports" ).split( ',' );
		for( Map::ConstIterator it = m_writablePorts.begin(); it != m_writablePorts.end(); ++it )
		{
			// subscribe the ports the file lists and UNsubscribe the ones it does not: restoring a track
			// (an undo of device.external_set, track.midi_out) must be able to leave a port, not only join one
			const bool listed = wp.indexOf( it.key() ) != -1;
			if( it.value() != listed )
			{
				subscribeWritablePort( it.key(), listed );
			}
		}
		emit writablePortsChanged();
	}
	else
	{
		// Switched off: the file's destinations are the ones it was set to, kept for the next enable and NOT
		// subscribed now (subscribing would switch the output on). A file that lists none keeps none - a project
		// saved before a disabled output carried its destinations loads exactly as it did.
		m_writablePortsBeforeOff.clear();
		for( const QString& port : thisElement.attribute( "outports" ).split( ',' ) )
		{
			if( !port.isEmpty() && !m_writablePortsBeforeOff.contains( port ) ) { m_writablePortsBeforeOff.append( port ); }
		}
	}
	// Send after restoring the subscriptions: a backend that writes synchronously would otherwise
	// deliver an undo's patch to the port that was active before the restore.
	if( patchBefore[0] != outputBankMsb() || patchBefore[1] != outputBankLsb() || patchBefore[2] != outputProgram() )
	{
		sendOutputPatch();
	}

	if( thisElement.hasAttribute( "basevelocity" ) == false )
	{
		// for projects created by LMMS < 0.9.92 there's no value for the base
		// velocity and for compat reasons we have to stick with maximum velocity
		// which did not allow note volumes > 100%
		m_baseVelocityModel.setValue( MidiMaxVelocity );
	}
}





void MidiPort::subscribeReadablePort( const QString& port, bool subscribe )
{
	m_readablePorts[port] = subscribe;

	// make sure, MIDI-port is configured for input
	if( subscribe == true && !isInputEnabled() )
	{
		m_readableModel.setValue( true );
	}

	m_midiClient->subscribeReadablePort( this, port, subscribe );

	// Remember the assignment by IDENTITY, not by the volatile address the name
	// carries (0.3.0 feature-list row 18, OWNER-31 item 7). This is the one call
	// that establishes or removes a controller binding - the project's
	// loadSettings, the GUI's port menu, and the re-connection itself all come
	// through here - so it is the one place the memory can be kept in step with
	// the subscription. An explicit unsubscribe is an explicit forget: a port a
	// user detached must not be silently re-attached when its device returns.
	MidiReconnect& memory = m_midiClient->reconnect();
	if( subscribe )
	{
		memory.remember( this, true, port );
	}
	else
	{
		memory.forget( this, true, port );
	}
}




void MidiPort::subscribeWritablePort( const QString& port, bool subscribe )
{
	m_writablePorts[port] = subscribe;

	// make sure, MIDI-port is configured for output
	if( subscribe == true && !isOutputEnabled() )
	{
		// A destination named while the output is off replaces what it was set to when it was switched
		// off: switching it on here must not subscribe the old ones as well (restoreWritablePorts).
		m_writablePortsBeforeOff.clear();
		m_writableModel.setValue( true );
	}
	m_midiClient->subscribeWritablePort( this, port, subscribe );

	// The output direction keeps its own assignment record: the same identity
	// reasoning applies to a re-plugged output port (0.3.0 row 18).
	MidiReconnect& memory = m_midiClient->reconnect();
	if( subscribe )
	{
		memory.remember( this, false, port );
	}
	else
	{
		memory.forget( this, false, port );
	}
}




QStringList MidiPort::selectedWritablePorts() const
{
	QStringList selected;
	for( Map::ConstIterator it = m_writablePorts.begin(); it != m_writablePorts.end(); ++it )
	{
		if( it.value() ) { selected.append( it.key() ); }
	}
	return selected;
}




void MidiPort::withdrawWritablePorts( bool wasEnabled )
{
	const QStringList selected = selectedWritablePorts();
	// 'enabled' false stops the output, it does not forget the ports it was set to (track.midi_out).
	// Only the switch OFF captures them: an update while it is already off (the input side changing)
	// must not overwrite them with the emptied map.
	if( wasEnabled ) { m_writablePortsBeforeOff = selected; }
	for( const QString& port : selected ) { subscribeWritablePort( port, false ); }
}




void MidiPort::restoreWritablePorts()
{
	const QStringList kept = m_writablePortsBeforeOff;
	m_writablePortsBeforeOff.clear();
	// The client re-created its own output port when the mode changed (MidiAlsaSeq::applyPortMode
	// deletes it while the output is off), so its subscriptions have to be made again - for the ports
	// it still offers: a device that went away while the output was off is not subscribed in its absence.
	const QStringList offered = m_midiClient->writablePorts();
	for( const QString& port : kept )
	{
		if( offered.contains( port ) ) { subscribeWritablePort( port, true ); }
	}
}




void MidiPort::clearWritablePorts()
{
	m_writablePortsBeforeOff.clear();
	for( const QString& port : selectedWritablePorts() ) { subscribeWritablePort( port, false ); }
	setWritable( false );
}




void MidiPort::updateMidiPortMode()
{
	// this small lookup-table makes everything easier
	static const Mode modeTable[2][2] =
	{
		{ Mode::Disabled, Mode::Output },
		{ Mode::Input, Mode::Duplex }
	} ;
	const bool wasWriting = isOutputEnabled();
	setMode( modeTable[m_readableModel.value()][m_writableModel.value()] );

	// check whether we have to dis-check items in connection-menu
	if( !isInputEnabled() )
	{
		for( Map::ConstIterator it = m_readablePorts.begin(); it != m_readablePorts.end(); ++it )
		{
			// subscribed?
			if( it.value() )
			{
				subscribeReadablePort( it.key(), false );
			}
		}
	}

	if( !isOutputEnabled() ) { withdrawWritablePorts( wasWriting ); }
	else if( !wasWriting ) { restoreWritablePorts(); }

	emit readablePortsChanged();
	emit writablePortsChanged();
	emit modeChanged();

	if( Engine::getSong() )
	{
		Engine::getSong()->setModified();
	}
}




void MidiPort::updateReadablePorts()
{
	// first save all selected ports
	QStringList selectedPorts;
	for( Map::ConstIterator it = m_readablePorts.begin(); it != m_readablePorts.end(); ++it )
	{
		if( it.value() )
		{
			selectedPorts.push_back( it.key() );
		}
	}

	m_readablePorts.clear();
	const QStringList& wp = m_midiClient->readablePorts();
	// now insert new ports and restore selections
	for (const auto& port : wp)
	{
		m_readablePorts[port] = (selectedPorts.indexOf(port) != -1);
	}

	emit readablePortsChanged();
}




void MidiPort::updateWritablePorts()
{
	// first save all selected ports
	QStringList selectedPorts;
	for( Map::ConstIterator it = m_writablePorts.begin(); it != m_writablePorts.end(); ++it )
	{
		if( it.value() )
		{
			selectedPorts.push_back( it.key() );
		}
	}

	m_writablePorts.clear();
	const QStringList & wp = m_midiClient->writablePorts();
	// now insert new ports and restore selections
	for (const auto& port : wp)
	{
		m_writablePorts[port] = (selectedPorts.indexOf(port) != -1);
	}

	emit writablePortsChanged();
}




void MidiPort::updateOutputProgram()
{
	if( m_patchBatch ) { return; }  // setOutputPatch() sends once, after it has set all three
	sendOutputPatch();
}




void MidiPort::sendOutputPatch()
{
	// Bank select first (CC 0 = MSB, CC 32 = LSB), then the program change that makes it take effect.
	// A bank of -1 sends no select: a port that never chose one sends exactly the program change it always did.
	const int channel = realOutputChannel();
	if( outputBankMsb() >= 0 )
	{
		processOutEvent( MidiEvent( MidiControlChange, channel, MidiControllerBankSelect, outputBankMsb() ) );
	}
	if( outputBankLsb() >= 0 )
	{
		processOutEvent( MidiEvent( MidiControlChange, channel, BankSelectLsb, outputBankLsb() ) );
	}
	processOutEvent( MidiEvent( MidiProgramChange, channel, outputProgram()-1 ) );
}




bool MidiPort::setOutputPatch( int bankMsb, int bankLsb, int program, bool force )
{
	const bool changed = bankMsb != outputBankMsb() || bankLsb != outputBankLsb() || program != outputProgram();
	m_patchBatch = true;
	m_outputBankMsbModel.setValue( bankMsb );
	m_outputBankLsbModel.setValue( bankLsb );
	m_outputProgramModel.setValue( program );
	m_patchBatch = false;
	if( !changed && !force ) { return false; }
	sendOutputPatch();
	return true;
}




const MidiPort::DevicePreset* MidiPort::findDevicePreset( const QString& name ) const
{
	for( const DevicePreset& preset : m_devicePresets )
	{
		if( preset.name == name ) { return &preset; }
	}
	return nullptr;
}




bool MidiPort::setDevicePreset( const DevicePreset& preset )
{
	for( DevicePreset& existing : m_devicePresets )
	{
		if( existing.name == preset.name ) { existing = preset; return true; }
	}
	if( m_devicePresets.size() >= MaxDevicePresets ) { return false; }
	m_devicePresets.append( preset );
	return true;
}




bool MidiPort::removeDevicePreset( const QString& name )
{
	for( int i = 0; i < m_devicePresets.size(); ++i )
	{
		if( m_devicePresets[i].name == name ) { m_devicePresets.removeAt( i ); return true; }
	}
	return false;
}




void MidiPort::rebindClientForTest( MidiClient* client )
{
	m_midiClient->removePort( this );
	m_midiClient = client;
	m_midiClient->addPort( this );
	if( !m_midiClient->isRaw() )
	{
		updateReadablePorts();
		updateWritablePorts();
	}
}




void MidiPort::invalidateCilent()
{
	m_midiClient = &s_dummyClient;
}


} // namespace lmms
