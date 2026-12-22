/*
 * MidiLearn.h - a single global MIDI-learn mode: focus a control, move a
 *               hardware control-change message, get a binding saved with
 *               the project.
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

#ifndef LMMS_MIDI_LEARN_H
#define LMMS_MIDI_LEARN_H

#include <QPointer>
#include <QtGlobal>

#include <atomic>
#include <cstdint>
#include <functional>

namespace lmms
{

class AutomatableModel;
class MidiController;
class MidiEvent;

/*! Bind @a target to MIDI control-change @a controllerNum on @a channel (1..16): a parentless
 *  MidiController listening on every readable port, owned by the ControllerConnection the target now
 *  holds (MIDI learn, a controller template and controller.map all bind this way). UI thread. The target keeps the
 *  value it has until the device moves (a new controller would stand at 0 and take a fader there), or goes to
 *  @a position, 0..1, when one is given.
 *  Returns the controller, for the caller to set soft takeover or feedback on. */
MidiController* bindMidiController(AutomatableModel* target, int channel, int controllerNum, float position = -1.f);

//! Where a controller's 0..1 travel gives the value @a model has now, on its own (linear or logarithmic) scale.
float controllerPositionOf(const AutomatableModel& model);
//! The other way round: the value a controller at @a position (0..1) gives @a model.
float valueAtControllerPosition(const AutomatableModel& model, float position);

//! Global, one-shot MIDI-learn state.
//
// Flow: arm learn mode, point it at the control the user focused, then move a
// hardware control. The next incoming MIDI control-change message is bound to
// that control as an ordinary MidiController/ControllerConnection pair - the
// very same objects the "Connect to controller" dialog builds - so the binding
// serialises with the project through the existing ControllerConnection
// conventions and reloads identically. Learn mode disarms itself once it binds.
//
// Threads. This object is touched from two threads and the split is deliberate:
//
//   GUI thread - setEnabled(), setFocusTarget(), focusTarget(),
//                applyPendingBinding() and the bind itself. The target model,
//                the MidiController and the ControllerConnection are all owned
//                by this thread, and AutomatableModel::setControllerConnection()
//                - which writes the pointer the GUI renders from - runs here.
//
//   MIDI input thread - handleMidiEvent() (MidiAlsaSeq::run() for the sequencer
//                client, MidiClientRaw::processParsedEvent() for the raw
//                clients). It does one atomic load per event while disarmed and,
//                when armed and a control is focused, records the control-change
//                in a lock-free slot. It allocates nothing, takes no lock, never
//                waits, and never touches a model, a Song or a MidiPort.
//
// The hand-off carries plain integers (channel, controller number), never a
// pointer to a model, so there is no object whose lifetime must be kept alive
// across the hand-off. applyPendingBinding() runs on the GUI thread, resolves
// the focused control there (a QPointer, so a model that died in the meantime
// reads as "no target"), and is driven by MidiLearnGui's bind timer.
class MidiLearn
{
public:
	static MidiLearn* instance();

	//! Arm/disarm learn mode. GUI thread.
	void setEnabled(bool enabled);
	bool isEnabled() const;

	//! Register the control the user just focused. GUI thread only: the pointer
	//! is kept as a QPointer, so it is nulled by the model's own destruction
	//! instead of going stale while a binding is in flight.
	void setFocusTarget(AutomatableModel* model);

	/*! Arms a learn for @a target whose binding @a binder makes, instead of bindFocusedControl(): it is called once, on the
	 *  GUI thread, with the 1-based channel and the controller number (midi.learn_start makes the mapping an undoable
	 *  command). setEnabled() either way ends such a learn, so the two kinds cannot be on together. GUI thread only. */
	void learnFor(AutomatableModel* target, std::function<void(int, int)> binder);
	//! Whether a learnFor() is still waiting for its control-change. GUI thread only.
	bool hasBinder() const { return m_binder != nullptr; }
	AutomatableModel* focusTarget() const;

	//! The single entry point every MIDI input path feeds. Called from the MIDI
	//! input thread and from the GUI thread.
	//!
	//! On the GUI thread it builds the binding immediately and returns true when
	//! one was created. On any other thread it records the request in the
	//! lock-free pending slot (no allocation) and returns false - the binding is
	//! created later, on the GUI thread, by applyPendingBinding().
	bool handleMidiEvent(const MidiEvent& event);

	//! Apply a binding the MIDI input thread requested. GUI thread only.
	//! Returns true when this call created a binding.
	bool applyPendingBinding();

	//! True while a control-change from the MIDI input thread is waiting for the
	//! GUI thread to build its binding (tests / diagnostics).
	bool hasPendingBinding() const;

	//! Throw away a control-change waiting in the pending slot. GUI thread only.
	//!
	//! Called when the user explicitly disarms: the queued request belongs to a learn
	//! they just cancelled, and applying it later would bind that control-change to
	//! whatever control the NEXT armed learn focuses. The exchange is the same claim
	//! applyPendingBinding() uses, so a request a concurrent MIDI thread is claiming at
	//! this moment is taken by whichever of the two gets there first - never dropped
	//! silently by a plain clear, and never applied twice.
	void cancelPendingBinding();

	//! Number of bindings created since process start (tests / diagnostics).
	unsigned int bindingCount() const;

	//! Identity of the thread that created the most recent binding - the seam a
	//! test asserts on to prove the write is not on the MIDI input thread. Null
	//! until the first binding. (tests / diagnostics)
	Qt::HANDLE lastBindingThreadId() const;

private:
	MidiLearn() = default;

	MidiLearn(const MidiLearn&) = delete;
	MidiLearn& operator=(const MidiLearn&) = delete;

	//! GUI thread only: build the MidiController/ControllerConnection for the
	//! focused control and install it. This is the deferred write.
	bool bindFocusedControl(int channel, int controllerNum);

	//! MIDI input thread: record the request. No allocation, no lock.
	void requestBinding(int channel, int controllerNum, std::uint64_t seen);

	//! True when the calling thread is the application (GUI) thread.
	static bool onGuiThread();

	//! Armed flag, the pending control-change (channel and controller number) and a generation,
	//! packed into one lock-free word (layout in MidiLearn.cpp). The MIDI input thread claims the
	//! pending slot with a single compare-and-swap against the state it checked, so there is one
	//! outstanding request at a time, and a request made for a learn the GUI thread has since ended
	//! is dropped rather than published.
	std::atomic<std::uint64_t> m_slot{0};

	//! The MIDI input thread cannot look at m_focusTarget (a QPointer owned by
	//! the GUI thread); it reads this flag instead.
	std::atomic<bool> m_focusTargetSet{false};
	QPointer<AutomatableModel> m_focusTarget;
	//! What makes the binding of a learnFor(); empty for the ordinary learn. GUI thread only.
	std::function<void(int, int)> m_binder;

	std::atomic<unsigned int> m_bindingCount{0};
	std::atomic<Qt::HANDLE> m_lastBindingThreadId{nullptr};
};

} // namespace lmms

#endif // LMMS_MIDI_LEARN_H
