/*
 * MidiController.h - A controller to receive MIDI control-changes
 *
 * Copyright (c) 2008 Paul Giblock <drfaygo/at/gmail.com>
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

#ifndef LMMS_MIDI_CONTROLLER_H
#define LMMS_MIDI_CONTROLLER_H

#include <atomic>
#include <bit>
#include <cstdint>

#include <QWidget>

#include "AutomatableModel.h"
#include "Controller.h"
#include "MidiEventProcessor.h"
#include "MidiPort.h"


namespace lmms
{

class MidiPort;

namespace gui
{
class ControllerConnectionDialog;
}


class MidiController : public Controller, public MidiEventProcessor
{
	Q_OBJECT
public:
	static constexpr int NONE = -1;
	MidiController( Model * _parent );
	~MidiController() override = default;

	void processInEvent( const MidiEvent & _me,
					const TimePos & _time, f_cnt_t offset = 0 ) override;

	void processOutEvent( const MidiEvent& _me,
					const TimePos & _time, f_cnt_t offset = 0 ) override;

	void saveSettings( QDomDocument & _doc, QDomElement & _this ) override;
	void loadSettings( const QDomElement & _this ) override;
	QString nodeName() const override;

	// Used by controllerConnectionDialog to copy
	void subscribeReadablePorts( const MidiPort::Map & _map );

	//! Where the control stands, 0..1.
	float position() const { return unpack(m_values.load(std::memory_order_acquire)).last; }
	//! Stand at @a position (0..1) until the device moves it. For a controller nothing is connected to yet: the audio
	//! thread reads the buffer this fills.
	void startAt(float position);

	// The port this controller listens on. Public so MIDI learn can configure a
	// fresh binding, and so the binding can be read back (channel, controller
	// number, subscribed ports) by the UI and the tests.
	MidiPort & midiPort()
	{
		return m_midiPort;
	}
	const MidiPort & midiPort() const
	{
		return m_midiPort;
	}

	// Soft-takeover: a hardware control only takes over when it crosses the
	// stored value. Enabled per-controller so a surface can mix bound styles.
	bool softTakeoverEnabled() const { return m_softTakeoverEnabled; }
	void setSoftTakeoverEnabled(bool enabled);
	void setSoftTakeoverTarget(float target); // 0..1
	float softTakeoverTarget() const { return m_softTakeoverTarget; }
	bool softTakeoverCaptured() const { return m_softTakeoverCaptured; }
	void resetSoftTakeover();

	// LED/feedback output: send the current value back to the controller.
	bool feedbackEnabled() const { return m_feedbackEnabled; }
	void setFeedbackEnabled(bool enabled);

	/*! Write the value the model holds back to the hardware as a control-change
	 *  on the channel this control transmits on. Returns true when the port took
	 *  the write - it is output-enabled - and handed the event to the MIDI
	 *  client, and false when nothing could be sent: no controller number is
	 *  bound, or the port is not output-enabled (Mode::Input or
	 *  Mode::Disabled), where MidiPort::processOutEvent() drops the event.
	 *  True is NOT the claim that "the bytes left the machine": the port's own
	 *  counter (MidiPort::outputEventsWritten()) is the measurement of what
	 *  reached the MIDI client, and with no hardware attached nothing consumes
	 *  the bytes. Called by setFeedbackEnabled() and after every control-change
	 *  that moves the model while feedback is on; public so a caller (and the
	 *  proof) can force one write. */
	bool sendFeedback();

	//! The model's value as the control-change byte a feedback write sends:
	//! round(value * 127), clamped. Reported by controller.feedback so a caller
	//! can read the mapping without re-deriving it.
	int feedbackByte() const;

public slots:
	gui::ControllerDialog* createDialog( QWidget * _parent ) override;
	void updateName();


protected:
	// The internal per-controller get-value function
	void updateValueBuffer() override;

