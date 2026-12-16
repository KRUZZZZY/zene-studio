/*
 * UndoHistoryPanelTest.cpp - Edit > Undo History lists, undoes and redoes through the registry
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

/*! The panel over a real engine: a command-surface edit (track.add) appears in its list, its
 *  summary reads the stack's depth, and its Undo and Redo buttons run control.undo / control.redo -
 *  the track goes and comes back - with the buttons' enabled state following the stack. */

#include <QtTest>

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QSize>
#include <QSpinBox>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "ScriptEngine.h"
#include "Song.h"
#include "UndoHistoryPanel.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QPushButton* buttonFor(UndoHistoryPanel& panel, const char* command)
{
	for (QPushButton* button : panel.findChildren<QPushButton*>())
	{
		if (button->property("controlCommand").toString() == QLatin1String(command)) { return button; }
	}
	return nullptr;
}

//! The panel's rows, newest first.
QStringList rowTexts(UndoHistoryPanel& panel)
{
	QStringList texts;
	QListWidget* list = panel.findChild<QListWidget*>();
	if (list == nullptr) { return texts; }
	for (int i = 0; i < list->count(); ++i) { texts.append(list->item(i)->text()); }
	return texts;
}

//! The text of every label the panel shows a person (the summary, the note under the list, the row captions).
QStringList labelTexts(UndoHistoryPanel& panel)
{
	QStringList texts;
	for (const QLabel* label : panel.findChildren<QLabel*>()) { texts.append(label->text()); }
	return texts;
}

//! The first row (newest first) that names a journal step, or -1: a process record names none (step 0).
int firstRowNamingAStep(const QListWidget& list)
{
	for (int i = 0; i < list.count(); ++i)
	{
		if (list.item(i)->data(Qt::UserRole).toLongLong() != 0) { return i; }
	}
	return -1;
}

//! The product's own window.screenshot of the panel now up (window=active, served by ControlCommandsShell);
//! the offscreen platform keeps no active-window bookkeeping of its own, so when it names another window the
//! panel's own grab() renders it. @a path is absolute - the caller builds it from QDir::current(), never a
//! POSIX literal, so the test stays portable.
bool capturePanel(QWidget* panel, const QString& path)
{
	panel->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == panel)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(),
			taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == panel->size())
		{
			qInfo() << "captured the panel with window.screenshot window=active:" << path;
			return true;
		}
	}
	qInfo() << "captured the panel with its own grab() (no active window on this platform):" << path;
	return panel->grab().save(path, "PNG");
}

} // namespace

