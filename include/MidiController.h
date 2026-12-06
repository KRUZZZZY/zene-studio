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

	/*! The soft-takeover and feedback settings, and the crossing gate, are
	 *  SHARED with the MIDI input thread: processInEvent() runs on whatever
	 *  thread delivered the event (MidiAlsaSeq::run, the WinMM and Apple input
	 *  threads, MidiClientRaw's parse path - reached from
	 *  MidiPort::processInEvent), while every setter below runs on the control
	 *  thread: a GUI toggle, controller.soft_takeover / controller.feedback, a
	 *  mapping template, a project load. Each setting is therefore one
	 *  lock-free atomic, and processInEvent() reads them ONCE, at entry, so an
	 *  event acts on the configuration it started with rather than on a value
	 *  another thread wrote half way through it (cluster 5137). Nothing here
	 *  allocates, locks or logs, so the event path stays realtime-safe. */

	// Soft-takeover: a hardware control only takes over when it crosses the
	// stored value. Enabled per-controller so a surface can mix bound styles.
	bool softTakeoverEnabled() const { return m_softTakeoverEnabled.load(std::memory_order_acquire); }
	void setSoftTakeoverEnabled(bool enabled);
	void setSoftTakeoverTarget(float target); // 0..1
	float softTakeoverTarget() const { return m_softTakeoverTarget.load(std::memory_order_acquire); }
	bool softTakeoverCaptured() const { return gate().captured; }
	void resetSoftTakeover();

	// LED/feedback output: send the current value back to the controller.
	bool feedbackEnabled() const { return m_feedbackEnabled.load(std::memory_order_acquire); }
	void setFeedbackEnabled(bool enabled);

	/*! Write the value the model holds back to the hardware as a control-change
	 *  on the channel this control transmits on. Returns true when the event was
	 *  handed to the port's output path - which is NOT the same claim as "the
	 *  bytes left the machine": the port's own counters
	 *  (MidiPort::outputEventsWritten()) are the measurement of what reached the
	 *  MIDI client, and with no hardware attached nothing consumes the bytes.
	 *  Called by setFeedbackEnabled() and after every control-change that moves
	 *  the model while feedback is on; public so a caller (and the proof) can
	 *  force one write. */
	bool sendFeedback();

	//! The model's value as the control-change byte a feedback write sends:
	//! round(value * 127), clamped. Reported by controller.feedback so a caller
	//! can read the mapping without re-deriving it.
	int feedbackByte() const;

	/*! Test seam (cluster 5137), inert in the product: a test names ONE point and
	 *  the next thread that reaches it records "waiting" and spins until the test
	 *  releases it. That is how an interleaving between the MIDI input thread and
	 *  the control thread is reproduced exactly - two real threads, one
	 *  handshake, no sleep and no timing - and how the settings publication is
	 *  shown to be one step instead of two. The product never calls
	 *  armTestSeam(): with the seam off each point costs one acquire load of a
	 *  static int, and nothing here allocates, locks or logs. */
	enum class SeamPoint
	{
		Off,
		AfterSettingsRead, //!< processInEvent(), right after it read the shared settings
		FeedbackEnable,    //!< setFeedbackEnabled(true), before the port is touched
	};
	static void armTestSeam( SeamPoint point );
	static void releaseTestSeam();
	//! 0: idle, 1: a thread is waiting at the armed point, 2: released by the test.
	static int testSeamState();

public slots:
	gui::ControllerDialog* createDialog( QWidget * _parent ) override;
	void updateName();


protected:
	// The internal per-controller get-value function
	void updateValueBuffer() override;

