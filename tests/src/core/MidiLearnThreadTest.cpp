/*
 * MidiLearnThreadTest.cpp - proves the MIDI-learn binding is written on the GUI
 *                           thread, never on the MIDI input thread.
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

#include <QtTest>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "AutomatableModel.h"
#include "AudioEngine.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "Engine.h"
#include "MidiController.h"
#include "MidiEvent.h"
#include "MidiLearn.h"
#include "MidiLearnGui.h"
#include "MidiPort.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! A synthetic hardware CC, exactly the event the MIDI clients hand to
//! MidiLearn::handleMidiEvent (see MidiClientRaw::processParsedEvent and the
//! SND_SEQ_EVENT_CONTROLLER case of MidiAlsaSeq::run).
MidiEvent makeCc(int channel, int controllerNumber, int value)
{
	return MidiEvent(MidiControlChange, channel, controllerNumber, value);
}

//! The bound controller of a model, or null when the model is unbound.
MidiController* boundMidiController(const AutomatableModel* model)
{
	auto* connection = model->controllerConnection();
	if (connection == nullptr) { return nullptr; }
	return dynamic_cast<MidiController*>(connection->getController());
}

//! What a delivery from the MIDI input thread produced.
struct Delivery
{
	Qt::HANDLE threadId;
	bool handled;
};

//! Deliver a CC the way the MIDI clients do: from a thread that is not the GUI
//! thread. std::thread rather than QThread because the real input paths are not
//! all Qt threads - MidiJack delivers from a JACK callback thread.
Delivery deliverFromMidiInputThread(const MidiEvent& event)
{
	Delivery delivery{nullptr, false};
	std::thread inputThread([&delivery, &event]() {
		delivery.threadId = QThread::currentThreadId();
		delivery.handled = MidiLearn::instance()->handleMidiEvent(event);
	});
	inputThread.join();
	return delivery;
}

//! The GUI thread's disarm/re-arm sequence, as the menu and focus filter run
//! it: disarm, throw away anything queued, clear the focus, arm again and
//! focus @a next. Runs on whatever thread the interleaving puts it on - the
//! GUI thread in every use below (the probe's re-entrant calls included).
void clearLearnAndRefocus(AutomatableModel* next)
{
	auto* learn = MidiLearn::instance();
	learn->setEnabled(false);
	learn->cancelPendingBinding();
	learn->setFocusTarget(nullptr);
	learn->setEnabled(true);
	learn->setFocusTarget(next);
}

//! Deterministic-interleaving probe state. Mode 1 blocks the MIDI input thread
//! at the publish point until the test releases it; modes 2 and 3 run the
//! disarm/re-arm/focus sequence re-entrantly on the GUI thread at the bind
//! point. Every mode fires once (consumed), so a later fresh control-change
//! in the same test is never intercepted. Synchronisation is the condition
//! variable, never a sleep: the bounded wait in awaitProbeReached() is only
//! a deadlock guard, and no assertion depends on how long it takes.
struct ProbeState
{
	std::mutex mutex;
	std::condition_variable condition;
	int mode = 0;
	bool consumed = false;
	bool reached = false;
	bool released = false;
	AutomatableModel* refocusTarget = nullptr;
};

ProbeState& probeState()
{
	static ProbeState state;
	return state;
}

void midiLearnProbe(MidiLearn::ProbeStage stage)
{
	ProbeState& state = probeState();
	int mode = 0;
	AutomatableModel* target = nullptr;
	{
		std::unique_lock<std::mutex> lock(state.mutex);
		mode = state.mode;
		target = state.refocusTarget;
		if (state.consumed)
		{
			return;
		}
		const bool matches = (mode == 1 && stage == MidiLearn::ProbeStage::BeforeRequestPublish)
			|| (mode == 2 && stage == MidiLearn::ProbeStage::BeforeImmediateBind)
			|| (mode == 3 && stage == MidiLearn::ProbeStage::BeforeApplyBind);
		if (!matches)
		{
			return;
		}
		state.consumed = true;
		if (mode == 1)
		{
			state.reached = true;
			state.condition.notify_all();
			state.condition.wait(lock, [&state]() { return state.released; });
			return;
		}
	}
	clearLearnAndRefocus(target);
}

void installProbe(int mode, AutomatableModel* target)
{
	ProbeState& state = probeState();
	{
		std::lock_guard<std::mutex> lock(state.mutex);
		state.mode = mode;
		state.consumed = false;
		state.reached = false;
		state.released = false;
		state.refocusTarget = target;
	}
	MidiLearn::instance()->setProbeForTesting(&midiLearnProbe);
}

void resetProbe()
{
	MidiLearn::instance()->setProbeForTesting(nullptr);
	ProbeState& state = probeState();
	{
		std::lock_guard<std::mutex> lock(state.mutex);
		state.mode = 0;
		state.consumed = false;
		state.reached = false;
		state.released = false;
		state.refocusTarget = nullptr;
	}
	state.condition.notify_all();
}

bool awaitProbeReached()
{
	ProbeState& state = probeState();
	std::unique_lock<std::mutex> lock(state.mutex);
	return state.condition.wait_for(lock, std::chrono::seconds(30),
		[&state]() { return state.reached; });
}

void releaseProbe()
{
	ProbeState& state = probeState();
	{
		std::lock_guard<std::mutex> lock(state.mutex);
		state.released = true;
	}
	state.condition.notify_all();
}

//! After a stale request has been dropped, a fresh control-change for the
//! re-armed learn must still bind the new focus (the drop did not wedge the
//! learn or spend the new focus).
void verifyFreshOffThreadCcBinds(AutomatableModel* target, int channel, int controllerNumber)
{
	const unsigned int before = MidiLearn::instance()->bindingCount();
	deliverFromMidiInputThread(makeCc(channel, controllerNumber, 64));
	QVERIFY(MidiLearn::instance()->hasPendingBinding());
	QVERIFY(MidiLearn::instance()->applyPendingBinding());
	QCOMPARE(MidiLearn::instance()->bindingCount(), before + 1);
	auto* controller = boundMidiController(target);
	QVERIFY(controller != nullptr);
	QCOMPARE(controller->midiPort().inputChannel(), channel + 1);
	QCOMPARE(controller->midiPort().inputController(), controllerNumber);
}

//! The immediate-path twin of verifyFreshOffThreadCcBinds().
void verifyFreshImmediateCcBinds(AutomatableModel* target, int channel, int controllerNumber)
{
	const unsigned int before = MidiLearn::instance()->bindingCount();
	QVERIFY(MidiLearn::instance()->handleMidiEvent(makeCc(channel, controllerNumber, 64)));
	QCOMPARE(MidiLearn::instance()->bindingCount(), before + 1);
	auto* controller = boundMidiController(target);
	QVERIFY(controller != nullptr);
	QCOMPARE(controller->midiPort().inputChannel(), channel + 1);
	QCOMPARE(controller->midiPort().inputController(), controllerNumber);
}

//! Thread id as an integer, for QCOMPARE diagnostics.
quintptr threadIdOf(Qt::HANDLE handle)
{
	return reinterpret_cast<quintptr>(handle);
}

} // namespace

class MidiLearnThreadTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(Engine::getSong() != nullptr);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void cleanup()
	{
		// Never leak an armed learn, a pending request, a dangling action or a
		// dangling focus target into the next test.
		resetProbe();
		MidiLearnGui::instance()->setArmed(false);
		MidiLearnGui::instance()->setAction(nullptr);
		MidiLearn::instance()->setFocusTarget(nullptr);
		MidiLearn::instance()->setEnabled(false);
		MidiLearn::instance()->applyPendingBinding();
	}

	// The race, as a test. A control is focused and learn mode is armed on the
	// GUI thread; the CC that completes the learn arrives through
	// MidiLearn::handleMidiEvent() from another thread, which is what
	// MidiAlsaSeq::run() and MidiClientRaw::processParsedEvent() do.
	//
	// The assertions after the join are the proof: when the MIDI input thread
	// returns, the model has NO controller connection and the request is still
	// pending. If the write were still on the input thread, the first of those
	// two would fail - so this test fails against the code it replaces.
	void BindingIsCreatedOnTheGuiThreadNotTheMidiInputThread()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();
		const Qt::HANDLE seamBefore = MidiLearn::instance()->lastBindingThreadId();

		// Arm exactly as the Edit menu does, so the production delivery path
		// (MidiLearnGui's GUI-thread timer) is the one under test, and register
		// the target the way the GUI focus filter does.
		MidiLearnGui::instance()->setArmed(true);
		MidiLearn::instance()->setFocusTarget(&target);

		QVERIFY(MidiLearn::instance()->isEnabled());
		QVERIFY(target.controllerConnection() == nullptr);

		// channel 2, controller 74, value 127
		const Delivery delivery = deliverFromMidiInputThread(makeCc(2, 74, 127));
		QVERIFY(delivery.threadId != QThread::currentThreadId());

		// Negative control (inverted): with MIDILEARN_RACE_CONTROL_INVERTED set,
		// this test asserts the *pre-fix* behaviour - the write happening on the
		// MIDI input thread - and therefore MUST fail. It is how the assertions
		// below are shown to be able to fail at all.
		if (qEnvironmentVariableIsSet("MIDILEARN_RACE_CONTROL_INVERTED"))
		{
			QVERIFY(target.controllerConnection() != nullptr);
		}
		else
		{
			// The MIDI input thread is back and has written nothing: no
			// connection on the model, no MidiController built, no binding
			// counted. The data (channel / controller number) is all it left.
			QVERIFY(target.controllerConnection() == nullptr);
			QVERIFY(MidiLearn::instance()->hasPendingBinding());
			QCOMPARE(MidiLearn::instance()->bindingCount(), before);
			QVERIFY(MidiLearn::instance()->lastBindingThreadId() == seamBefore);
		}

		// The GUI thread delivers it, on the production timer - no direct call
		// into the drain, so this is the path a real learn takes.
		QTRY_VERIFY(target.controllerConnection() != nullptr);

		// ...and the write itself happened here, on this thread. The seam is
		// MidiLearn::lastBindingThreadId(), set inside the bind.
		QCOMPARE(threadIdOf(MidiLearn::instance()->lastBindingThreadId()),
			threadIdOf(QThread::currentThreadId()));
		QVERIFY(MidiLearn::instance()->lastBindingThreadId() != delivery.threadId);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before + 1);
		QVERIFY(!MidiLearn::instance()->hasPendingBinding());

		// The deferred bind built the same binding the immediate path builds:
		// channel 2 becomes 3 in MidiPort's 1-based numbering.
		auto* controller = boundMidiController(&target);
		QVERIFY(controller != nullptr);
		QVERIFY(controller->type() == Controller::ControllerType::Midi);
		QCOMPARE(controller->midiPort().inputChannel(), 3);
		QCOMPARE(controller->midiPort().inputController(), 74);

		// One-shot: the learn bound one control and disarmed itself.
		QVERIFY(!MidiLearn::instance()->isEnabled());
		QVERIFY(MidiLearn::instance()->focusTarget() == nullptr);

		// And the connection the GUI thread built is live: a CC on the bound
		// controller reaches the model, one on another controller does not.
		QSignalSpy spy(&target, SIGNAL(dataChanged()));
		controller->midiPort().processInEvent(makeCc(2, 74, 100), TimePos());
		QCOMPARE(spy.count(), 1);
		controller->midiPort().processInEvent(makeCc(2, 75, 100), TimePos());
		QCOMPARE(spy.count(), 1);
	}

	// The lifetime question. The deferred bind runs later, so the control the
	// user focused can be gone by then - project closed, track deleted, plugin
	// unloaded - all of which are GUI-thread actions that happen between the CC
	// and the drain.
	//
	// Nothing in the hand-off keeps that object alive, and nothing needs to: the
	// MIDI input thread is never told which object to touch, so the only pointer
	// involved is the GUI thread's own QPointer. When the model dies the
	// QPointer nulls itself, the drain finds no target and drops the request.
	void TargetGoneBeforeTheDeferredBindDropsTheRequest()
	{
		const unsigned int before = MidiLearn::instance()->bindingCount();
		const Qt::HANDLE seamBefore = MidiLearn::instance()->lastBindingThreadId();

		// Heap-allocated so the test can destroy it at the point it chooses.
		auto* target = new FloatModel(0.5f, 0.0f, 1.0f, 0.01f);

		// Arm without the GUI timer: this test controls exactly when the drain
		// runs, so it can put the model's death in between.
		MidiLearn::instance()->setFocusTarget(target);
		MidiLearn::instance()->setEnabled(true);

		const Delivery delivery = deliverFromMidiInputThread(makeCc(5, 21, 64));
		QVERIFY(delivery.threadId != QThread::currentThreadId());
		QVERIFY(target->controllerConnection() == nullptr);
		QVERIFY(MidiLearn::instance()->hasPendingBinding());

		// The track/control goes away before the deferred bind runs.
		delete target;

		// The GUI side already knows the target is gone: the QPointer the
		// MIDI-thread hand-off never received has been nulled by ~QObject.
		QVERIFY(MidiLearn::instance()->focusTarget() == nullptr);

		// The drain therefore drops the request instead of writing through a
		// dead pointer: no bind, no crash, nothing counted.
		QVERIFY(!MidiLearn::instance()->applyPendingBinding());
		QVERIFY(!MidiLearn::instance()->hasPendingBinding());
		QCOMPARE(MidiLearn::instance()->bindingCount(), before);
		QVERIFY(MidiLearn::instance()->lastBindingThreadId() == seamBefore);
	}

	// A disarm that races a control-change already claimed or about to be claimed on the MIDI input
	// thread. Whatever the interleaving, once the GUI thread has disarmed AND cancelled and the input
	// thread has returned, no control-change may be left waiting: a waiting one would bind to whatever
	// control the next learn focuses. The interleaving is up to the scheduler, so this repeats the race.
	void ADisarmRacingAClaimLeavesNothingWaiting()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		for (int round = 0; round < 1000; ++round)
		{
			MidiLearn::instance()->setEnabled(true);
			MidiLearn::instance()->setFocusTarget(&target);
			std::thread inputThread([]() {
				MidiLearn::instance()->handleMidiEvent(makeCc(2, 74, 127));
			});
			MidiLearn::instance()->setEnabled(false);
			MidiLearn::instance()->cancelPendingBinding();
			inputThread.join();
			QVERIFY2(!MidiLearn::instance()->hasPendingBinding(),
				qPrintable(QStringLiteral("round %1: a control-change claimed across the disarm was left waiting").arg(round)));
			MidiLearn::instance()->setFocusTarget(nullptr);
		}
		QVERIFY(target.controllerConnection() == nullptr);
	}

	// The stale request, end to end: a control-change claimed for one learn, the learn disarmed and
	// cancelled, re-armed on another control. Applying the queue must not bind the old request.
	void AStaleRequestIsNotBoundByALaterLearn()
	{
		FloatModel first(0.5f, 0.0f, 1.0f, 0.01f);
		FloatModel second(0.5f, 0.0f, 1.0f, 0.01f);
		MidiLearn::instance()->setEnabled(true);
		MidiLearn::instance()->setFocusTarget(&first);
		deliverFromMidiInputThread(makeCc(2, 74, 127));
		QVERIFY(MidiLearn::instance()->hasPendingBinding());

		MidiLearn::instance()->setEnabled(false);
		MidiLearn::instance()->setFocusTarget(nullptr);
		MidiLearn::instance()->cancelPendingBinding();
		MidiLearn::instance()->setEnabled(true);
		MidiLearn::instance()->setFocusTarget(&second);
		QVERIFY(!MidiLearn::instance()->applyPendingBinding());
		QVERIFY(second.controllerConnection() == nullptr);
	}

	// Ported from the integration branch (cluster new-p8-156), unchanged in what it asserts: a pending
	// request that outlives a disarm/rearm must not bind to the new focus.
	void PendingBindingIsDiscardedAfterDisarmAndRearm()
	{
		FloatModel oldTarget(0.5f, 0.0f, 1.0f, 0.01f);
		FloatModel newTarget(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();

		// Keep the GUI timer stopped so the test controls exactly when the
		// deferred request is drained.
		MidiLearn::instance()->setFocusTarget(&oldTarget);
		MidiLearn::instance()->setEnabled(true);
		const Delivery delivery = deliverFromMidiInputThread(makeCc(1, 16, 96));
		QVERIFY(delivery.threadId != QThread::currentThreadId());
		QVERIFY(MidiLearn::instance()->hasPendingBinding());

		// This is the GUI's actual disarm/rearm path. Disarming clears focus,
		// then a new focus is installed before the pending slot is drained.
		MidiLearnGui::instance()->setArmed(false);
		MidiLearnGui::instance()->setArmed(true);
		MidiLearn::instance()->setFocusTarget(&newTarget);

		QVERIFY(!MidiLearn::instance()->applyPendingBinding());
		QVERIFY(newTarget.controllerConnection() == nullptr);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before);
		QVERIFY(!MidiLearn::instance()->hasPendingBinding());
	}

	// The defect 156 names, without the disarm in between: a request claimed for one focus must not be
	// applied once the focus has moved to another control, even while the learn stays armed.
	void PendingBindingIsDiscardedByAFocusChange()
	{
		FloatModel oldTarget(0.5f, 0.0f, 1.0f, 0.01f);
		FloatModel newTarget(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();

		MidiLearn::instance()->setFocusTarget(&oldTarget);
		MidiLearn::instance()->setEnabled(true);
		deliverFromMidiInputThread(makeCc(1, 17, 64));
		QVERIFY(MidiLearn::instance()->hasPendingBinding());

		MidiLearn::instance()->setFocusTarget(&newTarget);

		QVERIFY(!MidiLearn::instance()->applyPendingBinding());
		QVERIFY(newTarget.controllerConnection() == nullptr);
		QVERIFY(oldTarget.controllerConnection() == nullptr);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before);
		QVERIFY(!MidiLearn::instance()->hasPendingBinding());
	}

	//! Cluster new-p16-127, the deferred path: a control-change whose channel is
	//! not one a MIDI message can carry (zero-based 0..15) must not even reach
	//! the pending slot. Queued, it was applied later on the GUI thread and bound
	//! MidiPort channel 0 ("any channel") or a channel the port clamped, never
	//! the channel that was transmitted. Dropping it must leave the learn armed
	//! for the next real control-change.
	void outOfRangeChannelIsNotQueuedForTheGuiThread()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();

		// Stop the GUI bind timer so this test owns every drain, then arm the
		// learn the way the immediate test does.
		MidiLearnGui::instance()->setArmed(false);
		MidiLearn::instance()->setFocusTarget(&target);
		MidiLearn::instance()->setEnabled(true);

		for (const int channel : {-1, 16, 127})
		{
			deliverFromMidiInputThread(makeCc(channel, 74, 127));
			QVERIFY2(!MidiLearn::instance()->hasPendingBinding(),
				qPrintable(QStringLiteral("channel %1 was queued for the GUI thread").arg(channel)));
		}

		QVERIFY(!MidiLearn::instance()->applyPendingBinding());
		QVERIFY(target.controllerConnection() == nullptr);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before);
		QVERIFY(MidiLearn::instance()->isEnabled());
		QVERIFY(MidiLearn::instance()->focusTarget() == static_cast<AutomatableModel*>(&target));

		// The highest channel and controller number a message can carry still
		// bind, deferred as usual, and to the channel that was transmitted.
		deliverFromMidiInputThread(makeCc(15, 127, 64));
		QVERIFY(MidiLearn::instance()->hasPendingBinding());
		QVERIFY(MidiLearn::instance()->applyPendingBinding());
		const auto* controller = boundMidiController(&target);
		QVERIFY(controller != nullptr);
		QCOMPARE(controller->midiPort().inputChannel(), 16);
		QCOMPARE(controller->midiPort().inputController(), 127);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before + 1);
	}

	// The finding's interleaving, deterministically: the MIDI input thread has
	// passed the armed/focus checks and is parked immediately before it
	// publishes its request (the probe). The GUI thread disarms, cancels,
	// re-arms and focuses another control while it is parked, then releases
	// it. The stale request must not be published - the generation the thread
	// checked no longer exists - so nothing is left waiting to bind to the
	// new focus, and a fresh control-change afterwards still binds it.
	void StaleCcIsNotPublishedAfterDisarmAndRearmInterleave()
	{
		FloatModel first(0.5f, 0.0f, 1.0f, 0.01f);
		FloatModel second(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();

		MidiLearn::instance()->setFocusTarget(&first);
		MidiLearn::instance()->setEnabled(true);
		installProbe(1, &second);

		const MidiEvent staleCc = makeCc(2, 74, 127);
		std::thread inputThread([&staleCc]() {
			MidiLearn::instance()->handleMidiEvent(staleCc);
		});
		const bool reachedPublishPoint = awaitProbeReached();
		clearLearnAndRefocus(&second);
		releaseProbe();
		inputThread.join();

		QVERIFY(reachedPublishPoint);
		QVERIFY(!MidiLearn::instance()->hasPendingBinding());
		QVERIFY(!MidiLearn::instance()->applyPendingBinding());
		QVERIFY(first.controllerConnection() == nullptr);
		QVERIFY(second.controllerConnection() == nullptr);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before);

		resetProbe();
		verifyFreshOffThreadCcBinds(&second, 3, 33);
	}

	// The immediate sibling: a control-change handled on the GUI thread has
	// passed the armed/focus checks when the learn state changes underneath
	// it (the probe runs the disarm/cancel/re-arm/focus sequence re-entrantly
	// on this thread, the only way GUI-thread work can interleave here). The
	// binding must be revalidated against the state that was checked, or the
	// stale control-change binds the newly focused control.
	void StaleCcIsNotBoundImmediatelyAfterRearmInterleaves()
	{
		FloatModel first(0.5f, 0.0f, 1.0f, 0.01f);
		FloatModel second(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();

		MidiLearn::instance()->setFocusTarget(&first);
		MidiLearn::instance()->setEnabled(true);
		installProbe(2, &second);

		QVERIFY(!MidiLearn::instance()->handleMidiEvent(makeCc(2, 74, 127)));
		QVERIFY(first.controllerConnection() == nullptr);
		QVERIFY(second.controllerConnection() == nullptr);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before);
		QVERIFY(MidiLearn::instance()->isEnabled());
		QCOMPARE(MidiLearn::instance()->focusTarget(), static_cast<AutomatableModel*>(&second));

		resetProbe();
		verifyFreshImmediateCcBinds(&second, 4, 44);
	}

	// The deferred sibling: a request claimed for one learn is being applied
	// when the learn state changes underneath it (probe, re-entrant as
	// above). Claiming the pending slot is not enough - the claimed
	// generation must still be current when the binding is built, or the
	// stale request binds the newly focused control.
	void StaleClaimIsNotBoundAfterRearmInterleavesBeforeApply()
	{
		FloatModel first(0.5f, 0.0f, 1.0f, 0.01f);
		FloatModel second(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();

		MidiLearn::instance()->setFocusTarget(&first);
		MidiLearn::instance()->setEnabled(true);
		deliverFromMidiInputThread(makeCc(2, 74, 127));
		QVERIFY(MidiLearn::instance()->hasPendingBinding());

		installProbe(3, &second);
		QVERIFY(!MidiLearn::instance()->applyPendingBinding());
		QVERIFY(first.controllerConnection() == nullptr);
		QVERIFY(second.controllerConnection() == nullptr);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before);
		QVERIFY(!MidiLearn::instance()->hasPendingBinding());

		resetProbe();
		verifyFreshOffThreadCcBinds(&second, 5, 55);
	}
};

QTEST_GUILESS_MAIN(MidiLearnThreadTest)
#include "MidiLearnThreadTest.moc"
