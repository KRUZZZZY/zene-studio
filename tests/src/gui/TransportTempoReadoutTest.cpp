/*
 * TransportTempoReadoutTest.cpp - the header tempo readout follows the tempo map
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

/*! gui-1211: the header's tempo readout. With an ACTIVE tempo map the readout names the
 *  tempo in force AT THE PLAY HEAD (Song::tempoAtTick at the play position - the same
 *  answer transport.tempo_map_get publishes as tempo_at_position), not only the project's
 *  global tempo: a 100 BPM event shows 100 once the play head is past it, with the global
 *  tempo shown beside it in parentheses (the value the field still edits), and the global
 *  value again before the event or once the map is switched off. The field's edits stay
 *  honest past a map event: wheel/drag/keys step the GLOBAL tempo from the value the
 *  field-with-parenthesis shows, double-click typing opens on that global value, and the
 *  typed commit writes it back as one journal step through transport.set_tempo's model.
 *  Without an active map the readout is exactly what it was: the global tempo model,
 *  still editable (drag/scroll/type) as before. Tick arithmetic: DefaultTicksPerBar is
 *  192 (include/TimePos.h:39), so in 4/4 a bar is 768 ticks and bar 2 starts at 192. */

#include <QtTest>

#include <QLineEdit>
#include <QMouseEvent>
#include <QWheelEvent>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "TransportReadouts.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! DefaultTicksPerBar is 192 (include/TimePos.h:39): in 4/4 a bar is 768 ticks, bar 2
//! starts at 192 and bar 5 at 768. The finding's later-bar event is placed at bar 2's
//! first tick (192) and read back past it.
constexpr tick_t kBar2Tick = 192;
constexpr tick_t kPastEventTick = 384;  //! bar 2's second half in 4/4, past the event
constexpr int kGlobalTempo = 128;
constexpr int kMappedTempo = 100;

void addBar2TempoEvent()
{
	const ControlResult added = run(QStringLiteral("transport.tempo_map_add"),
		{{QStringLiteral("tick"), static_cast<qint64>(kBar2Tick)},
			{QStringLiteral("bpm"), kMappedTempo}});
	QVERIFY2(added.ok, qPrintable(added.errorMessage));
}

//! One wheel notch UP over @a field (the gesture the field's tooltip promises).
void wheelUp(ReadoutField* field)
{
	const QPointF where(field->rect().center());
	QWheelEvent up(where, where, QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
		Qt::NoScrollPhase, false);
	QApplication::sendEvent(field, &up);
}