private:
	//! Parks the calling thread when a test armed \a point (see SeamPoint).
	static void reachTestSeam( SeamPoint point );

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
	 *  moved, whether or not the model followed it.
	 *
	 *  \a target is the soft-takeover target the caller read at the START of
	 *  the event, so the crossing is judged against the same point the caller
	 *  gated on. The gate itself is one atomic word (see m_gate): the update is
	 *  a compare-exchange, so a re-arm from the control thread is never
	 *  half-applied and a captured flag is never lost against it. */
	bool softTakeoverCapturedBy(float value, float target);

	/*! The crossing gate, as the one lock-free 64-bit word m_gate holds:
	 *  the previous raw hardware value in the low 32 bits, then the two flags.
	 *  Packed rather than kept as three members because the MIDI input thread
	 *  updates it while the control thread re-arms it: a reader must never see
	 *  the crossing history of one arming beside the captured flag of another. */
	struct Gate
	{
		float previousRawValue;
		bool haveRawSample;
		bool captured;
	};
	static std::uint64_t packGate(const Gate& gate) noexcept
	{
		return static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(gate.previousRawValue))
			| (gate.haveRawSample ? std::uint64_t{1} << 32 : std::uint64_t{0})
			| (gate.captured ? std::uint64_t{1} << 33 : std::uint64_t{0});
	}
	static Gate unpackGate(std::uint64_t bits) noexcept
	{
		return Gate{std::bit_cast<float>(static_cast<std::uint32_t>(bits)),
			(bits & (std::uint64_t{1} << 32)) != 0, (bits & (std::uint64_t{1} << 33)) != 0};
	}
	Gate gate() const noexcept { return unpackGate(m_gate.load(std::memory_order_acquire)); }

	/*! Forget the crossing history, so the next value is treated as a first
	 *  sample again. Called whenever the gate is (re)armed - and ONE store, so
	 *  the MIDI input thread never observes a half-armed gate. The hardware
	 *  value is reset with the flag that says it was seen; the flag alone is
	 *  what makes it count. */
	void rearmSoftTakeover()
	{
		m_gate.store(packGate(Gate{}), std::memory_order_release);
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

	//! Soft-takeover settings: written by the control thread (the setters below,
	//! a project load) and read by the MIDI input thread in processInEvent().
	std::atomic<bool> m_softTakeoverEnabled{false};
	std::atomic<float> m_softTakeoverTarget{0.0f};

	/*! The soft-takeover crossing gate: the previous RAW hardware value,
	 *  whether one has been seen yet, and whether the control has been taken
	 *  over. The crossing test compares the incoming value against the raw
	 *  sample, NOT against the accepted value: the last one the MODEL accepted,
	 *  which is stale (or still its initial 0.0) until this control takes over,
	 *  so comparing against it let the first event after arming capture
	 *  whenever it happened to sit on the far side of the target. The hardware
	 *  moving without the model following is exactly the case soft takeover is
	 *  for. Cleared whenever the gate is (re)armed, so the first sample after
	 *  that is treated as a first sample - it can be AT the target, but it
	 *  cannot CROSS it. One atomic word: the MIDI input thread advances it
	 *  while the control thread re-arms it (see Gate). */
	std::atomic<std::uint64_t> m_gate;

	//! LED feedback: written by the control thread, read by the MIDI input
	//! thread in processInEvent().
	std::atomic<bool> m_feedbackEnabled{false};

	/*! What feedback BORROWED from the port, so disabling it can give the port
	 *  back. Enabling feedback on an input-only control moves the port to
	 *  Duplex and points its output channel at this control's channel, because
	 *  a port that cannot output cannot carry the write (MidiController.cpp).
	 *  Both are settings MidiPort::saveSettings persists, so leaving them
	 *  behind would hand the user a port exposed as an output, on a channel
	 *  they never chose - and save that. Only what feedback actually changed
	 *  is recorded, and restored: a control that was already Duplex on a
	 *  channel of its own is left alone. */
	MidiPort::Mode m_modeBeforeFeedback = MidiPort::Mode::Disabled;
	int m_outputChannelBeforeFeedback = 0;
	bool m_tookOverPortMode = false;
	bool m_tookOverPortChannel = false;

	friend class gui::ControllerConnectionDialog;
	friend class AutoDetectMidiController;

} ;


} // namespace lmms

#endif // LMMS_MIDI_CONTROLLER_H