class UndoHistoryPanelTest : public QObject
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

	void thePanelListsUndoesAndRedoes()
	{
		const int tracksBefore = static_cast<int>(Engine::getSong()->tracks().size());
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("sample")}}).ok);

		UndoHistoryPanel panel;
		QVERIFY(panel.rowCount() >= 1);
		QVERIFY2(panel.summary().contains(QStringLiteral("to undo")), qPrintable(panel.summary()));
		QPushButton* undo = buttonFor(panel, "control.undo");
		QPushButton* redo = buttonFor(panel, "control.redo");
		QVERIFY(undo != nullptr && redo != nullptr);
		QVERIFY(undo->isEnabled());

		QTest::mouseClick(undo, Qt::LeftButton);
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore);
		QVERIFY(redo->isEnabled());

		QTest::mouseClick(redo, Qt::LeftButton);
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore + 1);
	}

	//! T04: a row names the edit the way the palette and the command forms name it, never the
	//! command id it was recorded under. The sweep read 'script.set_memory_budget' and
	//! 'clock.slave_set' straight out of the rows; the id stays in the row's tooltip.
	void theRowsNameTheActionInsteadOfItsCommandId()
	{
		ScriptEngine* script = ScriptEngine::instance();
		const quint64 budgetBefore = script->memoryBudget();
		// A budget change is one recorded step whose command id is snake_case - the row the sweep saw.
		QVERIFY2(ControlRegistry::instance()->invoke(QStringLiteral("script.set_memory_budget"),
			{{QStringLiteral("bytes"), static_cast<qint64>(ScriptEngine::MinMemoryBudgetBytes)}}).ok,
			"script.set_memory_budget refused the smallest budget it declares");

		UndoHistoryPanel panel;
		const QStringList texts = rowTexts(panel);
		QVERIFY2(!texts.isEmpty(), "the budget change left no row in the list");
		const auto shown = texts.join(QStringLiteral(" | "));
		int budgetRow = -1;
		for (int i = 0; i < texts.size(); ++i)
		{
			if (texts.at(i).contains(QStringLiteral("Set Memory Budget"))) { budgetRow = i; }
		}
		QVERIFY2(budgetRow >= 0, qPrintable(shown));  // the readable name of script.set_memory_budget
		for (const QString& text : texts)
		{
			QVERIFY2(!text.contains(QLatin1Char('_')), qPrintable(shown));  // no snake_case key
			QVERIFY2(!text.contains(QLatin1Char('.')), qPrintable(shown));  // no group.verb id
		}
		// Nothing is lost: the command the row was recorded under is the row's tooltip, so the panel
		// still says which command a person would script.
		QListWidget* list = panel.findChild<QListWidget*>();
		QVERIFY(list != nullptr);
		QVERIFY2(list->item(budgetRow)->toolTip().contains(QStringLiteral("script.set_memory_budget")),
			qPrintable(list->item(budgetRow)->toolTip()));
		script->setMemoryBudget(budgetBefore);
	}

	//! T04 (gui-1202-menu-window-undo-history): the note under the list is help a musician reads, and it
	//! ended by naming the command key the Undo to Here button runs - "control.history_jump" - in
	//! parentheses right after naming the button. The sweep read the raw id off the panel
	//! (050/m0-train-61, screenshot 6). The note speaks of the button, as the manual does
	//! (data/manual/index.html), and the id stays where it belongs: a row's tooltip.
	void theHelpNoteSpeaksOfTheButtonAndNotItsCommandId()
	{
		UndoHistoryPanel panel;
		const QStringList texts = labelTexts(panel);
		const QString shown = texts.join(QStringLiteral(" | "));
		// A command id is "group.verb" in lower snake_case: a person's text carries none. A formatted
		// number such as "0.0 KB" does not match, because a digit is not a word character.
		const QRegularExpression idLike(QStringLiteral("\\b[a-z_]+\\.[a-z_]+\\b"));
		for (const QString& text : texts) { QVERIFY2(!text.contains(idLike), qPrintable(shown)); }
		QVERIFY2(!texts.filter(QStringLiteral("Undo to Here")).isEmpty(), qPrintable(shown));  // still named
	}

	//! The list holds command steps only, but a direct editor edit is a journal step with no row.
	//! Jumping to a row must count JOURNAL steps, or it stops one short of the row it names.
	void aJumpToARowCoversTheUnlistedEditorStepsAfterIt()
	{
		const int tracksBefore = static_cast<int>(Engine::getSong()->tracks().size());
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const int depthBefore = journal->undoDepth();
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		// A step with no transaction record: what an editor edit leaves behind.
		journal->addJournalAction([] {}, [] {});
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("sample")}}).ok);

		QCOMPARE(journal->undoDepth(), depthBefore + 3);  // two command steps and one editor step

		UndoHistoryPanel panel;
		QListWidget* list = panel.findChild<QListWidget*>();
		QVERIFY(list != nullptr);
		QPushButton* back = buttonFor(panel, "control.history_jump");
		QVERIFY(back != nullptr);

		// The older command row: undoing it takes all three steps with it.
		list->setCurrentRow(1);
		QVERIFY(back->isEnabled());
		QTest::mouseClick(back, Qt::LeftButton);
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore);
	}

	//! A redo issues a fresh journal serial, so the retained steps have a gap in their serials. A jump to
	//! an older row must still undo exactly the retained steps from that row up, not one step more.
	void aJumpAfterARedoCountsRetainedStepsNotSerialGaps()
	{
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const int tracksBefore = static_cast<int>(Engine::getSong()->tracks().size());
		const int depthBefore = journal->undoDepth();
		const auto addTrack = [] {
			return ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
				{{QStringLiteral("type"), QStringLiteral("sample")}}).ok;
		};
		// A step below the rows under test, which a too-long jump would also undo.
		QVERIFY(addTrack());
		QVERIFY(addTrack());                                              // the row being jumped to
		journal->addJournalAction([] {}, [] {});                          // an editor step, no row
		QVERIFY(addTrack());
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo"), {}).ok);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.redo"), {}).ok);
		QCOMPARE(journal->undoDepth(), depthBefore + 4);

		UndoHistoryPanel panel;
		QListWidget* list = panel.findChild<QListWidget*>();
		QVERIFY(list != nullptr);
		QPushButton* back = buttonFor(panel, "control.history_jump");
		QVERIFY(back != nullptr);

		// Rows, newest first: the redone track, the track under test, then the step below it.
		list->setCurrentRow(1);
		QTest::mouseClick(back, Qt::LeftButton);
		QCOMPARE(journal->undoDepth(), depthBefore + 1);     // only the step below the row is left
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore + 1);
	}

	//! A new edit after an undo starts a new branch: the redone-away step is gone, and the retained steps
	//! around it have a serial gap. A jump to an older row counts the retained steps only.
	void aJumpAfterABranchEditCountsRetainedSteps()
	{
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const int tracksBefore = static_cast<int>(Engine::getSong()->tracks().size());
		const int depthBefore = journal->undoDepth();
		const auto addTrack = [] {
			return ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
				{{QStringLiteral("type"), QStringLiteral("sample")}}).ok;
		};
		QVERIFY(addTrack());                                              // a step below the row
		QVERIFY(addTrack());                                              // the row being jumped to
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo"), {}).ok);
		QVERIFY(addTrack());                                              // a branch: the undone step is gone
		QCOMPARE(journal->undoDepth(), depthBefore + 2);

		UndoHistoryPanel panel;
		QListWidget* list = panel.findChild<QListWidget*>();
		QVERIFY(list != nullptr);
		QPushButton* back = buttonFor(panel, "control.history_jump");
		QVERIFY(back != nullptr);

		// The list has three rows, newest first: the branch edit (serial 3), the undone edit it replaced
		// (serial 2, still listed, redo-able), and the step below (serial 1). Row 1 is the undone one.
		// Its jump walks back over the one retained step at or above serial 2 (the branch edit): one
		// undo, so depthBefore + 1 and the step below stays. A serial difference would give 3 - 2 + 1 = 2
		// undos, which takes the step below too: that is the defect this test catches.
		list->setCurrentRow(1);
		QTest::mouseClick(back, Qt::LeftButton);
		QCOMPARE(journal->undoDepth(), depthBefore + 1);
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore + 1);
	}

	//! A coalesced run keeps the survivor step's serial and discards the merged
	//! calls' serials, so the retained steps around it have a serial gap
	//! (cluster review-dc59c5200: the review asked for real redo/coalescing
	//! regression; redo and branch are covered above, this drives coalescing
	//! through the panel). A jump to the coalesced row must undo exactly the
	//! retained steps from that row up, not the serial difference -- which
	//! would take the step below the run as well.
	void aJumpToACoalescedRowCountsRetainedStepsNotSerialGaps()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(registry != nullptr && journal != nullptr);
		const auto invoke = [registry](const QString& id, const QJsonObject& args = {}) {
			return registry->invoke(id, args);
		};
		const auto addTrack = [&invoke] {
			return invoke(QStringLiteral("track.add"),
				{{QStringLiteral("type"), QStringLiteral("sample")}}).ok;
		};
		const int tracksBefore = static_cast<int>(Engine::getSong()->tracks().size());
		const int depthBefore = journal->undoDepth();
		const int windowBefore = registry->coalesceWindowMs();

		// A wide window makes the two volume sets one step: the second call's
		// step merges into the first's (survivor serial kept), so the serials
		// around the run gap by one.
		QVERIFY(invoke(QStringLiteral("control.set_undo_coalescing"),
			{{QStringLiteral("window_ms"), 60000}}).ok);
		QVERIFY(addTrack());  // the step below the coalesced row
		QVERIFY(invoke(QStringLiteral("mixer.set_volume"),
			{{QStringLiteral("channel"), QStringLiteral("ch-1")}, {QStringLiteral("volume"), 0.11}}).ok);
		QVERIFY(invoke(QStringLiteral("mixer.set_volume"),
			{{QStringLiteral("channel"), QStringLiteral("ch-1")}, {QStringLiteral("volume"), 0.22}}).ok);
		QVERIFY(addTrack());  // a step above the coalesced run
		QCOMPARE(journal->undoDepth(), depthBefore + 3);  // below, volume run, above
		QVERIFY(invoke(QStringLiteral("control.set_undo_coalescing"),
			{{QStringLiteral("window_ms"), windowBefore}}).ok);

		UndoHistoryPanel panel;
		QListWidget* list = panel.findChild<QListWidget*>();
		QPushButton* back = buttonFor(panel, "control.history_jump");
		QVERIFY(list != nullptr && back != nullptr);
		// Rows newest first: the track above the run, the coalesced volume row
		// ("Set Volume (x2, one step)"), then the track below it.
		QVERIFY2(list->count() >= 3, qPrintable(rowTexts(panel).join(QStringLiteral(" | "))));
		QVERIFY2(list->item(1)->text().contains(QStringLiteral("(x2, one step)")),
			qPrintable(list->item(1)->text()));
		const qlonglong coalescedSerial = list->item(1)->data(Qt::UserRole).toLongLong();
		const qlonglong topSerial = static_cast<qlonglong>(journal->topStepSerial());
		// The gap is real: the serial difference to the top overstates the
		// retained steps from the coalesced row by the merged calls' serials.
		QVERIFY2(topSerial - coalescedSerial + 1 > 2,
			QStringLiteral("serials %1..%2 show no gap").arg(coalescedSerial).arg(topSerial).toLatin1());

		list->setCurrentRow(1);
		QTest::mouseClick(back, Qt::LeftButton);
		QCOMPARE(journal->undoDepth(), depthBefore + 1);  // only the step below the run is left
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore + 1);
		// The resulting state, rendered by the product's own screenshot command.
		QVERIFY2(capturePanel(&panel, QDir::current().filePath(
			QStringLiteral("review-dc59c5200-undo-history-after-coalesced-jump.png"))),
			"the panel could not be captured");
	}

	void theLimitsRowSetsTheCapsAndTheMergeWindow()
	{
		UndoHistoryPanel panel;
		QSpinBox* steps = nullptr;
		QSpinBox* coalesce = nullptr;
		for (QSpinBox* box : panel.findChildren<QSpinBox*>())
		{
			if (box->accessibleName() == QLatin1String("Undo steps kept")) { steps = box; }
			if (box->accessibleName() == QLatin1String("Merge repeated edits within")) { coalesce = box; }
		}
		QVERIFY(steps != nullptr && coalesce != nullptr);
		const auto depth = [] { return ControlRegistry::instance()->invoke(QStringLiteral("control.undo_depth"), QJsonObject{}).result; };
		QCOMPARE(steps->value(), depth().value(QStringLiteral("cap_steps")).toInt());
		const int oldSteps = steps->value();
		const int oldWindow = coalesce->value();

		steps->setValue(77);
		QCOMPARE(depth().value(QStringLiteral("cap_steps")).toInt(), 77);
		coalesce->setValue(0);
		QCOMPARE(depth().value(QStringLiteral("coalescing")).toObject().value(QStringLiteral("window_ms")).toInt(), 0);

		steps->setValue(oldSteps);
		coalesce->setValue(oldWindow);
		QCOMPARE(depth().value(QStringLiteral("cap_steps")).toInt(), oldSteps);
	}

	//! WF-033: the "Save with project" box chooses the PROJECT's own setting through
	//! project.set_undo_history (the global default box writes the user's config, so it is not
	//! driven here - this test runs on the real config file).
	void theSaveWithProjectBoxSetsTheProjectsChoice()
	{
		UndoHistoryPanel panel;
		QComboBox* persist = nullptr;
		for (QComboBox* box : panel.findChildren<QComboBox*>())
		{
			if (box->property("controlCommand").toString() == QLatin1String("project.set_undo_history")) { persist = box; }
		}
		QVERIFY(persist != nullptr);
		const auto setting = [] {
			return ControlRegistry::instance()->invoke(QStringLiteral("project.undo_history"), QJsonObject{})
				.result.value(QStringLiteral("setting")).toString();
		};
		QCOMPARE(persist->currentData().toString(), setting());
		persist->setCurrentIndex(persist->findData(QStringLiteral("on")));
		QCOMPARE(setting(), QStringLiteral("on"));
		persist->setCurrentIndex(persist->findData(QStringLiteral("default")));
		QCOMPARE(setting(), QStringLiteral("default"));
	}

	//! gui-1202: a project edit BEHIND a Set Memory Budget record. The budget row is newer and its inverse is a
	//! command that records itself, so a walk of control.undo calls spent its one step on the budget and never
	//! reached the track - the panel's Undo to Here reported a completed undo and the song did not change
	//! (the sweep's "did not visibly revert the project", measured as track count 4 where 3 was expected).
	//! The row is a record index now, so the jump passes the budget and lands on the track.
	void aJumpReachesTheProjectEditBehindAProcessRecord()
	{
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		ScriptEngine* script = ScriptEngine::instance();
		ControlRegistry* registry = ControlRegistry::instance();
		const quint64 budgetBefore = script->memoryBudget();
		const quint64 other = budgetBefore == ScriptEngine::MinMemoryBudgetBytes
			? ScriptEngine::MaxMemoryBudgetBytes : ScriptEngine::MinMemoryBudgetBytes;
		const int tracksBefore = static_cast<int>(Engine::getSong()->tracks().size());
		const int depthBefore = journal->undoDepth();

		QVERIFY(registry->invoke(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		QVERIFY2(registry->invoke(QStringLiteral("script.set_memory_budget"),
			{{QStringLiteral("bytes"), static_cast<qint64>(other)}}).ok,
			"script.set_memory_budget refused a budget between its own bounds");
		QCOMPARE(journal->undoDepth(), depthBefore + 1);
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore + 1);

		UndoHistoryPanel panel;
		QListWidget* list = panel.findChild<QListWidget*>();
		QPushButton* back = buttonFor(panel, "control.history_jump");
		QVERIFY(list != nullptr && back != nullptr);
		// Newest first: the budget row is 0, the track row is the first row that names a journal step.
		const int trackRow = firstRowNamingAStep(*list);
		const QString shown = rowTexts(panel).join(QStringLiteral(" | "));
		QVERIFY2(trackRow > 0, qPrintable(shown));

		list->setCurrentRow(trackRow);
		QTest::mouseClick(back, Qt::LeftButton);

		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore);  // the edit is undone
		QCOMPARE(journal->undoDepth(), depthBefore);
		QCOMPARE(script->memoryBudget(), budgetBefore);                                // and the cap above it is back
		// The state the click left, rendered by the product's own screenshot command (proof for the report).
		QVERIFY2(capturePanel(&panel, QDir::current().filePath(
			QStringLiteral("gui-1202-undo-history-after-jump.png"))), "the panel could not be captured");
		script->setMemoryBudget(budgetBefore);
	}

	//! The row the sweep itself clicked: Undo to Here on the process record restores the cap and must leave
	//! the project edits BELOW it alone - it may not walk on into older steps.
	void aJumpOnAProcessRecordLeavesTheOlderProjectEditAlone()
	{
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		ScriptEngine* script = ScriptEngine::instance();
		ControlRegistry* registry = ControlRegistry::instance();
		const quint64 budgetBefore = script->memoryBudget();
		const quint64 other = budgetBefore == ScriptEngine::MinMemoryBudgetBytes
			? ScriptEngine::MaxMemoryBudgetBytes : ScriptEngine::MinMemoryBudgetBytes;
		const int tracksBefore = static_cast<int>(Engine::getSong()->tracks().size());
		const int depthBefore = journal->undoDepth();

		QVERIFY(registry->invoke(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		QVERIFY(registry->invoke(QStringLiteral("script.set_memory_budget"),
			{{QStringLiteral("bytes"), static_cast<qint64>(other)}}).ok);

		UndoHistoryPanel panel;
		QListWidget* list = panel.findChild<QListWidget*>();
		QPushButton* back = buttonFor(panel, "control.history_jump");
		QVERIFY(list != nullptr && back != nullptr);
		QVERIFY2(list->count() > 0 && list->item(0)->data(Qt::UserRole).toLongLong() == 0,
			"the newest row is not the process record");

		list->setCurrentRow(0);
		QTest::mouseClick(back, Qt::LeftButton);

		QCOMPARE(script->memoryBudget(), budgetBefore);                                  // the cap is restored
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore + 1); // the track stays
		QCOMPARE(journal->undoDepth(), depthBefore + 1);
		script->setMemoryBudget(budgetBefore);
	}
};

QTEST_MAIN(UndoHistoryPanelTest)
#include "UndoHistoryPanelTest.moc"
