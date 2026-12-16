/*
 * MidiPort.h - abstraction of MIDI ports which are part of LMMS' MIDI
 *              sequencing system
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

#ifndef LMMS_MIDI_PORT_H
#define LMMS_MIDI_PORT_H

#include <atomic>

#include <QString>
#include <QList>
#include <QMap>
#include <QStringList>
#include <QVector>

#include "Midi.h"
#include "TimePos.h"
#include "AutomatableModel.h"

namespace lmms
{

class MidiClient;
class MidiEvent;
class MidiEventProcessor;

namespace gui
{

class MidiPortMenu;
class ControllerConnectionDialog;
class InstrumentMidiIOView;

}


// class for abstraction of MIDI-port
class MidiPort : public Model, public SerializingObject
{
	Q_OBJECT
	mapPropertyFromModel(int,inputChannel,setInputChannel,m_inputChannelModel);
	mapPropertyFromModel(int,outputChannel,setOutputChannel,m_outputChannelModel);
	mapPropertyFromModel(int,inputController,setInputController,m_inputControllerModel);
	mapPropertyFromModel(int,outputController,setOutputController,m_outputControllerModel);
	mapPropertyFromModel(int,fixedInputVelocity,setFixedInputVelocity,m_fixedInputVelocityModel);
	mapPropertyFromModel(int,fixedOutputVelocity,setFixedOutputVelocity,m_fixedOutputVelocityModel);
	mapPropertyFromModel(int,fixedOutputNote,setFixedOutputNote,m_fixedOutputNoteModel);
	mapPropertyFromModel(int,outputProgram,setOutputProgram,m_outputProgramModel);
	mapPropertyFromModel(int,outputBankMsb,setOutputBankMsb,m_outputBankMsbModel);
	mapPropertyFromModel(int,outputBankLsb,setOutputBankLsb,m_outputBankLsbModel);
	mapPropertyFromModel(int,baseVelocity,setBaseVelocity,m_baseVelocityModel);
	mapPropertyFromModel(bool,isReadable,setReadable,m_readableModel);
	mapPropertyFromModel(bool,isWritable,setWritable,m_writableModel);
public:
	using Map = QMap<QString, bool>;

	/*! Q050-252.1: one saved setting of the External MIDI device - what a hardware synth is told: the output
	 *  port, the channel, the bank (CC 0 / CC 32, -1 = "send none") and the program (1..128, as the PROG box
	 *  counts). Saved with the port, recalled through device.external_preset_recall. */
	struct DevicePreset
	{
		QString name;
		QString port;      //!< empty: no port named
		int channel = 1;   //!< 0..16 (0 keeps each note's own)
		int bankMsb = -1;  //!< -1 or 0..127
		int bankLsb = -1;  //!< -1 or 0..127
		int program = 1;   //!< 1..128
	};
	static constexpr int MaxDevicePresets = 64;
	static constexpr int MaxDevicePresetName = 64;

	enum class Mode
	{
		Disabled,	// don't route any MIDI-events (default)
		Input,		// from MIDI-client to MIDI-event-processor
		Output,		// from MIDI-event-processor to MIDI-client
		Duplex		// both directions
	} ;

	MidiPort( const QString& name,
			MidiClient* client,
			MidiEventProcessor* eventProcessor,
			Model* parent = nullptr,
			Mode mode = Mode::Disabled );
	~MidiPort() override;

	void setName( const QString& name );

	Mode mode() const
	{
		return static_cast<Mode>(m_mode.load(std::memory_order_acquire));
	}

	void setMode( Mode mode );

	// ONE load each: two calls to mode() could straddle a setMode() on the control
	// thread and judge a mode that never existed (cluster 5137).
	bool isInputEnabled() const
	{
		const Mode current = mode();
		return current == Mode::Input || current == Mode::Duplex;
	}

	bool isOutputEnabled() const
	{
		const Mode current = mode();
		return current == Mode::Output || current == Mode::Duplex;
	}

	/*! LED feedback's own write path (cluster 5137). A controller's feedback used
	 *  to move the port to Duplex and point its output channel at the control's
	 *  channel, then give both back: the control thread rewrote mode() under the
	 *  MIDI input thread's gates, and the client's subscriptions with it. Now the
	 *  feedback write does not depend on mode() or the output channel at all: it
	 *  is gated on this port's own atomic flag, and the mode, channels and
	 *  subscriptions are never touched by a feedback toggle.
	 *
	 *  setFeedbackWriteEnabled() is the flag; the first enable also asks the
	 *  client ONCE for an output capability (requestFeedbackOutput()), because a
	 *  client such as ALSA needs an output port to exist for the write to leave -
	 *  and a toggle after that costs one atomic store. */
	void setFeedbackWriteEnabled( bool enabled );
	bool feedbackWriteEnabled() const
	{
		return m_feedbackWrite.load( std::memory_order_acquire );
	}

	/*! Hands \a event to the client when the feedback flag is on. Counted as
	 *  offered either way (see outputEventsOffered()) and as written only when it
	 *  reached the client. Returns whether it was written. No lock, allocation or
	 *  log: callable from the MIDI input thread. */
	bool writeFeedback( const MidiEvent& event, const TimePos& time = TimePos() );

	/*! Whether the CLIENT should give this port an output side: the mode says
	 *  so, or feedback asked for one. The mode itself is untouched by the
	 *  request. Backends size a port's capabilities from this, not from mode(). */
	bool isOutputCapable() const
	{
		return isOutputEnabled() || m_feedbackOutputRequested.load( std::memory_order_acquire );
	}

	//! mode() widened by a feedback output request: Input becomes Duplex, Disabled becomes Output.
	Mode capabilityMode() const
	{
		const Mode current = mode();
		if( !m_feedbackOutputRequested.load( std::memory_order_acquire ) ) { return current; }
		return ( current == Mode::Input || current == Mode::Duplex ) ? Mode::Duplex : Mode::Output;
	}

	/*! Output accounting, written on whatever thread calls processOutEvent()
	 *  (the audio thread for the note path, the caller for LED feedback) and
	 *  read by `controller.surface_state` and the controller tests.
	 *
	 *  `outputEventsOffered()` counts events handed to this port's output path;
	 *  `outputEventsWritten()` counts the ones MidiPort::processOutEvent() then
	 *  actually passed to the MIDI client - the client BOUNDARY, which is the
	 *  strongest thing an in-process test can measure with no hardware (the
	 *  client's own bytes go to sendByte(), a no-op in the dummy client).
	 *
	 *  Relaxed atomics: this is a measurement, not synchronization. Nothing
	 *  here allocates or locks, so the audio path stays realtime-safe. */
	quint64 outputEventsOffered() const
	{
		return m_outputEventsOffered.load(std::memory_order_relaxed);
	}
	quint64 outputEventsWritten() const
	{
		return m_outputEventsWritten.load(std::memory_order_relaxed);
	}

	int realOutputChannel() const
	{
		// There's a possibility of outputChannel being 0 ("--"), which is used to keep all
		// midi channels when forwarding. In that case, realOutputChannel will return the
		// default channel 1 (whose value is 0).
		return outputChannel() ? outputChannel() - 1 : 0;
	}

	/*! Points the channel the port's OUT-events carry at a channel a controller surface answers on
	 *  (cluster new-p12-199): 1..16 is one channel, 0 keeps every channel ("--"). processOutEvent()
	 *  hands the client only an event whose channel is this one (or any of them, at 0), so a surface
	 *  that answers a controller on the channel its knobs came in on has to point this here first, or
	 *  the write is filtered out and the controller hears nothing.
	 *
	 *  An ASSIGNMENT, not an edit: no journal checkpoint, like the readable/writable flags below. The
	 *  callers are the session-only ports MidiSurfaceInput::open() builds for a surface (no project
	 *  holds one), where an undo step would sit in the history changing nothing. */
	void pointOutputChannelAt( int oneBased )
	{
		m_outputChannelModel.setValue( oneBased, false, false );
	}

	void processInEvent( const MidiEvent& event, const TimePos& time = TimePos() );
	//! @a offset: frames into the engine period the event was produced at (0.5.0 W4), for a client
	//! that places events inside its cycle (MidiClient::processOutEventAt).
	//! Exported: the VST3 instrument plug-in writes its output events straight to the port.
	LMMS_EXPORT void processOutEvent( const MidiEvent& event, const TimePos& time = TimePos(), f_cnt_t offset = 0 );


	//! The client this port is registered with (the engine's, unless a test rebound it).
	MidiClient* midiClient() const { return m_midiClient; }
	/*! Test seam (Q050-252.1): registers this port with @a client instead, so a test can give it a client with
	 *  ports and a record of what it was sent. The product never calls it. */
	LMMS_EXPORT void rebindClientForTest( MidiClient* client );

	/*! Sets the output bank (-1: send none) and program together and sends them to the output ONCE (bank
	 *  select CC 0 / CC 32, then the program change), instead of once per model as three separate edits
	 *  would - a hardware synth must not step through the patches in between. Sends when anything changed
	 *  or @a force is set. @return whether it sent. Main thread (it emits the models' signals). */
	LMMS_EXPORT bool setOutputPatch( int bankMsb, int bankLsb, int program, bool force = false );
	//! Sends the current bank select and program change to the output (what the three models do on a change).
	LMMS_EXPORT void sendOutputPatch();

	const QVector<DevicePreset>& devicePresets() const { return m_devicePresets; }
	//! The preset called @a name, or nullptr.
	LMMS_EXPORT const DevicePreset* findDevicePreset( const QString& name ) const;
	//! Adds @a preset, or replaces the one of that name; false when the list is full (MaxDevicePresets).
	LMMS_EXPORT bool setDevicePreset( const DevicePreset& preset );
	LMMS_EXPORT bool removeDevicePreset( const QString& name );

	void saveSettings( QDomDocument& doc, QDomElement& thisElement ) override;
	void loadSettings( const QDomElement& thisElement ) override;

	QString nodeName() const override
	{
		return "midiport";
	}

	void subscribeReadablePort( const QString& port, bool subscribe = true );
	void subscribeWritablePort( const QString& port, bool subscribe = true );
	/*! Switches the output off and FORGETS the ports it was set to - a device preset that names no port.
	 *  Switching the output off (setWritable(false)) keeps them instead: switching it back on subscribes
	 *  them again, so disabling MIDI output does not silently empty it (track.midi_out). */
	void clearWritablePorts();

	const Map& readablePorts() const
	{
		return m_readablePorts;
	}

	const Map& writablePorts() const
	{
		return m_writablePorts;
	}

	void invalidateCilent();

	gui::MidiPortMenu* m_readablePortsMenu;
	gui::MidiPortMenu* m_writablePortsMenu;


