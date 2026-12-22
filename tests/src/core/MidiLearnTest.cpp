/*
 * MidiLearnTest.cpp - headless proof of the global MIDI-learn mode.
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

#include <limits>

#include <QDomDocument>
#include <QPointer>
#include <QScopedPointer>
#include <QSignalSpy>
#include <QtTest>

#include "AutomatableModel.h"
#include "AudioEngine.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "Engine.h"
#include "MidiController.h"
#include "MidiEvent.h"
#include "MidiLearn.h"
#include "MeterModel.h"
#include "MidiPort.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;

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

} // namespace

class MidiLearnTest : public QObject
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
		// Never leak an armed learn (or a dangling focus target) into the next test.
		MidiLearn::instance()->setFocusTarget(nullptr);
		MidiLearn::instance()->setEnabled(false);
	}

	void NegativeTickLengthReturnsZeroFrames()
	{
		QCOMPARE(TimePos(-1).frames(1.0f), f_cnt_t{0});
	}

	void NegativeFramesPerTickReturnsZeroFrames()
	{
		QCOMPARE(TimePos(1).frames(-1.0f), f_cnt_t{0});
	}

	// The frame-to-tick direction carries the same contract as the
	// tick-to-frame one above: a rate that is zero, negative or not a number
	// describes no tick position at all.  Dividing by it yields NaN or
	// infinity, and converting that to an int is undefined behaviour, so the
	// answer is "no position" (0 ticks) - the same answer frames() gives.
	void InvalidFramesPerTickReturnsNoPosition()
	{
		QCOMPARE(TimePos::fromFrames(1024, 0.0f).getTicks(), tick_t{0});
		QCOMPARE(TimePos::fromFrames(1024, -1.0f).getTicks(), tick_t{0});
		QCOMPARE(TimePos::fromFrames(1024, std::numeric_limits<float>::quiet_NaN()).getTicks(), tick_t{0});
		QCOMPARE(TimePos::fromFrames(1024, std::numeric_limits<float>::infinity()).getTicks(), tick_t{0});
	}

	//! Cluster new-p14-338: TimePos::ticksPerBar(TimeSig) divides integers, so a
	//! hand-built TimeSig{1, 256} would give zero. The product never builds one:
	//! every TimeSig comes from a MeterModel, whose numerator and denominator
	//! are clamped to 1..32. This pins that contract - out-of-range values are
	//! clamped, and every signature the model can hold leaves a nonzero bar and
	//! beat, so the modulo and division helpers have a nonzero divisor.
	void everyMeterModelSignatureHasNonzeroTicksPerBarAndBeat()
	{
		MeterModel meter(nullptr);
		meter.numeratorModel().setValue(0);
		meter.denominatorModel().setValue(256);
		QCOMPARE(meter.getNumerator(), 1);
		QCOMPARE(meter.getDenominator(), 32);

		const TimePos pos(1000);
		for (int num = 1; num <= 32; ++num)
		{
			for (int den = 1; den <= 32; ++den)
			{
				meter.numeratorModel().setValue(num);
				meter.denominatorModel().setValue(den);
				QCOMPARE(meter.getNumerator(), num);
				QCOMPARE(meter.getDenominator(), den);
				const TimeSig sig(meter);
				QVERIFY2(TimePos::ticksPerBar(sig) >= 6, qPrintable(QStringLiteral("%1/%2").arg(num).arg(den)));
				QVERIFY2(pos.ticksPerBeat(sig) >= 6, qPrintable(QStringLiteral("%1/%2").arg(num).arg(den)));
				QVERIFY(pos.getTickWithinBar(sig) < TimePos::ticksPerBar(sig));
				QVERIFY(pos.getBeatWithinBar(sig) >= 0);
				QVERIFY(pos.getTickWithinBeat(sig) < pos.ticksPerBeat(sig));
			}
		}
	}

	//! Cluster new-p16-182: fittedValue() does not clamp NaN (std::clamp passes it through), so a
	//! NaN denominator can sit in the model - as the numerator test above already allows for
	//! getNumerator. The denominator divides in ticksPerBar(sig), so it reads as one, exactly
	//! like the numerator, instead of through an undefined float-to-int conversion.
	void aNonFiniteDenominatorIsReadAsOne()
	{
		MeterModel meter(nullptr);
		meter.denominatorModel().setValue(std::numeric_limits<float>::quiet_NaN());
		QCOMPARE(meter.getDenominator(), 1);
		const TimeSig sig(meter);
		QVERIFY(TimePos::ticksPerBar(sig) >= 6);
		meter.denominatorModel().setValue(std::numeric_limits<float>::infinity());
		QCOMPARE(meter.getDenominator(), 32);
	}

	//! Cluster new-p15-273: replacing a controller connection gives up the old
	//! one - disconnected and disposed of, not left alive driving the model -
	//! and a connection that dies later must not clear the connection that
	//! replaced it. Driven through the binding a learn creates, which is the
	//! product's own caller.
	void replacingTheControllerConnectionGivesUpTheOldOne()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		MidiLearn::instance()->setFocusTarget(&target);
		MidiLearn::instance()->setEnabled(true);
		QVERIFY(MidiLearn::instance()->handleMidiEvent(makeCc(2, 74, 127)));
		ControllerConnection* const first = target.controllerConnection();
		QVERIFY(first != nullptr);
		QPointer<ControllerConnection> watchedFirst(first);

		// Connection B replaces A. A must be disposed of: leaving it alive leaked
		// it, and kept its valueChanged() wired to the model's dataChanged().
		QPointer<ControllerConnection> second(new ControllerConnection(nullptr));
		target.setControllerConnection(second.data());
		QVERIFY2(watchedFirst.isNull(), "the replaced controller connection was not disposed of");
		QCOMPARE(target.controllerConnection(), second.data());

		// A connection destroyed while another one is in place must not clear the
		// connection the model holds: the old connection's destroyed() handler
		// used to do exactly that.
		ControllerConnection* const stranger = new ControllerConnection(nullptr);
		QObject::connect(stranger, &QObject::destroyed, &target,
			&AutomatableModel::unlinkControllerConnection);
		delete stranger;
		QCOMPARE(target.controllerConnection(), second.data());

		// Giving the connection up disposes of it as well (the model owns it).
		target.setControllerConnection(nullptr);
		QVERIFY2(second.isNull(), "the connection the model gave up was not disposed of");
		QVERIFY(target.controllerConnection() == nullptr);
	}

	//! Cluster new-p23-49: pointing a connection at the controller it already
	//! drives is a no-op. The unguarded path removed the controller from the
	//! connection, added it back and connected valueChanged() a second time, so
	//! one controller change reached the model twice. An LFO is the non-owned,
	//! non-Dummy controller type whose valueChanged() the connection shares; the
	//! signal is emitted directly, so no clock, timer or render thread is used.
	void settingAnUnownedControllerToItselfDoesNotDoubleConnect()
	{
		QScopedPointer<Controller> lfo(Controller::create(Controller::ControllerType::Lfo, nullptr));
		QVERIFY(lfo != nullptr);

		{
			ControllerConnection connection(lfo.data());
			QCOMPARE(connection.getController(), lfo.data());
			QCOMPARE(lfo->connectionCount(), 1);

			QSignalSpy spy(&connection, SIGNAL(valueChanged()));
			lfo->valueChanged();
			QCOMPARE(spy.count(), 1);

			connection.setController(lfo.data());

			QCOMPARE(connection.getController(), lfo.data());
			QCOMPARE(lfo->connectionCount(), 1);
			spy.clear();
			lfo->valueChanged();
			QCOMPARE(spy.count(), 1);
		}
	}

	//! Cluster new-p14-73: setting a connection to the MIDI controller it already
	//! owns is a no-op. The owned controller used to be disposed of before the
	//! new value was assigned, so the connection kept driving a freed controller.
	//! Driven through the learn binding and the connection's own setController().
	void settingAnOwnedControllerToItselfKeepsIt()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		MidiLearn::instance()->setFocusTarget(&target);
		MidiLearn::instance()->setEnabled(true);
		QVERIFY(MidiLearn::instance()->handleMidiEvent(makeCc(2, 74, 127)));
		ControllerConnection* const connection = target.controllerConnection();
		QVERIFY(connection != nullptr);
		MidiController* const owned = boundMidiController(&target);
		QVERIFY(owned != nullptr);
		QPointer<MidiController> watched(owned);

		connection->setController(connection->getController());

		// The owned controller must still be alive, still be the one the
		// connection drives, and still reach the model.
		QVERIFY2(!watched.isNull(), "the owned controller was disposed of by setting it to itself");
		QCOMPARE(connection->getController(), static_cast<Controller*>(owned));
		QCOMPARE(boundMidiController(&target), owned);
		QSignalSpy spy(&target, SIGNAL(dataChanged()));
		owned->midiPort().processInEvent(makeCc(2, 74, 100), TimePos());
		QCOMPARE(spy.count(), 1);
	}

	// A frame count that no tick count can hold is no position either: the
	// conversion to a tick_t would be undefined behaviour as well.
	void UnrepresentableFrameCountReturnsNoPosition()
	{
		const auto huge = std::numeric_limits<f_cnt_t>::max();
		QCOMPARE(TimePos::fromFrames(huge, 1.0f).getTicks(), tick_t{0});
	}

	// The valid case must keep the exact tick position it had before: the
	// quotient is still computed in float and truncated towards zero.
	void ValidFramesPerTickKeepsTheTickPosition()
	{
		QCOMPARE(TimePos::fromFrames(192, 4.0f).getTicks(), tick_t{48});
		QCOMPARE(TimePos::fromFrames(0, 4.0f).getTicks(), tick_t{0});
	}

	// The positive case: arm learn, point it at a control, feed the same
	// synthetic CC the MIDI client feeds, and a binding must appear on that
	// control - with the channel and controller number that were transmitted.
	void SyntheticCcBindsFocusedControl()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		QVERIFY(target.controllerConnection() == nullptr);

		const unsigned int before = MidiLearn::instance()->bindingCount();

		MidiLearn::instance()->setFocusTarget(&target);
		MidiLearn::instance()->setEnabled(true);
		QVERIFY(MidiLearn::instance()->isEnabled());

		// channel 2, controller 74, value 127
		QVERIFY(MidiLearn::instance()->handleMidiEvent(makeCc(2, 74, 127)));

		auto* controller = boundMidiController(&target);
		QVERIFY(controller != nullptr);
		QVERIFY(controller->type() == Controller::ControllerType::Midi);
		// MidiPort channels are 1-based: channel 2 becomes 3.
		QCOMPARE(controller->midiPort().inputChannel(), 3);
		QCOMPARE(controller->midiPort().inputController(), 74);

		// One-shot: a learn binds one control and disarms.
		QVERIFY(!MidiLearn::instance()->isEnabled());
		QVERIFY(MidiLearn::instance()->focusTarget() == nullptr);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before + 1);

		// And the binding actually drives the model: a CC on the bound port
		// reaches the model's dataChanged, a CC on another controller does not.
		QSignalSpy spy(&target, SIGNAL(dataChanged()));
		controller->midiPort().processInEvent(makeCc(2, 74, 100), TimePos());
		QCOMPARE(spy.count(), 1);
		controller->midiPort().processInEvent(makeCc(2, 75, 100), TimePos());
		QCOMPARE(spy.count(), 1);
		controller->midiPort().processInEvent(makeCc(3, 74, 100), TimePos());
		QCOMPARE(spy.count(), 1);
		// The model reads the controller value once the period advances.
		// ValueBuffer::interpolate() ramps from the previous value at frame 0 to
		// the new one at the last frame, so read the end of the period.
		Controller::triggerFrameCounter();
		const int lastFrame = Engine::audioEngine()->framesPerPeriod() - 1;
		QVERIFY(target.controllerValue(lastFrame) > 0.0f);
	}

	// Save the project, reload it, and the binding must be identical and still
	// drive the same model - through the project's existing ControllerConnection
	// serialisation, no second format.
	void BindingSurvivesProjectRoundTrip()
	{
		FloatModel target(0.25f, 0.0f, 1.0f, 0.01f);

		MidiLearn::instance()->setFocusTarget(&target);
		MidiLearn::instance()->setEnabled(true);
		QVERIFY(MidiLearn::instance()->handleMidiEvent(makeCc(4, 22, 64)));
		QVERIFY(boundMidiController(&target) != nullptr);

		QDomDocument doc;
		QDomElement root = doc.createElement("lmms");
		doc.appendChild(root);
		QDomElement modelElement = doc.createElement("learnroundtrip");
		root.appendChild(modelElement);
		target.saveSettings(doc, modelElement, "knob");

		// The binding went out through the existing conventions: a <connection>
		// holding a serialised <Midicontroller> with its midiport settings.
		const QString xml = doc.toString();
		QVERIFY(xml.contains("connection"));
		QVERIFY(xml.contains("Midicontroller"));
		QVERIFY(xml.contains("inputcontroller"));

		// Reload into a fresh model, as a project load does.
		FloatModel reloaded(0.25f, 0.0f, 1.0f, 0.01f);
		reloaded.loadSettings(modelElement, "knob");

		auto* reloadedController = boundMidiController(&reloaded);
		QVERIFY(reloadedController != nullptr);
		QVERIFY(reloadedController != boundMidiController(&target));
		QVERIFY(reloadedController->type() == Controller::ControllerType::Midi);
		QCOMPARE(reloadedController->midiPort().inputChannel(), 5);
		QCOMPARE(reloadedController->midiPort().inputController(), 22);

		// It drives the reloaded model, not the original.
		QSignalSpy reloadedSpy(&reloaded, SIGNAL(dataChanged()));
		QSignalSpy originalSpy(&target, SIGNAL(dataChanged()));
		reloadedController->midiPort().processInEvent(makeCc(4, 22, 127), TimePos());
		QCOMPARE(reloadedSpy.count(), 1);
		QCOMPARE(originalSpy.count(), 0);
	}

	// Negative control: with learn mode off (the default), the very same
	// synthetic CC must not create a binding, must not consume the focus target
	// and must not arm anything.
	void LearnOffIgnoresTheSameCc()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();

		QVERIFY(!MidiLearn::instance()->isEnabled());
		MidiLearn::instance()->setFocusTarget(&target);

		const bool inverted = qEnvironmentVariableIsSet("MIDILEARN_NEGATIVE_CONTROL_INVERTED");

		if (!inverted)
		{
			QVERIFY(!MidiLearn::instance()->handleMidiEvent(makeCc(2, 74, 127)));
			QVERIFY(target.controllerConnection() == nullptr);
			QCOMPARE(MidiLearn::instance()->bindingCount(), before);
			// Even a flood of CCs leaves the offline path inert.
			for (int i = 0; i < 512; ++i)
			{
				QVERIFY(!MidiLearn::instance()->handleMidiEvent(makeCc(i % 16, i % 128, 127)));
			}
			QVERIFY(target.controllerConnection() == nullptr);
			QCOMPARE(MidiLearn::instance()->bindingCount(), before);
		}
		else
		{
			// Deliberately inverted expectation. This run MUST fail; it is how the
			// negative control is shown to be a real check rather than a tautology.
			QVERIFY(MidiLearn::instance()->handleMidiEvent(makeCc(2, 74, 127)));
			QVERIFY(target.controllerConnection() != nullptr);
		}
	}

	// Armed, but nothing focused: a CC must not invent a target.
	void ArmedWithoutFocusTargetDoesNotBind()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		MidiLearn::instance()->setEnabled(true);
		MidiLearn::instance()->setFocusTarget(nullptr);
		QVERIFY(!MidiLearn::instance()->handleMidiEvent(makeCc(2, 74, 127)));
		QVERIFY(MidiLearn::instance()->isEnabled());
		QVERIFY(target.controllerConnection() == nullptr);
	}

	// Only control changes map; notes and bends must pass straight through.
	void NonControlChangeDoesNotBind()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		MidiLearn::instance()->setFocusTarget(&target);
		MidiLearn::instance()->setEnabled(true);
		QVERIFY(!MidiLearn::instance()->handleMidiEvent(MidiEvent(MidiNoteOn, 2, 60, 100)));
		QVERIFY(!MidiLearn::instance()->handleMidiEvent(MidiEvent(MidiPitchBend, 2, 0, 64)));
		QVERIFY(target.controllerConnection() == nullptr);
		QVERIFY(MidiLearn::instance()->isEnabled());
	}

	//! Cluster new-p16-127, the lower end: a MIDI control-change carries a
	//! zero-based channel 0..15, so -1 is not a channel any wire can carry.
	//! Learn used to add one and bind MidiPort channel 0 - "any channel" - so
	//! the learned control then followed every channel instead of the one the
	//! controller transmitted on. The event must bind nothing, and it must not
	//! spend the learn: the next real control-change still binds.
	void negativeMidiChannelDoesNotBind()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();
		MidiLearn::instance()->setFocusTarget(&target);
		MidiLearn::instance()->setEnabled(true);

		const bool bound = MidiLearn::instance()->handleMidiEvent(makeCc(-1, 74, 127));

		const auto* controller = boundMidiController(&target);
		QVERIFY2(!bound && controller == nullptr,
			qPrintable(QStringLiteral("channel -1 bound MidiPort channel %1")
				.arg(controller != nullptr ? controller->midiPort().inputChannel() : -1)));
		QCOMPARE(MidiLearn::instance()->bindingCount(), before);
		QVERIFY(MidiLearn::instance()->isEnabled());
		QVERIFY(MidiLearn::instance()->focusTarget() == static_cast<AutomatableModel*>(&target));

		// ...and it stays usable: the first channel a wire can carry binds.
		QVERIFY(MidiLearn::instance()->handleMidiEvent(makeCc(0, 74, 127)));
		controller = boundMidiController(&target);
		QVERIFY(controller != nullptr);
		QCOMPARE(controller->midiPort().inputChannel(), 1);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before + 1);
	}

	//! Cluster new-p16-127, the upper end: channel 16 and above is not a channel
	//! a message can carry either. It used to become MidiPort channel 17+, which
	//! the port's IntModel clamps back onto channel 16, so the learn bound a
	//! different channel than the one that was transmitted.
	void midiChannelAboveFifteenDoesNotBind()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();

		for (const int channel : {16, 17, 127})
		{
			MidiLearn::instance()->setFocusTarget(&target);
			MidiLearn::instance()->setEnabled(true);

			const bool bound = MidiLearn::instance()->handleMidiEvent(makeCc(channel, 74, 127));

			const auto* controller = boundMidiController(&target);
			QVERIFY2(!bound && controller == nullptr,
				qPrintable(QStringLiteral("channel %1 bound MidiPort channel %2")
					.arg(channel)
					.arg(controller != nullptr ? controller->midiPort().inputChannel() : -1)));
			QCOMPARE(MidiLearn::instance()->bindingCount(), before);
			// The learn is neither spent nor re-aimed by a malformed message.
			QVERIFY(MidiLearn::instance()->isEnabled());
			QVERIFY(MidiLearn::instance()->focusTarget() == static_cast<AutomatableModel*>(&target));
		}
	}

	//! Cluster new-p16-127, the other side of the bound: channel 15 and
	//! controller 127 are the highest values a MIDI message can carry, and the
	//! new range check must not reject them. Port channels are 1-based, so the
	//! highest channel is stored as 16.
	void highestMidiChannelAndControllerStillBind()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();
		MidiLearn::instance()->setFocusTarget(&target);
		MidiLearn::instance()->setEnabled(true);

		QVERIFY(MidiLearn::instance()->handleMidiEvent(makeCc(15, 127, 64)));

		const auto* controller = boundMidiController(&target);
		QVERIFY(controller != nullptr);
		QCOMPARE(controller->midiPort().inputChannel(), 16);
		QCOMPARE(controller->midiPort().inputController(), 127);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before + 1);
	}

	// The audio device thread is running for the whole of this test
	// (Engine::init(true) starts AudioDummy, which calls
	// AudioEngine::renderNextPeriod() in a loop). With learn armed and a control
	// focused, hundreds of real audio periods must not produce a binding: the
	// audio path has no call site into MidiLearn.
	void AudioPeriodDoesNotLearn()
	{
		FloatModel target(0.5f, 0.0f, 1.0f, 0.01f);
		const unsigned int before = MidiLearn::instance()->bindingCount();

		MidiLearn::instance()->setFocusTarget(&target);
		MidiLearn::instance()->setEnabled(true);

		QTest::qWait(250); // ~10 audio periods at 44.1 kHz / 1024 frames

		QVERIFY(target.controllerConnection() == nullptr);
		QCOMPARE(MidiLearn::instance()->bindingCount(), before);
		QVERIFY(MidiLearn::instance()->isEnabled()); // still waiting for a CC
	}
};

QTEST_GUILESS_MAIN(MidiLearnTest)
#include "MidiLearnTest.moc"