private:
	/*! Whether an incoming hardware value \a value takes this control over:
	 *  either it is already AT the soft-takeover target (within one MIDI step,
	 *  because a knob cannot be placed on an arbitrary stored value and
	 *  refusing that step would mean a surface that never takes over), or the
	 *  hardware is seen to CROSS the target since the last sample.
	 *
	 *  Only an OBSERVED crossing counts: the comparison is against the previous
	 *  RAW hardware sample, not against the last accepted value, which is the one the
	 *  model accepted and so is stale until capture. Before the first sample
	 *  there is nothing to have crossed, so the first value after the gate is
	 *  armed can only capture by being at the target.
	 *
	 *  Records \a value as the new previous raw sample either way: the hardware
	 *  moved, whether or not the model followed it. */
	bool softTakeoverCapturedBy(float value);

	/*! Forget the crossing history, so the next value is treated as a first
	 *  sample again. Called whenever the gate is (re)armed. */
	void rearmSoftTakeover()
	{
		m_softTakeoverCaptured = false;
		m_haveRawSample = false;
	}


	MidiPort m_midiPort;

	//! The last two controller values. The MIDI input thread writes them (processInEvent) while the
	//! render thread reads and advances them (updateValueBuffer), so the pair is ONE lock-free 64-bit
	//! atomic (previous in the high word, last in the low word): a block never sees half an update.
	struct ValuePair
	{
		float previous;
		float last;
	};
	static std::uint64_t pack(ValuePair pair) noexcept
	{
		return (static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(pair.previous)) << 32)
			| std::bit_cast<std::uint32_t>(pair.last);
	}
	static ValuePair unpack(std::uint64_t bits) noexcept
	{
		return ValuePair{std::bit_cast<float>(static_cast<std::uint32_t>(bits >> 32)),
			std::bit_cast<float>(static_cast<std::uint32_t>(bits))};
	}
	std::atomic<std::uint64_t> m_values;

	bool m_softTakeoverEnabled = false;
	bool m_softTakeoverCaptured = false;
	float m_softTakeoverTarget = 0.0f;

	/*! The previous RAW hardware value, and whether one has been seen yet.
	 *  The crossing test compares the incoming value against these, NOT
	 *  against the accepted value: the last one the MODEL accepted, which
	 *  is stale (or still its initial 0.0) until this control takes over, so
	 *  comparing against it let the first event after arming capture whenever
	 *  it happened to sit on the far side of the target. The hardware moving
	 *  without the model following is exactly the case soft takeover is for.
	 *  Cleared whenever the gate is (re)armed, so the first sample after that
	 *  is treated as a first sample - it can be AT the target, but it cannot
	 *  CROSS it. */
	float m_previousRawValue = 0.0f;
	bool m_haveRawSample = false;

	bool m_feedbackEnabled = false;

	/*! What feedback BORROWED from the port, so disabling it can give the port
	 *  back. Enabling feedback on an input-only control moves the port to
	 *  Duplex and points its output channel at this control's channel, because
	 *  a port that cannot output cannot carry the write (MidiController.cpp).
	 *  Both are settings MidiPort::saveSettings persists, so leaving them
	 *  behind would hand the user a port exposed as an output, on a channel
	 *  they never chose - and save that. Only what feedback actually changed
	 *  is recorded, and restored: a control that was already Duplex on a
	 *  channel of its own is left alone.
	 *
	 *  Alongside each borrowed value sits the value feedback ASSIGNED, so
	 *  disabling restores only while the port still holds it. A mode or
	 *  output-channel edit made while feedback is on is the user's own
	 *  setting now; restoring the enable-time snapshot over it would discard
	 *  that edit (cluster new-p16-117). Duplex is fixed; the assigned channel
	 *  is saved because the input channel can change while feedback is on. */
	MidiPort::Mode m_modeBeforeFeedback = MidiPort::Mode::Disabled;
	MidiPort::Mode m_modeAssignedByFeedback = MidiPort::Mode::Duplex;
	int m_outputChannelBeforeFeedback = 0;
	int m_outputChannelAssignedByFeedback = 0;
	bool m_tookOverPortMode = false;
	bool m_tookOverPortChannel = false;

	friend class gui::ControllerConnectionDialog;
	friend class AutoDetectMidiController;

} ;


} // namespace lmms

#endif // LMMS_MIDI_CONTROLLER_H
