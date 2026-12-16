/*
 * ControllerSurfaceTest.cpp - headless proof of the controller surface
 *                             (feature row 19, board task #651): soft-takeover,
 *                             LED/feedback output and mapping templates.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QDomDocument>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <limits>
#include <thread>

#include "LmmsTypes.h"

#include "AutomatableModel.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "ControllerSurface.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MidiController.h"
#include "MidiEvent.h"
#include "MidiLearn.h"
#include "MidiPort.h"
#include "PeakController.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;

namespace
{

//! The synthetic-CC entry point: the same event the MIDI clients hand to
//! MidiLearn::handleMidiEvent and to MidiPort::processInEvent (see
//! MidiClientRaw::processParsedEvent and the SND_SEQ_EVENT_CONTROLLER case of
//! MidiAlsaSeq::run). There is no hardware on this box; every claim in this
//! file is made by feeding this event, so a claim that needs a real controller
//! is not made here.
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

//! Bind \a model through the landed MIDI-learn path - the same one-click
//! binding the Edit > MIDI Learn menu arms - and hand back the controller the
//! learn created. Everything this file proves sits ON that path: it is not a
//! second binding mechanism.
MidiController* bindThroughMidiLearn(AutomatableModel* model, int channel,
	int controllerNumber)
{
	MidiLearn::instance()->setFocusTarget(model);
	MidiLearn::instance()->setEnabled(true);
	if (!MidiLearn::instance()->handleMidiEvent(makeCc(channel, controllerNumber, 127)))
	{
		return nullptr;
	}
	return boundMidiController(model);
}

class BufferResetProbeController final : public Controller
{
public:
	explicit BufferResetProbeController() :
		Controller(ControllerType::Lfo, Engine::getSong(), QStringLiteral("Buffer Reset Probe"))
	{}

	void setNextValue(float value) { m_nextValue = value; }
	int updateCount() const { return m_updateCount; }

protected:
	void updateValueBuffer() override
	{
		m_valueBuffer.fill(m_nextValue);
		m_bufferLastUpdated = runningPeriods();
		++m_updateCount;
	}

private:
	float m_nextValue = 0.5f;
	int m_updateCount = 0;
};

class RunningFrameCountProbeController final : public Controller
{
public:
	explicit RunningFrameCountProbeController() :
		Controller(ControllerType::Lfo, Engine::getSong(), QStringLiteral("Running Frame Count Probe"))
	{}

	static void setPeriods(f_cnt_t periods)
	{
		s_periods.store(periods, std::memory_order_relaxed);
	}
};

//! Wait, in thread tries rather than in clock time, until the thread inside
//! MidiController has parked on the armed test seam (MidiController::armTestSeam).
//! false when the seam was never reached, so a test that armed a point nobody
//! passes fails there instead of hanging on the join.
bool waitForTestSeam()
{
	for (long spin = 0; spin < 100000000L; ++spin)
	{
		if (MidiController::testSeamState() == 1) { return true; }
		std::this_thread::yield();
	}
	return false;
}

//! The template name this file uses. Deliberately not a name a user would
//! pick: saveTemplate() writes a REAL file under the user config dir, and the
//! tests remove it again.
const QString kTemplate = QStringLiteral("zene-surface-selftest");

//! A second name, for the template whose bindings cannot resolve in this
//! project (the case controller.template_list reports as 'missing').
const QString kUnresolvableTemplate = QStringLiteral("zene-surface-unresolvable");

} // namespace

class ControllerSurfaceTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(Engine::getSong() != nullptr);
		// A command-driven case below needs the registry addressable; without
		// this every invoke answers 'the engine is still starting up'.
		ControlRegistry::instance()->setReady(true);
	}

	void cleanupTestCase()
	{
		// Never leave the self-test template behind: saveTemplate() writes into
		// the user's config dir, and a leftover file would show up in the next
		// run's template list.
		ControllerSurface::instance().removeTemplate(kTemplate);
		ControllerSurface::instance().removeTemplate(kUnresolvableTemplate);
		Engine::destroy();
	}

	void cleanup()
	{
		// Never leak an armed learn (or a dangling focus target) into the next
		// test - the MidiLearnTest discipline.
		MidiLearn::instance()->setFocusTarget(nullptr);
		MidiLearn::instance()->setEnabled(false);
		// ... and never leave the interleaving seam armed either.
		MidiController::releaseTestSeam();
		MidiController::armTestSeam(MidiController::SeamPoint::Off);
	}

	void defaultPeakControllerWithoutEffectReturnsSilence()
	{
		PeakController controller(Engine::getSong());
		Controller::triggerFrameCounter();
		QCOMPARE(controller.currentValue(0), 0.0f);
	}

	void runningFrameCountDoesNotWrapAtUnsignedIntLimit()
	{
		RunningFrameCountProbeController controller;
		const f_cnt_t framesPerPeriod = Engine::audioEngine()->framesPerPeriod();
		const f_cnt_t periods = std::numeric_limits<unsigned int>::max() / framesPerPeriod + 1;
		const f_cnt_t expectedFrames = periods * framesPerPeriod;
		RunningFrameCountProbeController::setPeriods(periods);

		const f_cnt_t actualFrames = Controller::runningFrames();
		const float actualTime = Controller::runningTime();
		//! Seconds, not whole seconds: the old expectation divided two integers
		//! before converting, which mirrored the truncation this file's two
		//! runningTime() tests now pin down.
		const float expectedTime = static_cast<float>(static_cast<double>(expectedFrames) /
			static_cast<double>(Engine::audioEngine()->outputSampleRate()));
		Controller::resetFrameCounter();

		QCOMPARE(actualTime, expectedTime);
		QCOMPARE(actualFrames, expectedFrames);
		QCOMPARE(sizeof(Controller::runningFrames()), sizeof(f_cnt_t));
	}

	/*! One period is a fraction of a second, and runningTime() must report it:
	 *  the frame count and the sample rate are both integral (f_cnt_t,
	 *  sample_rate_t), so dividing them before the conversion to float rounded
	 *  every elapsed time down to whole seconds - 0.0 for the first second,
	 *  1.0 until the second, and so on. The clock is injected through s_periods,
	 *  the seam the frame-width test above already uses: no wall clock and no
	 *  sleeping. */
	void runningTimeIsFractionalWithinTheFirstSecond()
	{
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		const double rate = Engine::audioEngine()->outputSampleRate();
		//! A period is shorter than a second in every rate the engine accepts;
		//! otherwise there is no truncation to make visible here.
		QVERIFY(rate > static_cast<double>(frames));

		RunningFrameCountProbeController::setPeriods(1);
		const float onePeriod = Controller::runningTime();
		Controller::resetFrameCounter();

		const float expected = static_cast<float>(static_cast<double>(frames) / rate);
		QVERIFY2(onePeriod > 0.0f,
			qPrintable(QStringLiteral("a period of %1 frames at %2 Hz answers 0 s")
				.arg(frames).arg(rate)));
		QVERIFY2(std::fabs(onePeriod - expected) <= expected * 1e-5f,
			qPrintable(QStringLiteral("runningTime() = %1 s, expected %2 s")
				.arg(onePeriod).arg(expected)));
	}

	/*! The same clock a period later moves by exactly that period, not by zero
	 *  and then by a whole second: the quantization the finding describes is
	 *  only invisible at a one-off reading. */
	void runningTimeAdvancesByOnePeriodNotByOneSecond()
	{
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		const double rate = Engine::audioEngine()->outputSampleRate();
		QVERIFY(rate > static_cast<double>(frames));

		RunningFrameCountProbeController::setPeriods(1);
		const float first = Controller::runningTime();
		RunningFrameCountProbeController::setPeriods(2);
		const float second = Controller::runningTime();
		Controller::resetFrameCounter();

		const float step = static_cast<float>(static_cast<double>(frames) / rate);
		QVERIFY2(std::fabs((second - first) - step) <= step * 1e-5f,
			qPrintable(QStringLiteral("a period advanced the clock by %1 s, expected %2 s")
				.arg(static_cast<double>(second - first)).arg(static_cast<double>(step))));
	}

	void resettingFrameCounterRefreshesControllerBuffer()
	{
		Controller::resetFrameCounter();
		BufferResetProbeController controller;
		controller.setNextValue(0.2f);
		Controller::triggerFrameCounter();
		QCOMPARE(controller.currentValue(0), 0.2f);
		QCOMPARE(controller.updateCount(), 1);

		controller.setNextValue(0.8f);
		Controller::triggerFrameCounter();
		QCOMPARE(controller.currentValue(0), 0.8f);
		QCOMPARE(controller.updateCount(), 2);

		controller.setNextValue(0.4f);
		Controller::resetFrameCounter();
		QCOMPARE(controller.currentValue(0), 0.4f);
		QCOMPARE(controller.updateCount(), 3);
	}

	/*! Soft-takeover: a hardware control that is bound to a control whose
	 *  stored value differs from the knob's position is IGNORED, and the model
	 *  moves only once a control-change crosses the stored value. The negative
	 *  control below (SoftTakeoverOffMovesOnTheFirstCc) is the same sequence
	 *  with the gate off, so this is a real check and not a tautology. */
	void SoftTakeoverWaitsForTheHardwareToCrossTheStoredValue()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Soft Takeover Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 2, 74);
		QVERIFY(controller != nullptr);
		QCOMPARE(controller->midiPort().inputChannel(), 3); // 1-based: CC ch 2 -> 3
		QCOMPARE(controller->midiPort().inputController(), 74);

		// The fader sits at 60%: the takeover waits for 0.6, not for wherever
		// the hardware happens to be.
		controller->setSoftTakeoverEnabled(true);
		controller->setSoftTakeoverTarget(0.6f);
		QVERIFY(controller->softTakeoverEnabled());
		QVERIFY(!controller->softTakeoverCaptured());

		QSignalSpy moved(controller, SIGNAL(valueChanged()));

		// The hardware starts at 0.09 and walks up to 0.59 - every one of these
		// is BELOW the stored value and further than one MIDI step from it, so
		// none of them may move the model. 75/127 = 0.5906, which is 0.0094 away
		// from 0.6: more than the one-step (1/127) tolerance, so still ignored.
		for (int value = 12; value <= 75; ++value)
		{
			controller->midiPort().processInEvent(makeCc(2, 74, value), TimePos());
		}
		QCOMPARE(moved.count(), 0);
		QVERIFY(!controller->softTakeoverCaptured());

		// 76/127 = 0.5984 is the CLOSEST representable control-change value to
		// 0.6 - 0.0016 away, well inside the one-step tolerance. The hardware is
		// at the stored value now, so this is the instant it takes over: a knob
		// cannot be placed on 0.6 exactly, and refusing this step would mean a
		// surface that never takes over.
		controller->midiPort().processInEvent(makeCc(2, 74, 76), TimePos());
		QCOMPARE(moved.count(), 1);
		QVERIFY(controller->softTakeoverCaptured());

		// Stepping past the target moves it too, and no further gate applies.
		controller->midiPort().processInEvent(makeCc(2, 74, 77), TimePos());
		QCOMPARE(moved.count(), 2);

		// From there every further control-change moves it, including ones
		// below the takeover point - the gate is a one-time crossing, not a
		// permanent clamp.
		controller->midiPort().processInEvent(makeCc(2, 74, 30), TimePos());
		QCOMPARE(moved.count(), 3);
		controller->midiPort().processInEvent(makeCc(2, 74, 120), TimePos());
		QCOMPARE(moved.count(), 4);
	}

	/*! The crossing the test above proves is an OBSERVED one: the hardware has
	 *  to be seen to pass the stored value. A first control-change that already
	 *  sits on the far side of the target is not a crossing - the knob was
	 *  never at the stored value - so it must be ignored rather than capture
	 *  the control and jump the model to the hardware's position. */
	void SoftTakeoverNeedsAnObservedCrossingNotTheFirstSample()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface No Spurious Capture Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 8, 76);
		QVERIFY(controller != nullptr);
		controller->setSoftTakeoverEnabled(true);
		controller->setSoftTakeoverTarget(0.5f);

		QSignalSpy moved(controller, SIGNAL(valueChanged()));

		// The knob rests at 0.5 and the hardware already sits at 101/127 =
		// 0.795, well above it. Nothing has crossed 0.5 yet, so this must not
		// take the control over: 0.795 is nowhere near the target, so the
		// one-step tolerance cannot be what refuses it.
		controller->midiPort().processInEvent(makeCc(8, 76, 101), TimePos());
		QCOMPARE(moved.count(), 0);
		QVERIFY(!controller->softTakeoverCaptured());

		// Still above the target after a second value - same verdict, so the
		// refusal above is not just about the very first event.
		controller->midiPort().processInEvent(makeCc(8, 76, 110), TimePos());
		QCOMPARE(moved.count(), 0);
		QVERIFY(!controller->softTakeoverCaptured());

		// Now the hardware comes DOWN through the stored value: 101/127 = 0.795
		// was above 0.5 and 60/127 = 0.472 is below it. That is a crossing, and
		// 0.472 is 0.028 away from the target - far outside the one-step
		// tolerance - so only the observed crossing can capture here.
		controller->midiPort().processInEvent(makeCc(8, 76, 60), TimePos());
		QCOMPARE(moved.count(), 1);
		QVERIFY(controller->softTakeoverCaptured());
	}

	/*! LED feedback does not touch the port. It used to borrow it - an input-only
	 *  control was moved to Duplex with its output channel pointed at this
	 *  control's channel, and both were given back on disable - which rewrote the
	 *  port's mode on the control thread while the MIDI input thread read it
	 *  (cluster 5137). The feedback write now has its own gate on the port, so
	 *  neither the mode nor the channel is ever changed, in either direction, and
	 *  a control the user only listens to is never exposed as an output. */
	void FeedbackNeverChangesThePortModeOrChannel()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Feedback Port Restore Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 9, 90);
		QVERIFY(controller != nullptr);
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);

		const MidiPort::Mode modeBefore = controller->midiPort().mode();
		const int channelBefore = controller->midiPort().outputChannel();
		QVERIFY(channelBefore != controller->midiPort().inputChannel());

		controller->setFeedbackEnabled(true);
		QVERIFY(controller->feedbackEnabled());
		QVERIFY(controller->midiPort().mode() == modeBefore);
		QCOMPARE(controller->midiPort().outputChannel(), channelBefore);
		// ... and the lamp write still left the port, on the control's own channel.
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(1));

		controller->setFeedbackEnabled(false);
		QVERIFY(!controller->feedbackEnabled());
		QVERIFY(controller->midiPort().mode() == modeBefore);
		QCOMPARE(controller->midiPort().outputChannel(), channelBefore);

		// A port the user made Duplex on a channel of its own is left alone too.
		controller->midiPort().setMode(MidiPort::Mode::Duplex);
		controller->midiPort().setOutputChannel(3);
		controller->setFeedbackEnabled(true);
		controller->setFeedbackEnabled(false);
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Duplex);
		QCOMPARE(controller->midiPort().outputChannel(), 3);
	}

	/*! The takeover target and the crossing gate are ONE piece of state, so a
	 *  target change and the re-arm that goes with it cannot be seen apart.
	 *  This is the interleaving the split state allowed: an event reads the
	 *  target, the control thread retargets the control and re-arms the gate,
	 *  and the event then captures the freshly armed gate against the point it
	 *  replaced - soft takeover defeated by a knob that never went near the new
	 *  stored value.
	 *
	 *  The interleaving is exact, not hoped for: the event thread parks on the
	 *  seam right after its read and the setter runs while it is parked. Two
	 *  real threads, one handshake, no sleep and no timing. */
	void ATargetChangeDuringAnEventDoesNotCaptureTheNewGate()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Interleave Target Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 3, 40);
		QVERIFY(controller != nullptr);
		controller->setSoftTakeoverEnabled(true);
		controller->setSoftTakeoverTarget(0.2f);
		QVERIFY(!controller->softTakeoverCaptured());

		QSignalSpy moved(controller, SIGNAL(valueChanged()));

		// 25/127 = 0.1969 is AT the 0.2 target (inside one MIDI step) and nowhere
		// near the 0.6 the setter installs below.
		MidiController::armTestSeam(MidiController::SeamPoint::AfterSettingsRead);
		std::thread inputThread([controller]() {
			controller->midiPort().processInEvent(makeCc(3, 40, 25), TimePos());
		});
		const bool parked = waitForTestSeam();

		// The control thread's retarget, landing inside that event.
		controller->setSoftTakeoverTarget(0.6f);
		MidiController::releaseTestSeam();
		inputThread.join();

		QVERIFY(parked);
		QVERIFY2(!controller->softTakeoverCaptured(),
			"an event that read the old target must not capture the gate re-armed for the new one");
		QCOMPARE(moved.count(), 0);
		QCOMPARE(controller->softTakeoverTarget(), 0.6f);

		// And the re-armed gate still does its job for the target it now has: a
		// control-change AT 0.6 captures. The negative control for the assertion
		// above - it is not "nothing ever captures".
		controller->midiPort().processInEvent(makeCc(3, 40, 76), TimePos()); // 76/127 = 0.598
		QVERIFY(controller->softTakeoverCaptured());
		QCOMPARE(moved.count(), 1);
	}

	/*! The feedback flag and the port's feedback gate are one decision: the
	 *  toggle opens the gate and only then publishes "on", so an event can never
	 *  see feedback on while the port would drop the write. The interleaving is
	 *  exact: the toggle parks on the seam before it does anything, and the event
	 *  runs while it is parked. The port keeps its mode throughout. */
	void FeedbackIsNotVisibleToAnEventUntilItIsPublished()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Interleave Feedback Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 4, 41);
		QVERIFY(controller != nullptr);
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		const int channelBefore = controller->midiPort().outputChannel();
		const quint64 offeredBefore = controller->midiPort().outputEventsOffered();
		const quint64 writtenBefore = controller->midiPort().outputEventsWritten();

		MidiController::armTestSeam(MidiController::SeamPoint::FeedbackEnable);
		std::thread toggleThread([controller]() { controller->setFeedbackEnabled(true); });
		const bool parked = waitForTestSeam();

		// The event that lands inside the toggle. Feedback has not been published
		// yet, so this event offers nothing.
		controller->midiPort().processInEvent(makeCc(4, 41, 90), TimePos());
		const quint64 offeredDuring = controller->midiPort().outputEventsOffered();

		MidiController::releaseTestSeam();
		toggleThread.join();

		QVERIFY(parked);
		QCOMPARE(offeredDuring, offeredBefore);
		QVERIFY(controller->feedbackEnabled());
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		QCOMPARE(controller->midiPort().outputChannel(), channelBefore);

		// Negative control: once the toggle has published, a control-change DOES
		// write back, and the count is the two writes that exist - the toggle's
		// own and this event's.
		QCOMPARE(controller->midiPort().outputEventsWritten(), writtenBefore + 1);
		controller->midiPort().processInEvent(makeCc(4, 41, 30), TimePos());
		QCOMPARE(controller->midiPort().outputEventsOffered(), offeredBefore + 2);
		QCOMPARE(controller->midiPort().outputEventsWritten(), writtenBefore + 2);
	}

	/*! The reverse interleaving, and the one the shared port mode raced on: an
	 *  event is in flight having read feedback ON, and the control thread turns
	 *  feedback OFF. The toggle must not change the port's mode, subscriptions
	 *  or input side - the event's own input path reads them - and the event's
	 *  late write meets a closed gate: offered, not written. */
	void FeedbackToggledOffDuringAnEventLeavesThePortAlone()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Interleave Feedback Off Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 5, 42);
		QVERIFY(controller != nullptr);
		controller->midiPort().subscribeReadablePort(QStringLiteral("surface-5137-in"));
		const MidiPort::Map portsBefore = controller->midiPort().readablePorts();
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);

		controller->setFeedbackEnabled(true);
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		const quint64 offeredBefore = controller->midiPort().outputEventsOffered();
		const quint64 writtenBefore = controller->midiPort().outputEventsWritten();
		QSignalSpy moved(controller, SIGNAL(valueChanged()));

		MidiController::armTestSeam(MidiController::SeamPoint::AfterSettingsRead);
		std::thread inputThread([controller]() {
			controller->midiPort().processInEvent(makeCc(5, 42, 100), TimePos());
		});
		const bool parked = waitForTestSeam();

		controller->setFeedbackEnabled(false);
		const bool modeDuring = controller->midiPort().mode() == MidiPort::Mode::Input;
		const bool inputDuring = controller->midiPort().isInputEnabled();
		MidiController::releaseTestSeam();
		inputThread.join();

		QVERIFY(parked);
		QVERIFY2(modeDuring, "turning feedback off moved the port's mode under an event in flight");
		QVERIFY(inputDuring);
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		QVERIFY(controller->midiPort().readablePorts() == portsBefore);
		QVERIFY(!controller->feedbackEnabled());
		// The in-flight event was delivered, and its late write met the closed gate.
		QCOMPARE(moved.count(), 1);
		QCOMPARE(controller->midiPort().outputEventsOffered(), offeredBefore + 1);
		QCOMPARE(controller->midiPort().outputEventsWritten(), writtenBefore);
		// Input still flows afterwards.
		controller->midiPort().processInEvent(makeCc(5, 42, 20), TimePos());
		QCOMPARE(moved.count(), 2);
	}

	/*! The feedback setting is shared with the MIDI input thread: processInEvent
	 *  runs on whatever thread the event arrived on (MidiAlsaSeq::run,
	 *  MidiClientRaw::processParsedEvent, the WinMM and Apple input threads),
	 *  while the setters run on the control thread - the GUI toggle, the
	 *  controller.feedback / controller.soft_takeover commands, a mapping
	 *  template. An event must therefore act on ONE read of the settings: the
	 *  configuration it started with. Acting on a later read is not only a torn
	 *  read of a field the other thread is writing, it makes the effect of a
	 *  user's toggle depend on where in the event it landed.
	 *
	 *  The seam that makes that interleaving deterministic - no second thread,
	 *  no sleep, no timing - is Controller::valueChanged(): it is emitted from
	 *  inside processInEvent, and a DIRECT connection runs the slot right there,
	 *  so the slot below is the control thread toggling feedback while this very
	 *  event is in flight. */
	void AnEventUsesTheFeedbackSettingItStartedWith()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Settings Snapshot Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 6, 22);
		QVERIFY(controller != nullptr);

		// Feedback on, so this event has a write to make.
		controller->setFeedbackEnabled(true);
		QVERIFY(controller->feedbackEnabled());
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		const quint64 offeredBefore = controller->midiPort().outputEventsOffered();

		bool flipped = false;
		const QMetaObject::Connection connection = QObject::connect(controller,
			&Controller::valueChanged, controller,
			[controller, &flipped]()
			{
				if (flipped) { return; }
				flipped = true;
				controller->setFeedbackEnabled(false);
			}, Qt::DirectConnection);

		controller->midiPort().processInEvent(makeCc(6, 22, 100), TimePos());
		QObject::disconnect(connection);

		// The toggle really landed inside the event, and it really turned the
		// setting off - so the assertion below is about which read the event
		// used, not about a toggle that never happened.
		QVERIFY(flipped);
		QVERIFY(!controller->feedbackEnabled());

		// The event offered its feedback write because feedback was ON when it
		// started. The port's feedback gate is closed by the time the write gets
		// there, so the event is OFFERED, not written: the counter that is
		// asserted is the one taken before the port's own gate. A program that
		// re-read the setting would have offered nothing.
		QCOMPARE(controller->midiPort().outputEventsOffered(), offeredBefore + 1);
	}

	/*! The other direction, and the reason the test above is not "feedback is
	 *  always on": an event that STARTED with feedback off must not pick the
	 *  flag up half way through. The slot switches feedback on while the event
	 *  is in flight; that switch writes the stored value itself - one offered
	 *  event, the documented behaviour of enabling feedback - and the event
	 *  under test must add nothing to it. */
	void AnEventDoesNotPickUpFeedbackSwitchedOnMidEvent()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Settings Late Feedback Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 7, 23);
		QVERIFY(controller != nullptr);
		QVERIFY(!controller->feedbackEnabled());
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		const quint64 offeredBefore = controller->midiPort().outputEventsOffered();

		bool flipped = false;
		const QMetaObject::Connection connection = QObject::connect(controller,
			&Controller::valueChanged, controller,
			[controller, &flipped]()
			{
				if (flipped) { return; }
				flipped = true;
				controller->setFeedbackEnabled(true);
			}, Qt::DirectConnection);

		controller->midiPort().processInEvent(makeCc(7, 23, 64), TimePos());
		QObject::disconnect(connection);

		QVERIFY(flipped);
		QVERIFY(controller->feedbackEnabled());

		// Exactly the one write enabling feedback makes; the event itself wrote
		// nothing, because feedback was off when it started.
		QCOMPARE(controller->midiPort().outputEventsOffered(), offeredBefore + 1);
	}

	/*! The soft-takeover target is project state: a project saved with takeover
	 *  armed reopens with the target it had, not with a target of zero. The
	 *  enabled flag alone would reopen a control that captures on the very
	 *  first control-change - the one thing soft takeover exists to prevent. */
	void TheSoftTakeoverTargetSurvivesTheProjectRoundTrip()
	{
		FloatModel knob(0.25f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Target Round Trip Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 10, 91);
		QVERIFY(controller != nullptr);
		controller->setSoftTakeoverEnabled(true);
		controller->setSoftTakeoverTarget(0.25f);

		QDomDocument doc;
		QDomElement root = doc.createElement("lmms");
		doc.appendChild(root);
		QDomElement modelElement = doc.createElement("surfacetargetroundtrip");
		root.appendChild(modelElement);
		knob.saveSettings(doc, modelElement, "knob");

		FloatModel reloaded(0.25f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Target Round Trip Reloaded"));
		reloaded.loadSettings(modelElement, "knob");

		MidiController* restored = boundMidiController(&reloaded);
		QVERIFY(restored != nullptr);
		QVERIFY(restored->softTakeoverEnabled());
		QCOMPARE(restored->softTakeoverTarget(), 0.25f);
		QVERIFY(!restored->softTakeoverCaptured());

		// The consequence, not just the number: with the target restored, a
		// control-change that sits on the far side of 0.25 without ever
		// crossing it does not capture. Against a target of zero it would.
		QSignalSpy moved(restored, SIGNAL(valueChanged()));
		restored->midiPort().processInEvent(makeCc(10, 91, 100), TimePos());
		QCOMPARE(moved.count(), 0);
		QVERIFY(!restored->softTakeoverCaptured());
	}

	/*! The negative control for the test above: with soft-takeover OFF - the
	 *  default - the very first control-change moves the model. Without this,
	 *  the ignored CCs above could be explained by something other than the
	 *  gate. */
	void SoftTakeoverOffMovesOnTheFirstCc()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Hard Takeover Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 2, 75);
		QVERIFY(controller != nullptr);
		QVERIFY(!controller->softTakeoverEnabled());

		QSignalSpy moved(controller, SIGNAL(valueChanged()));
		controller->midiPort().processInEvent(makeCc(2, 75, 12), TimePos());
		QCOMPARE(moved.count(), 1);
	}

	/*! LED/feedback output, measured at the client boundary. There is no
	 *  hardware on this box, so the strongest measurable claim in-process is
	 *  "the write reached the MIDI client": MidiPort::processOutEvent() counts
	 *  the events it hands to m_midiClient->processOutEvent(), and that counter
	 *  is read here. The client's own bytes go to sendByte(), which the dummy
	 *  client no-ops - so this test does NOT prove a lamp lit, and says so. */
	void FeedbackIsAMeasuredWriteToTheOutputClient()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Feedback Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 4, 21);
		QVERIFY(controller != nullptr);

		// The port starts as a plain INPUT port, so nothing can travel out.
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		QCOMPARE(controller->midiPort().outputEventsOffered(), quint64(0));
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(0));

		// Feedback off (the default): a control-change moves the model and
		// writes nothing back.
		controller->midiPort().processInEvent(makeCc(4, 21, 100), TimePos());
		QCOMPARE(controller->midiPort().outputEventsOffered(), quint64(0));
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(0));

		// Enabling it writes the stored value straight back - through the port's
		// own feedback gate, so the port stays the INPUT port and keeps its
		// output channel (cluster 5137: it used to be moved to Duplex).
		const int outputChannelBefore = controller->midiPort().outputChannel();
		controller->setFeedbackEnabled(true);
		QVERIFY(controller->feedbackEnabled());
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		QCOMPARE(controller->midiPort().outputChannel(), outputChannelBefore);
		QCOMPARE(controller->midiPort().outputEventsOffered(), quint64(1));
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(1));

		// The value written is the model's, as the byte the hardware receives.
		// The CC value 100 set the controller's last value; 100/127 rounds to
		// 100. This is the mapping, asserted rather than assumed.
		controller->midiPort().processInEvent(makeCc(4, 21, 100), TimePos());
		QCOMPARE(controller->feedbackByte(), 100);
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(2));

		// Every later move writes back too, and the port's two counters stay in
		// step because nothing filtered the event out on the way.
		controller->midiPort().processInEvent(makeCc(4, 21, 0), TimePos());
		QCOMPARE(controller->feedbackByte(), 0);
		QCOMPARE(controller->midiPort().outputEventsOffered(), quint64(3));
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(3));

		// A forced write outside the control-change path is the same shape - the
		// seam a caller (and controller.feedback) uses.
		QVERIFY(controller->sendFeedback());
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(4));

		// Turning it off stops the writes: the negative control for the whole
		// measurement.
		controller->setFeedbackEnabled(false);
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(4));
		controller->midiPort().processInEvent(makeCc(4, 21, 64), TimePos());
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(4));
	}

	/*! A feedback write the port cannot carry is reported as a failure.
	 *  MidiPort::processOutEvent() gates the write on the port's mode, so with
	 *  the port input-only the event is dropped before the MIDI client sees
	 *  it - the port's written counter stays put. sendFeedback() must not
	 *  answer true for a write the port refused; the positive control below
	 *  proves the false is that gate and not a sendFeedback() that always says
	 *  no. */
	void FeedbackWriteReportsFailureWhenThePortCannotSend()
	{
		FloatModel fader(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Fader Knob"));

		// The public method on a freshly bound control: feedback was never
		// enabled, so the port is input-only and cannot send.
		MidiController* controller = bindThroughMidiLearn(&fader, 6, 40);
		QVERIFY(controller != nullptr);
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(0));
		QVERIFY(!controller->sendFeedback());
		QCOMPARE(controller->midiPort().outputEventsWritten(), quint64(0));

		// The positive control: feedback on moves the port to Duplex, and the
		// same call now writes and says so.
		controller->setFeedbackEnabled(true);
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Duplex);
		const quint64 written = controller->midiPort().outputEventsWritten();
		QVERIFY(controller->sendFeedback());
		QCOMPARE(controller->midiPort().outputEventsWritten(), written + 1);

		// Turning feedback off gives the port its Input mode back - the
		// reconfiguration path - and the answer follows the port back.
		controller->setFeedbackEnabled(false);
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);
		QVERIFY(!controller->sendFeedback());
		QCOMPARE(controller->midiPort().outputEventsWritten(), written + 1);

		// A port the user disabled is the same answer, and the port is left as
		// the rest of the file expects it.
		controller->midiPort().setMode(MidiPort::Mode::Disabled);
		QVERIFY(!controller->sendFeedback());
		QCOMPARE(controller->midiPort().outputEventsWritten(), written + 1);
		controller->midiPort().setMode(MidiPort::Mode::Input);
	}

	/*! Mapping templates: save the project's current bindings under a name,
	 *  list the name, read it back with the surface flags intact, and apply it.
	 *  The template store is files outside the project, so this test writes a
	 *  real file and removes it again in cleanupTestCase(). */
	void TemplatesSaveListReadAndApply()
	{
		ControllerSurface& surface = ControllerSurface::instance();
		surface.removeTemplate(kTemplate); // a leftover from an interrupted run

		FloatModel knob(0.25f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Template Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 5, 30);
		QVERIFY(controller != nullptr);
		controller->setSoftTakeoverEnabled(true);
		controller->setSoftTakeoverTarget(0.25f);
		controller->setFeedbackEnabled(true);

		const QStringList before = surface.listTemplates();
		QVERIFY(surface.saveTemplate(kTemplate));

		const QStringList after = surface.listTemplates();
		QCOMPARE(after.size(), before.size() + 1);
		QVERIFY(after.contains(kTemplate));
		QVERIFY(surface.templatePathFor(kTemplate).endsWith(QStringLiteral(".json")));

		const ControllerTemplate saved = surface.loadTemplate(kTemplate);
		QCOMPARE(saved.name, kTemplate);
		QCOMPARE(saved.bindings.size(), 1);
		// 1-based channel: CC channel 5 -> MidiPort channel 6.
		QCOMPARE(saved.bindings.first().channel, 6);
		QCOMPARE(saved.bindings.first().controller, 30);
		QCOMPARE(saved.bindings.first().targetName, knob.fullDisplayName());
		// The two flags travel with the binding: a template that restored only
		// the addresses would leave every fader hard-taking-over.
		QVERIFY(saved.bindings.first().softTakeover);
		QVERIFY(saved.bindings.first().feedback);

		// Applying it re-binds the control. That REPLACES the controller this
		// test was holding, so nothing below may use the old pointer.
		QCOMPARE(surface.applyTemplate(kTemplate), 1);

		MidiController* rebound = boundMidiController(&knob);
		QVERIFY(rebound != nullptr);
		QCOMPARE(rebound->midiPort().inputChannel(), 6);
		QCOMPARE(rebound->midiPort().inputController(), 30);
		QVERIFY(rebound->softTakeoverEnabled());
		QVERIFY(rebound->feedbackEnabled());
		// Feedback is carried by the port's own gate, not by a mode change.
		QVERIFY(rebound->midiPort().mode() == MidiPort::Mode::Input);
		// The re-bound control drives the model on the synthetic CC. Soft takeover
		// is armed at the model's 0.25, so the FIRST CC alone must not move it:
		// there is no observed crossing yet. See
		// SoftTakeoverNeedsAnObservedCrossingNotTheFirstSample.
		QSignalSpy moved(rebound, SIGNAL(valueChanged()));
		rebound->midiPort().processInEvent(makeCc(5, 30, 100), TimePos());
		QCOMPARE(moved.count(), 0);
		// The second CC comes from the other side of 0.25: that is a crossing, so
		// this one captures and reaches the model.
		rebound->midiPort().processInEvent(makeCc(5, 30, 0), TimePos());
		QCOMPARE(moved.count(), 1);

		// The bindings the project reports are the same list the template holds.
		const QVector<ControllerTemplateBinding> current = surface.currentBindings();
		QCOMPARE(current.size(), 1);
		QCOMPARE(current.first().targetName, knob.fullDisplayName());
		QCOMPARE(current.first().channel, 6);
		QCOMPARE(current.first().controller, 30);
		QVERIFY(current.first().feedback);

		QVERIFY(surface.removeTemplate(kTemplate));
		QVERIFY(!surface.listTemplates().contains(kTemplate));
	}

	/*! Negative controls for the template store: a control that is not in the
	 *  project does not resolve, and a template that was never saved does not
	 *  bind anything. Without these, "applyTemplate returned 1" above could be
	 *  read as "it binds whatever it is given". */
	void TemplatesReportWhatTheyCannotResolve()
	{
		ControllerSurface& surface = ControllerSurface::instance();
		QVERIFY(surface.resolveTarget(QStringLiteral("no such control in this project"))
			== nullptr);
		QVERIFY(surface.resolveTarget(QString()) == nullptr);
		QCOMPARE(surface.applyTemplate(QStringLiteral("zene-surface-never-saved")), 0);
		QVERIFY(surface.loadTemplate(QStringLiteral("zene-surface-never-saved"))
			.bindings.isEmpty());
	}

	/*! Luna cluster new-p8-1: controller.template_apply's description says the
	 *  project is marked modified ("This creates project state (the model's
	 *  <connection> element), so the project is marked modified"), and the
	 *  handler itself never calls setModified() - so a reading of
	 *  ControlCommandsControllerTemplates.cpp alone looks as though new bindings
	 *  can land on a clean project, and a save or a quit then drops them without
	 *  a dirty-project warning. The marking lives where the write does:
	 *  ControllerSurface::applyTemplate marks the Song modified once it has bound
	 *  a control. This drives the REAL command from a clean project and checks
	 *  the flag the quit prompt reads. */
	void ApplyingATemplateMarksTheProjectModified()
	{
		// The template store hangs off the working directory, which can sit on a
		// read-only mount; keep this case's template in a directory of its own and
		// put the previous one back on every return path (the ControlChainPresetTest
		// pattern for the stores beside it).
		QTemporaryDir store;
		QVERIFY(store.isValid());
		const auto restoreDir = qScopeGuard([previous = ConfigManager::inst()->workingDir()] {
			ConfigManager::inst()->setWorkingDir(previous);
		});
		ConfigManager::inst()->setWorkingDir(store.path());

		ControllerSurface& surface = ControllerSurface::instance();
		surface.removeTemplate(kTemplate);

		FloatModel knob(0.25f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Applying Knob"));
		QVERIFY(bindThroughMidiLearn(&knob, 7, 40) != nullptr);
		QVERIFY(surface.saveTemplate(kTemplate));

		Song* song = Engine::getSong();
		// A clean project. setModified(bool) is private; noteProjectSaved() is
		// the product's own "this file holds everything" path - a save.
		song->noteProjectSaved(QString());
		QVERIFY2(!song->isModified(), "the project did not start clean");

		const ControlResult applied = ControlRegistry::instance()->invoke(
			QStringLiteral("controller.template_apply"),
			{{QStringLiteral("name"), kTemplate}});
		QVERIFY2(applied.ok, qPrintable(applied.errorMessage));
		QVERIFY2(applied.result.value(QStringLiteral("bound")).toInt() >= 1,
			qPrintable(QStringLiteral("bound=%1")
				.arg(applied.result.value(QStringLiteral("bound")).toInt())));
		QVERIFY2(song->isModified(),
			"controller.template_apply bound a control and left the project clean: saving or "
			"quitting would drop the new <connection> without a dirty-project warning");

		QVERIFY(surface.removeTemplate(kTemplate));
	}

	/*! The other half of the same flag: applying a template whose every target
	 *  is gone changes no project state, so a clean project must stay clean. The
	 *  marking is the surface's `created > 0` branch, not an unconditional "a
	 *  command ran", which is what makes `skipped` honest. */
	void ATemplateThatBindsNothingLeavesTheProjectClean()
	{
		QTemporaryDir store;
		QVERIFY(store.isValid());
		const auto restoreDir = qScopeGuard([previous = ConfigManager::inst()->workingDir()] {
			ConfigManager::inst()->setWorkingDir(previous);
		});
		ConfigManager::inst()->setWorkingDir(store.path());

		ControllerSurface& surface = ControllerSurface::instance();
		surface.removeTemplate(kUnresolvableTemplate);

		// A template saved against another project: controller.template_list
		// reports its binding as 'missing' here, and applying it binds nothing.
		ControllerTemplate elsewhere;
		elsewhere.name = kUnresolvableTemplate;
		ControllerTemplateBinding binding;
		binding.channel = 3;
		binding.controller = 21;
		binding.targetName = QStringLiteral("no such control in this project");
		elsewhere.bindings.append(binding);
		QFile file(surface.templatePathFor(kUnresolvableTemplate));
		QVERIFY(QDir().mkpath(ControllerSurface::templateDirectory()));
		QVERIFY(file.open(QIODevice::WriteOnly));
		QVERIFY(file.write(QJsonDocument(elsewhere.toJson()).toJson(QJsonDocument::Compact)) > 0);
		file.close();

		Song* song = Engine::getSong();
		song->noteProjectSaved(QString());
		QVERIFY2(!song->isModified(), "the project did not start clean");

		const ControlResult applied = ControlRegistry::instance()->invoke(
			QStringLiteral("controller.template_apply"),
			{{QStringLiteral("name"), kUnresolvableTemplate}});
		QVERIFY2(applied.ok, qPrintable(applied.errorMessage));
		QCOMPARE(applied.result.value(QStringLiteral("bound")).toInt(), 0);
		QCOMPARE(applied.result.value(QStringLiteral("skipped")).toInt(), 1);
		QVERIFY2(!song->isModified(),
			"a template that bound nothing marked the project modified");

		QVERIFY(surface.removeTemplate(kUnresolvableTemplate));
	}

	/*! Luna cluster 2772: controller.template_delete of a name the store does
	 *  NOT hold removes no file, so it must record no undo step. Before the fix
	 *  the handler attached an IRREVERSIBLE transaction whatever removeTemplate
	 *  returned, and the registry records the newest transaction's step - so
	 *  control.undo answered 'irreversible' for the no-op and the caller's real
	 *  edit, still on the journal, stayed applied.
	 *
	 *  The delete that DOES remove a file is the negative control at the top:
	 *  it must still record its one honest irreversible step. */
	void DeletingATemplateThatDoesNotExistRecordsNoUndoStep()
	{
		// The template store hangs off the working directory; keep this case in
		// a directory of its own and put the previous one back on every return
		// path (the pattern the two template cases above use).
		QTemporaryDir store;
		QVERIFY(store.isValid());
		const auto restoreDir = qScopeGuard([previous = ConfigManager::inst()->workingDir()] {
			ConfigManager::inst()->setWorkingDir(previous);
		});
		ConfigManager::inst()->setWorkingDir(store.path());

		ControlRegistry* registry = ControlRegistry::instance();
		ControllerSurface& surface = ControllerSurface::instance();
		auto invoke = [registry](const char* id, const QJsonObject& args) {
			return registry->invoke(QString::fromLatin1(id), args);
		};

		// Negative control: a delete that removes the file still records.
		QVERIFY(surface.saveTemplate(kTemplate));
		const ControlResult deleted = invoke("controller.template_delete",
			{{QStringLiteral("name"), kTemplate}});
		QVERIFY2(deleted.ok, qPrintable(deleted.errorMessage));
		QVERIFY(deleted.result.value(QStringLiteral("removed")).toBool());
		QVERIFY(registry->lastTransaction() != nullptr);
		QCOMPARE(registry->lastTransaction()->command, QStringLiteral("controller.template_delete"));

		// The real edit whose undo the no-op must not block: one Song
		// checkpoint, so control.undo has a step to unwind.
		Song* song = Engine::getSong();
		const int tempoBefore = song->getTempo();
		const int wanted = tempoBefore == 133 ? 120 : 133;
		const ControlResult edited = invoke("transport.set_tempo", {{QStringLiteral("bpm"), wanted}});
		QVERIFY2(edited.ok, qPrintable(edited.errorMessage));
		const ControlRegistry::Transaction* record = registry->lastTransaction();
		QVERIFY(record != nullptr);
		QVERIFY(record->step != 0);
		const QString recordedCommand = record->command;  // copies: the list can grow
		const quint64 recordedStep = record->step;

		// The no-op: nothing of that name is in the store, so no file changes...
		const ControlResult noop = invoke("controller.template_delete",
			{{QStringLiteral("name"), QStringLiteral("zene-surface-never-saved")}});
		QVERIFY2(noop.ok, qPrintable(noop.errorMessage));
		QVERIFY2(!noop.result.value(QStringLiteral("removed")).toBool(),
			"a name that is not in the store was reported as removed");

		// ...so the previous edit is still the newest transaction, and one undo
		// reaches it instead of spending itself on a no-op.
		QVERIFY(registry->lastTransaction() != nullptr);
		QCOMPARE(registry->lastTransaction()->command, recordedCommand);
		QCOMPARE(registry->lastTransaction()->step, recordedStep);
		const ControlResult undone = invoke("control.undo", QJsonObject());
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY2(undone.result.value(QStringLiteral("undone")).toBool(), "nothing was undone");
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(), recordedCommand);
		QCOMPARE(song->getTempo(), tempoBefore);
	}

	/*! The surface flags survive the project's own serialisation: they are
	 *  written into the model's <connection> element by
	 *  MidiController::saveSettings, which is why they are project state and
	 *  why the A16 rows for controller.soft_takeover and controller.feedback
	 *  are mutating. */
	void SurfaceFlagsSurviveTheProjectRoundTrip()
	{
		FloatModel knob(0.25f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Round Trip Knob"));

		MidiController* controller = bindThroughMidiLearn(&knob, 6, 22);
		QVERIFY(controller != nullptr);
		controller->setSoftTakeoverEnabled(true);
		controller->setFeedbackEnabled(true);

		QDomDocument doc;
		QDomElement root = doc.createElement("lmms");
		doc.appendChild(root);
		QDomElement modelElement = doc.createElement("surfaceroundtrip");
		root.appendChild(modelElement);
		knob.saveSettings(doc, modelElement, "knob");

		const QString xml = doc.toString();
		QVERIFY(xml.contains(QStringLiteral("softtakeover=\"1\"")));
		QVERIFY(xml.contains(QStringLiteral("feedback=\"1\"")));

		FloatModel reloaded(0.25f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Round Trip Reloaded"));
		reloaded.loadSettings(modelElement, "knob");

		MidiController* restored = boundMidiController(&reloaded);
		QVERIFY(restored != nullptr);
		QVERIFY(restored->softTakeoverEnabled());
		QVERIFY(restored->feedbackEnabled());
		QCOMPARE(restored->midiPort().inputChannel(), 7);
		QCOMPARE(restored->midiPort().inputController(), 22);
	}

	/*! controller.soft_takeover records a PAIRED COMMAND inverse (the crash.enable /
	 *  crash.disable shape), so control.undo restores the captured flag and target
	 *  instead of refusing and leaving the record as the newest transaction. A second
	 *  control.undo reverses the first (the inverse records its own transaction). */
	void SoftTakeoverChangesAreUndoneByControlUndo()
	{
		FloatModel knob(0.25f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Surface Undo Knob"));
		MidiController* controller = bindThroughMidiLearn(&knob, 12, 41);
		QVERIFY(controller != nullptr);
		controller->setSoftTakeoverEnabled(true);
		controller->setSoftTakeoverTarget(0.6f);

		ControlRegistry* registry = ControlRegistry::instance();
		const QString name = knob.fullDisplayName();
		const ControlResult changed = registry->invoke(QStringLiteral("controller.soft_takeover"),
			{{QStringLiteral("control"), name}, {QStringLiteral("enabled"), false},
				{QStringLiteral("target"), 0.2}});
		QVERIFY2(changed.ok, qPrintable(changed.errorMessage));
		QVERIFY(!controller->softTakeoverEnabled());
		QCOMPARE(controller->softTakeoverTarget(), 0.2f);

		const ControlResult undone = registry->invoke(QStringLiteral("control.undo"), {});
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY2(controller->softTakeoverEnabled(), "control.undo must restore the captured flag");
		QCOMPARE(controller->softTakeoverTarget(), 0.6f);
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("controller.soft_takeover"));

		// The undo is itself a recorded command: undoing it re-applies the change.
		const ControlResult redone = registry->invoke(QStringLiteral("control.undo"), {});
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QVERIFY(!controller->softTakeoverEnabled());
		QCOMPARE(controller->softTakeoverTarget(), 0.2f);
	}

	/*! Two bound controls that share a fullDisplayName() are AMBIGUOUS, and an
	 *  ambiguous name must be refused rather than resolved to whichever
	 *  ControllerConnection happens to come first in the list. The same
	 *  command already refuses an empty 'control' when more than one control is
	 *  bound (findBoundControl's `all.size() > 1`); naming one of two identical
	 *  names is the same unanswerable question asked a different way.
	 *
	 *  Two FloatModels under the song share a parent and a display name, so
	 *  their fullDisplayName() is the same string - the collision a user hits
	 *  with two identically named plugins or two copies of one device. Both are
	 *  bound here through the landed MIDI-learn path. */
	void DuplicateControlNamesAreRefusedNotResolvedToTheFirstBinding()
	{
		const QString name = QStringLiteral("Surface Ambiguous Knob");
		FloatModel first(0.25f, 0.0f, 1.0f, 0.01f, Engine::getSong(), name);
		FloatModel second(0.75f, 0.0f, 1.0f, 0.01f, Engine::getSong(), name);

		QVERIFY(bindThroughMidiLearn(&first, 10, 31) != nullptr);
		QVERIFY(bindThroughMidiLearn(&second, 11, 32) != nullptr);

		// The collision is real: the two models really do answer to ONE name.
		QCOMPARE(first.fullDisplayName(), second.fullDisplayName());
		QVERIFY(!first.fullDisplayName().isEmpty());

		// Naming that name must be refused, typed, and must change NEITHER
		// binding: picking the first would write to a control the caller did
		// not choose.
		const ControlResult result = ControlRegistry::instance()->invoke(
			QStringLiteral("controller.soft_takeover"),
			{{QStringLiteral("control"), first.fullDisplayName()},
				{QStringLiteral("enabled"), true}});
		QVERIFY2(!result.ok, "a control name two bound controls answer to must be refused");
		QVERIFY2(result.errorMessage.contains(QStringLiteral("2")),
			qPrintable(QStringLiteral("ok=%1 message=[%2]").arg(result.ok).arg(result.errorMessage)));

		QVERIFY(!boundMidiController(&first)->softTakeoverEnabled());
		QVERIFY(!boundMidiController(&second)->softTakeoverEnabled());
	}
};

QTEST_GUILESS_MAIN(ControllerSurfaceTest)
#include "ControllerSurfaceTest.moc"
