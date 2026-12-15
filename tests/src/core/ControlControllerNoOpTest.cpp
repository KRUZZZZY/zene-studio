/*
 * ControlControllerNoOpTest.cpp - controller.soft_takeover and controller.feedback
 *                                 record nothing when the control already holds
 *                                 what the call asks for (cluster new-p22-17).
 *
 * The two verbs of the controller surface wrote unconditionally: unlike
 * mixer.cue_send (src/core/ControlCommandsCueMix.cpp, `if (after == before)`)
 * and comp.play_all_takes (src/core/ControlCommandsCompGroup.cpp, `if (previous
 * != enabled)`) they called Engine::getSong()->setModified() and appended a
 * transaction on EVERY successful call - including one whose 'enabled',
 * 'target' or 'feedback' value the control already held. Two costs, both
 * measured here:
 *
 *   - the project was marked dirty by a call that changed nothing, so saving
 *     rewrote an identical <connection> element and quitting asked about an
 *     unsaved change that did not exist;
 *   - the no-op became the NEWEST transaction, so the next control.undo
 *     replayed it - it dispatched an inverse carrying the values the control
 *     already held - and the real change under it stayed applied while the
 *     reply named a command as undone. (The rule ControlNoteNoOpUndoTest.cpp
 *     pins down for the note transforms.)
 *
 * The seams are the registry's own: the retained record count and the newest
 * record from control.transactions, the project's modified flag from Song, and
 * the port's own output counter - the same counter controller.feedback reports
 * as 'written'. Nothing here reads a clock, sleeps or waits: every assertion is
 * about state that is already there when the call returns.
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
 */

#include <QtTest>

#include <QJsonObject>
#include <QString>

#include "AutomatableModel.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MidiController.h"
#include "MidiLearn.h"
#include "MidiPort.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! How many transaction records the registry retains right now.
int transactionCount()
{
	return run(QStringLiteral("control.transactions"))
		.result.value(QStringLiteral("count")).toInt();
}

//! The command id on the newest record, or an empty string when there is none.
QString newestCommand()
{
	const ControlRegistry::Transaction* record = ControlRegistry::instance()->lastTransaction();
	return record != nullptr ? record->command : QString();
}

//! The project starts a case clean: a mark an earlier case left cannot make a
//! no-op look dirty, and a mark this case expects cannot come from one before it.
void clearModified()
{
	Engine::getSong()->noteProjectSaved(QString());
}

//! Bind @a knob the way controller.map binds (bindMidiController): a MidiController
//! on \a channel and controller number \a cc, with the target's display name as
//! the address controller.soft_takeover and controller.feedback resolve.
MidiController* bindKnob(FloatModel* knob, int channel, int cc)
{
	return bindMidiController(knob, channel, cc);
}

} // namespace

class ControlControllerNoOpTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(Engine::getSong() != nullptr);
		// Without this every invoke() answers 'the engine is still starting up'.
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	/*! The finding's first half. A soft-takeover call that leaves the flag and the
	 *  target exactly where they are changed nothing, so it marks nothing modified
	 *  and records no transaction - the mixer.cue_send rule. The FIRST call in this
	 *  test is the positive control: the same assertions on a change that is real. */
	void aSoftTakeoverCallWithTheCurrentValuesRecordsNothing()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("No-Op Takeover Knob"));
		MidiController* controller = bindKnob(&knob, 3, 21);
		QVERIFY(controller != nullptr);
		QVERIFY(!controller->softTakeoverEnabled());

		const QJsonObject args{{QStringLiteral("control"), knob.fullDisplayName()},
			{QStringLiteral("enabled"), true}, {QStringLiteral("target"), 0.4}};

		clearModified();
		const int recordsBeforeChange = transactionCount();
		const ControlResult changed = run(QStringLiteral("controller.soft_takeover"), args);
		QVERIFY2(changed.ok, qPrintable(changed.errorMessage));
		QVERIFY(controller->softTakeoverEnabled());
		QCOMPARE(controller->softTakeoverTarget(), 0.4f);
		QCOMPARE(transactionCount(), recordsBeforeChange + 1);
		QVERIFY(Engine::getSong()->isModified());
		QVERIFY2(changed.result.value(QStringLiteral("changed")).toBool(),
			"the first call really did move the flag and the target");

		// The control now holds exactly what the next call asks for.
		clearModified();
		QVERIFY(!Engine::getSong()->isModified());
		const int recordsBeforeNoOp = transactionCount();

		const ControlResult again = run(QStringLiteral("controller.soft_takeover"), args);
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(transactionCount(), recordsBeforeNoOp);
		QVERIFY2(!Engine::getSong()->isModified(),
			"a call that changed nothing marked the project modified: a save would rewrite "
			"an identical <connection> element");
		QVERIFY2(again.result.contains(QStringLiteral("changed")),
			"the reply does not say whether it changed anything");
		QVERIFY2(!again.result.value(QStringLiteral("changed")).toBool(),
			"a call the control already satisfies reported a change");
		QCOMPARE(again.result.value(QStringLiteral("soft_takeover")).toBool(), true);
		QCOMPARE(static_cast<float>(again.result.value(QStringLiteral("takeover_target")).toDouble()), 0.4f);
	}

	/*! The same verb with no 'target': the value it waits for is derived from the
	 *  model, so a second identical call derives the same point and must again be a
	 *  no-op rather than a recorded re-arm. */
	void aSoftTakeoverCallWithAnUnchangedDerivedTargetRecordsNothing()
	{
		FloatModel knob(0.25f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("No-Op Derivation Knob"));
		MidiController* controller = bindKnob(&knob, 7, 30);
		QVERIFY(controller != nullptr);

		const QJsonObject args{{QStringLiteral("control"), knob.fullDisplayName()},
			{QStringLiteral("enabled"), true}};
		// The default a fresh MidiController holds: the point the first call has
		// to move, or the derivation below would be untestable.
		QCOMPARE(controller->softTakeoverTarget(), 0.0f);
		// The point the command derives: the model's value mapped onto the
		// controller's 0..1 domain. The model is bound, so the value it reports is
		// the controller's own buffered one - the same reading the handler takes.
		const float span = knob.maxValue() - knob.minValue();
		const float derived = (knob.value() - knob.minValue()) / span;
		const ControlResult changed = run(QStringLiteral("controller.soft_takeover"), args);
		QVERIFY2(changed.ok, qPrintable(changed.errorMessage));
		QVERIFY2(qFuzzyCompare(controller->softTakeoverTarget(), derived),
			qPrintable(QStringLiteral("the command did not derive the takeover target from the model: "
				"target=%1 derived=%2 model=%3 min=%4 max=%5")
				.arg(controller->softTakeoverTarget()).arg(derived).arg(knob.value())
				.arg(knob.minValue()).arg(knob.maxValue())));

		clearModified();
		const int recordsBefore = transactionCount();
		const ControlResult again = run(QStringLiteral("controller.soft_takeover"), args);
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(transactionCount(), recordsBefore);
		QVERIFY(!Engine::getSong()->isModified());
		QVERIFY2(!again.result.value(QStringLiteral("changed")).toBool(),
			"the derived target is the one the control already waits for");
		QCOMPARE(controller->softTakeoverTarget(), derived);
	}

	/*! The finding's second half. Re-enabling feedback that is already on changed
	 *  nothing - and it wrote a feedback control-change the hardware never asked
	 *  for. 'written' is the port's own count, so the no-op answers false. */
	void aFeedbackCallWithTheCurrentValueRecordsNothing()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("No-Op Feedback Knob"));
		MidiController* controller = bindKnob(&knob, 5, 40);
		QVERIFY(controller != nullptr);
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Input);

		const QJsonObject args{{QStringLiteral("control"), knob.fullDisplayName()},
			{QStringLiteral("enabled"), true}};
		clearModified();
		const int recordsBeforeChange = transactionCount();
		const ControlResult changed = run(QStringLiteral("controller.feedback"), args);
		QVERIFY2(changed.ok, qPrintable(changed.errorMessage));
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Duplex);
		QCOMPARE(transactionCount(), recordsBeforeChange + 1);
		QVERIFY(Engine::getSong()->isModified());
		QVERIFY2(changed.result.value(QStringLiteral("changed")).toBool(),
			"enabling feedback is a real change");
		QVERIFY2(changed.result.value(QStringLiteral("written")).toBool(),
			"enabling feedback writes the stored value to the port");
		QCOMPARE(changed.result.value(QStringLiteral("mode")).toString(), QStringLiteral("duplex"));

		clearModified();
		const int recordsBeforeNoOp = transactionCount();
		const quint64 writesBeforeNoOp = controller->midiPort().outputEventsWritten();

		const ControlResult again = run(QStringLiteral("controller.feedback"), args);
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(transactionCount(), recordsBeforeNoOp);
		QVERIFY2(!Engine::getSong()->isModified(),
			"a call that changed nothing marked the project modified");
		QCOMPARE(controller->midiPort().outputEventsWritten(), writesBeforeNoOp);
		QVERIFY2(!again.result.value(QStringLiteral("written")).toBool(),
			"a call that changed nothing still wrote a feedback control-change");
		QVERIFY2(!again.result.value(QStringLiteral("changed")).toBool(),
			"a call the control already satisfies reported a change");
		QCOMPARE(again.result.value(QStringLiteral("mode")).toString(), QStringLiteral("duplex"));
		QVERIFY(controller->feedbackEnabled());
	}

	void feedbackRealignsAnOutputChannelAfterInputChannelChanges()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Feedback Channel Knob"));
		MidiController* controller = bindKnob(&knob, 5, 41);
		QVERIFY(controller != nullptr);
		const QJsonObject args{{QStringLiteral("control"), knob.fullDisplayName()},
			{QStringLiteral("enabled"), true}};
		QVERIFY(run(QStringLiteral("controller.feedback"), args).ok);
		controller->midiPort().setInputChannel(6);
		QCOMPARE(controller->midiPort().outputChannel(), 5);
		clearModified();
		const int before = transactionCount();
		const ControlResult result = run(QStringLiteral("controller.feedback"), args);
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		QCOMPARE(controller->midiPort().outputChannel(), 6);
		QVERIFY(result.result.value(QStringLiteral("changed")).toBool());
		QVERIFY(result.result.value(QStringLiteral("written")).toBool());
		QCOMPARE(transactionCount(), before + 1);
		QVERIFY(Engine::getSong()->isModified());
	}

	/*! The harm the no-op record does: with it on top, control.undo replays it and
	 *  the REAL change underneath stays applied while the reply names a command as
	 *  undone. The no-op must record nothing, so undo still reaches the real change. */
	void aSoftTakeoverNoOpLeavesTheRealChangeAsTheNewestUndoStep()
	{
		FloatModel knob(0.1f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("No-Op Takeover Undo Knob"));
		MidiController* controller = bindKnob(&knob, 9, 55);
		QVERIFY(controller != nullptr);

		const QJsonObject change{{QStringLiteral("control"), knob.fullDisplayName()},
			{QStringLiteral("enabled"), true}, {QStringLiteral("target"), 0.3}};
		const ControlResult applied = run(QStringLiteral("controller.soft_takeover"), change);
		QVERIFY2(applied.ok, qPrintable(applied.errorMessage));
		QVERIFY(controller->softTakeoverEnabled());

		// The identical call right after it: the no-op this test is about.
		const ControlResult again = run(QStringLiteral("controller.soft_takeover"), change);
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(newestCommand(), QStringLiteral("controller.soft_takeover"));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("controller.soft_takeover"));
		QVERIFY2(!controller->softTakeoverEnabled(),
			"control.undo replayed the no-op instead of taking back the real change: the "
			"flag it restored is the one the control already held");
		QCOMPARE(controller->softTakeoverTarget(), 0.0f);
	}

	/*! The positive control for the two no-op cases: a feedback change still records
	 *  its own step, and the reconfiguration path (on, then off) gives the port mode
	 *  back the way it borrowed it. A guard that recorded nothing at all would fail
	 *  here. */
	void aChangedFeedbackStillRecordsAStepAndGivesThePortModeBack()
	{
		FloatModel knob(0.5f, 0.0f, 1.0f, 0.01f, Engine::getSong(),
			QStringLiteral("Feedback Reconfiguration Knob"));
		MidiController* controller = bindKnob(&knob, 11, 60);
		QVERIFY(controller != nullptr);
		const QString name = knob.fullDisplayName();
		const int recordsBefore = transactionCount();

		const ControlResult enabled = run(QStringLiteral("controller.feedback"),
			{{QStringLiteral("control"), name}, {QStringLiteral("enabled"), true}});
		QVERIFY2(enabled.ok, qPrintable(enabled.errorMessage));
		QCOMPARE(transactionCount(), recordsBefore + 1);
		QCOMPARE(newestCommand(), QStringLiteral("controller.feedback"));
		QVERIFY(controller->midiPort().mode() == MidiPort::Mode::Duplex);

		const ControlResult disabled = run(QStringLiteral("controller.feedback"),
			{{QStringLiteral("control"), name}, {QStringLiteral("enabled"), false}});
		QVERIFY2(disabled.ok, qPrintable(disabled.errorMessage));
		QCOMPARE(transactionCount(), recordsBefore + 2);
		QCOMPARE(disabled.result.value(QStringLiteral("mode")).toString(),
			QStringLiteral("not-duplex"));
		QVERIFY(!controller->feedbackEnabled());
		QVERIFY2(controller->midiPort().mode() == MidiPort::Mode::Input,
			"turning feedback off gives back the port mode it borrowed");
	}
};

QTEST_GUILESS_MAIN(ControlControllerNoOpTest)
#include "ControlControllerNoOpTest.moc"
