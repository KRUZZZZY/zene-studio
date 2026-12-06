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

	/*! The soft-takeover flag, its target, the crossing gate and the feedback
	 *  flag are ONE value (see Settings): processInEvent() reads and advances it
	 *  on the thread that delivered the event (MidiAlsaSeq::run, the WinMM and
	 *  Apple input threads, MidiClientRaw's parse path - reached from
	 *  MidiPort::processInEvent), while every setter below rewrites it on the
	 *  control thread: a GUI toggle, controller.soft_takeover /
	 *  controller.feedback, a mapping template, a project load. Keeping the
	 *  target in the same word as the gate is what makes a re-arm coherent: the
	 *  point a gate was armed for is the point the event compares against, so an
	 *  event can never capture a newly armed gate against the target it
	 *  replaced (cluster 5137). Nothing here allocates, locks or logs. */

	// Soft-takeover: a hardware control only takes over when it crosses the
	// stored value. Enabled per-controller so a surface can mix bound styles.
	bool softTakeoverEnabled() const { return currentSettings().softTakeoverEnabled; }
	void setSoftTakeoverEnabled(bool enabled);
	void setSoftTakeoverTarget(float target); // 0..1
	float softTakeoverTarget() const { return currentSettings().softTakeoverTarget; }
	bool softTakeoverCaptured() const { return currentSettings().captured; }
	void resetSoftTakeover();

	// LED/feedback output: send the current value back to the controller.
	bool feedbackEnabled() const { return currentSettings().feedbackEnabled; }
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

	/*! The soft-takeover and feedback state, as the one lock-free word m_settings
	 *  holds.
	 *
	 *  The crossing gate is the previous RAW hardware sample and two flags, and
	 *  the crossing test compares the incoming value against that raw sample,
	 *  NOT against the accepted value: the last one the MODEL accepted, which is
	 *  stale (or still its initial 0.0) until this control takes over, so
	 *  comparing against it let the first event after arming capture whenever it
	 *  happened to sit on the far side of the target. Before the first sample
	 *  there is nothing to have crossed, so the first value after the gate is
	 *  (re)armed can only capture by being AT the target; re-arming clears the
	 *  history and the captured flag.
	 *
	 *  The TARGET is in this word too: the MIDI input thread advances the gate
	 *  while the control thread re-arms it for a new target, so the point a gate
	 *  was armed for must be the point the event compares against - an event
	 *  that read the old word can then never capture the new arming (cluster
	 *  5137). Read the whole value, or not at all. */
	struct Settings
	{
		float softTakeoverTarget; //!< 0..1, the stored value the gate waits for
		std::uint8_t previousRaw; //!< the previous raw control-change value, 0..127
		bool haveRawSample;
		bool captured;
		bool softTakeoverEnabled;
		bool feedbackEnabled;
	};
	static std::uint64_t packSettings(const Settings& settings) noexcept
	{
		return static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(settings.softTakeoverTarget))
			| (static_cast<std::uint64_t>(settings.previousRaw) << 32)
			| (settings.haveRawSample ? std::uint64_t{1} << 40 : std::uint64_t{0})
			| (settings.captured ? std::uint64_t{1} << 41 : std::uint64_t{0})
			| (settings.softTakeoverEnabled ? std::uint64_t{1} << 42 : std::uint64_t{0})
			| (settings.feedbackEnabled ? std::uint64_t{1} << 43 : std::uint64_t{0});
	}
	static Settings unpackSettings(std::uint64_t bits) noexcept
	{
		Settings settings{};
		settings.softTakeoverTarget = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
		settings.previousRaw = static_cast<std::uint8_t>(bits >> 32);
		settings.haveRawSample = (bits & (std::uint64_t{1} << 40)) != 0;
		settings.captured = (bits & (std::uint64_t{1} << 41)) != 0;
		settings.softTakeoverEnabled = (bits & (std::uint64_t{1} << 42)) != 0;
		settings.feedbackEnabled = (bits & (std::uint64_t{1} << 43)) != 0;
		return settings;
	}

	//! The whole value, as one atomic read.
	Settings currentSettings() const noexcept
	{
		return unpackSettings(m_settings.load(std::memory_order_acquire));
	}

	/*! Whether an incoming hardware sample \a raw (a control-change value) takes
	 *  this control over, and the state that records it. Pure: every decision,
	 *  the target included, is made from \a settings, so a caller's
	 *  compare-exchange never judges one arming against another's target. */
	static Settings feedRaw(const Settings& settings, std::uint8_t raw) noexcept;

	//! \a settings with the crossing history (and the captured flag) forgotten.
	static Settings rearmed(const Settings& settings) noexcept;

	/*! Rewrite the settings with \a change applied to the value as it is at that
	 *  instant, as a compare-exchange, so a sample the MIDI input thread stores
	 *  meanwhile is folded in rather than overwritten. Control thread only. */
	template <typename Change>
	void rewriteSettings(Change change)
	{
		std::uint64_t bits = m_settings.load(std::memory_order_acquire);
		for (;;)
		{
			const std::uint64_t next = packSettings(change(unpackSettings(bits)));
			if (m_settings.compare_exchange_weak(bits, next,
				std::memory_order_acq_rel, std::memory_order_acquire))
			{
				return;
			}
		}
	}

	/*! One sample's effect on the state, as one compare-exchange - the update the
	 *  MIDI input thread makes. Returns the captured flag that resulted. */
	bool softTakeoverCapturedBy(std::uint8_t raw);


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

	/*! The settings and the crossing gate as ONE lock-free word: the target in
	 *  the low 32 bits, then the raw sample and the flags (see Settings and
	 *  packSettings). Written by the control thread (the setters, a project
	 *  load), read and advanced by the MIDI input thread in processInEvent() -
	 *  and the reason the target lives here: a re-arm and the target it arms for
	 *  are one store, so the two threads can never judge the gate against a
	 *  point it was not armed for. */
	std::atomic<std::uint64_t> m_settings;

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