//! A drag UP of three pixels-per-step units (9 px at the tempo field's 3 px/step).
void dragUp(ReadoutField* field)
{
	const QPoint press(field->rect().center());
	QMouseEvent down(QEvent::MouseButtonPress, press, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(field, &down);
	QMouseEvent move(QEvent::MouseMove, press + QPoint(0, -9), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(field, &move);
	QMouseEvent up(QEvent::MouseButtonRelease, press + QPoint(0, -9), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(field, &up);
}

//! The inline editor double-click typing opens (null until the first double-click). The
//! editor is created with new QLineEdit(this) and named through its accessible name, so
//! the field's only QLineEdit child is it.
QLineEdit* typeEditor(ReadoutField* field)
{
	QMouseEvent dblClick(QEvent::MouseButtonDblClick, field->rect().center(), Qt::LeftButton,
		Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(field, &dblClick);
	const QList<QLineEdit*> editors = field->findChildren<QLineEdit*>();
	return editors.isEmpty() ? nullptr : editors.first();
}

//! The play head the readout reads: the current mode's timeline, moved deterministically.
void seekTo(tick_t ticks)
{
	Engine::getSong()->setPlayPos(ticks, Song::PlayMode::Song);
	Engine::getSong()->setPlayPos(ticks, Song::PlayMode::None);
}

} // namespace

class TransportTempoReadoutTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		Engine::projectJournal()->clearJournal();
		ControlRegistry::instance()->clearTransactions();
		Engine::getSong()->tempoModel().setValue(kGlobalTempo);
		seekTo(0);
	}

	//! A wheel step over the tempo field still edits the GLOBAL tempo model (the
	//! pre-tempo-map editing contract), and the readout follows the model change.
	void theTempoFieldStillEditsTheGlobalTempo()
	{
		TransportReadouts readouts;
		ReadoutField* field = readouts.tempo();
		QVERIFY(field != nullptr);
		QCOMPARE(field->valueText(), QStringLiteral("128"));

		wheelUp(field);
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo + 1);
		QCOMPARE(field->valueText(), QStringLiteral("129"));
	}

	//! The finding: an active 100 BPM event at bar 2, play head past it, and the header
	//! must name the mapped tempo - with the global tempo it edits still visible beside
	//! it, because past the event the two differ.
	void theReadoutShowsTheMappedTempoPastTheEvent()
	{
		addBar2TempoEvent();

		TransportReadouts readouts;
		ReadoutField* field = readouts.tempo();
		QVERIFY(field != nullptr);
		// Before the event the global tempo is in force (docs/TEMPO-MAP.md decision 2).
		QCOMPARE(field->valueText(), QStringLiteral("128"));

		seekTo(kPastEventTick);  // inside bar 2's second half, past the event
		readouts.tick();
		QCOMPARE(field->valueText(), QStringLiteral("100 (128)"));
		// The list the finding saw: the event is there, and the engine's own answer at
		// the play head agrees with what the header now shows.
		QCOMPARE(Engine::getSong()->tempoAtTick(kPastEventTick), kMappedTempo);
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo);
	}

	//! Switching the map off hands the readout back to the global tempo alone, even past
	//! the event's tick - the map's own rule (an inactive map answers the global tempo).
	void switchingTheMapOffRestoresTheGlobalTempo()
	{
		addBar2TempoEvent();
		seekTo(kPastEventTick);

		TransportReadouts readouts;
		QCOMPARE(readouts.tempo()->valueText(), QStringLiteral("100 (128)"));

		const ControlResult off = run(QStringLiteral("transport.tempo_map_set_active"),
			{{QStringLiteral("active"), false}});
		QVERIFY2(off.ok, qPrintable(off.errorMessage));
		readouts.tick();
		QCOMPARE(readouts.tempo()->valueText(), QStringLiteral("128"));
	}

	//! Round-2 regression: past an active map event the field shows the mapped tempo,
	//! but a wheel/drag must move the value the field shows as editable - the global
	//! tempo in parentheses - with visible feedback, not a hidden model behind a
	//! mapped number that never changes.
	void wheelPastAMapEventEditsTheShownGlobalTempo()
	{
		addBar2TempoEvent();
		seekTo(kPastEventTick);

		TransportReadouts readouts;
		ReadoutField* field = readouts.tempo();
		QCOMPARE(field->valueText(), QStringLiteral("100 (128)"));
		QVERIFY2(field->toolTip().contains(QStringLiteral("global tempo 128")), qPrintable(field->toolTip()));

		wheelUp(field);
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo + 1);
		readouts.tick();
		QCOMPARE(field->valueText(), QStringLiteral("100 (129)"));
		QVERIFY2(field->toolTip().contains(QStringLiteral("global tempo 129")), qPrintable(field->toolTip()));
	}

	//! Cluster 4546: a wheel step and an arrow-key step are each one honest undo step.
	//! ReadoutField::step() makes no explicit checkpoint and relies on
	//! AutomatableModel::setValue's default (journal=true): it must push the
	//! pre-change value before mutating, so exactly one undoDepth per step, and
	//! control.undo restores the prior tempo. An explicit checkpoint in step()
	//! would double-push and fail the exact +1, as it would if the implicit
	//! journalling were ever turned off.
	void wheelAndArrowStepsAreUndoable()
	{
		TransportReadouts readouts;
		ReadoutField* field = readouts.tempo();
		QVERIFY(field != nullptr);
		const int depthBefore = Engine::projectJournal()->undoDepth();

		wheelUp(field);
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo + 1);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore + 1);

		QTest::keyClick(field, Qt::Key_Up);
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo + 2);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore + 2);

		QVERIFY(Engine::projectJournal()->canUndo());
		Engine::projectJournal()->undo();
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo + 1);
		Engine::projectJournal()->undo();
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo);
	}

	//! The drag twin of the wheel case: three pixels-per-step up moves the shown global
	//! value by three, and the field follows.
	void dragPastAMapEventEditsTheShownGlobalTempo()
	{
		addBar2TempoEvent();
		seekTo(kPastEventTick);

		TransportReadouts readouts;
		ReadoutField* field = readouts.tempo();
		QCOMPARE(field->valueText(), QStringLiteral("100 (128)"));

		dragUp(field);
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo + 3);
		readouts.tick();
		QCOMPARE(field->valueText(), QStringLiteral("100 (131)"));
	}

	//! Typed editing past a map event must open on the value it will change - the global
	//! tempo the parenthesis shows - and commit writes that value back, leaving the map
	//! event itself untouched.
	void typingPastAMapEventEditsTheShownGlobalTempo()
	{
		addBar2TempoEvent();
		seekTo(kPastEventTick);

		TransportReadouts readouts;
		readouts.show();  // commitTyped guards on the editor being visible
		ReadoutField* field = readouts.tempo();
		QCOMPARE(field->valueText(), QStringLiteral("100 (128)"));

		QLineEdit* editor = typeEditor(field);
		QVERIFY(editor != nullptr);
		QCOMPARE(editor->text(), QStringLiteral("128"));  // not the mapped 100

		editor->setText(QStringLiteral("140"));
		emit editor->editingFinished();  // commitTyped: one journal step on the global model
		QCOMPARE(Engine::getSong()->tempoModel().value(), 140);
		QCOMPARE(Engine::getSong()->tempoAtTick(kPastEventTick), kMappedTempo);
		readouts.tick();
		QCOMPARE(field->valueText(), QStringLiteral("100 (140)"));
	}
};

QTEST_MAIN(TransportTempoReadoutTest)
#include "TransportTempoReadoutTest.moc"