public slots:
	void updateMidiPortMode();


private slots:
	void updateReadablePorts();
	void updateWritablePorts();
	void updateOutputProgram();  //!< a bank or program model changed: send the patch


private:
	MidiClient* m_midiClient;
	MidiEventProcessor* m_midiEventProcessor;

	/*! The port's mode, as ONE lock-free atomic word: the control thread changes
	 *  it (setMode()) while the thread that delivers a MIDI event reads it -
	 *  MidiPort::processInEvent's input gate and processOutEvent's output gate.
	 *  A plain Mode here was a C++ data race (cluster 5137). A controller's
	 *  feedback toggle no longer writes it at all (see setFeedbackWriteEnabled). */
	std::atomic<int> m_mode;

	//! The feedback write gate and the once-only output-capability request (see
	//! setFeedbackWriteEnabled()). Independent of m_mode.
	std::atomic<bool> m_feedbackWrite{false};
	std::atomic<bool> m_feedbackOutputRequested{false};

	IntModel m_inputChannelModel;
	IntModel m_outputChannelModel;
	IntModel m_inputControllerModel;
	IntModel m_outputControllerModel;
	IntModel m_fixedInputVelocityModel;
	IntModel m_fixedOutputVelocityModel;
	IntModel m_fixedOutputNoteModel;
	IntModel m_outputProgramModel;
	IntModel m_outputBankMsbModel;  //!< -1 = send no bank select (every project before Q050-252.1)
	IntModel m_outputBankLsbModel;
	IntModel m_baseVelocityModel;
	BoolModel m_readableModel;
	BoolModel m_writableModel;

	Map m_readablePorts;
	Map m_writablePorts;

	//! The destinations the output was set to when it was switched off: switching it back on subscribes
	//! them again. Disabling the output stops the events, it does not forget the ports.
	QStringList m_writablePortsBeforeOff;

	//! The ports this port currently sends to (the writable map's true entries).
	QStringList selectedWritablePorts() const;
	//! The output was switched off: with @a wasEnabled, keep the destinations it had, then withdraw them.
	void withdrawWritablePorts( bool wasEnabled );
	//! The output was switched back on: subscribe the destinations it kept.
	void restoreWritablePorts();

	QVector<DevicePreset> m_devicePresets;
	bool m_patchBatch = false;  //!< setOutputPatch() is applying: the models' changes do not send on their own

	//! Output accounting - see the accessors' comment above. Zero-initialized
	//! atomics, so a port that never writes costs nothing.
	std::atomic<quint64> m_outputEventsOffered{0};
	std::atomic<quint64> m_outputEventsWritten{0};


	friend class gui::ControllerConnectionDialog;
	friend class gui::InstrumentMidiIOView;


signals:
	void readablePortsChanged();
	void writablePortsChanged();
	void modeChanged();

} ;

using MidiPortList = QList<MidiPort*>;

} // namespace lmms

#endif // LMMS_MIDI_PORT_H
