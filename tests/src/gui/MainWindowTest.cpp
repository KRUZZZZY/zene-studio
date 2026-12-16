/*
 * MainWindowTest.cpp - the shell window's own startup and floating-window behaviour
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
/*! The two things MainWindow::finalize() and toggleWindow() decide for themselves, over the REAL
 *  application: a floating editor is hidden as a whole window (its QMdiSubWindow frame goes with
 *  it, not just the widget inside), and an unattended first run does not record the first-run setup
 *  as done - the dialog was skipped, so the next interactive launch still has to ask. */

#include <QtTest>

#include <limits>

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScopeGuard>
#include <QTabBar>
#include <QTabBar>
#include <QToolButton>
#include <QWidget>

#include "../core/ChordTestSupport.h"
#include "ChordProgressionPanel.h"
#include "ConfigManager.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ShellSelection.h"
#include "ControllerRackView.h"
#include "Editor.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InspectorPanel.h"
#include "MainWindow.h"
#include "NoteCanvas.h"
#include "NoteEditor.h"
#include "ProjectJournal.h"
#include "SetupDialog.h"
#include "Shell.h"
#include "ShellRegionTabs.h"
#include "Song.h"
#include "UndoHistoryPanel.h"
#include "../../../src/gui/ValueAnnouncementState.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! gui-1030: a real left click on the bottom region's tab for `id`, in the live window, from a fresh Arrange view
//! with the Note Editor open below - the state the GUI sweep clicked from.
void clickBottomTab(const QString& id, const QString& expectedPanel)
{
	Shell* shell = getGUI()->mainWindow()->shell();
	shell->setView(ShellView::Arrange);
	if (!shell->model().isVisible(QStringLiteral("detail")))
	{
		QVERIFY(run(QStringLiteral("window.toggle"), {{QStringLiteral("editor"), QStringLiteral("detail")}}).ok);
	}
	ShellRegionTabs* tabs = shell->regionTabs(ShellRegion::Bottom);
	QVERIFY(tabs != nullptr);
	QTRY_VERIFY(tabs->isVisible());
	QCOMPARE(tabs->currentId(), QStringLiteral("detail"));
	const int index = static_cast<int>(tabs->tabIds().indexOf(id));
	QVERIFY(index >= 0);
	QTabBar* bar = tabs->bar();
	QVERIFY(bar->isVisible());
	const QRect rect = bar->tabRect(index);
	QVERIFY(bar->rect().contains(rect.center()));
	QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, rect.center());
	QCOMPARE(shell->model().openIn(ShellRegion::Bottom), expectedPanel);
	QVERIFY(shell->model().isVisible(expectedPanel));
	QCOMPARE(tabs->currentId(), expectedPanel);
	QVERIFY(!shell->model().isVisible(QStringLiteral("detail")));
}

//! The review record of the steps the test drives: the action the decision returned and the pending flag it left,
//! drawn only when ZENE_GUI_PROOF_DIR names a folder (a no-op otherwise, like captureProof), through the product's
//! own window.screenshot of the record window.
void recordAnnouncementDecision(const QStringList& rows)
{
	const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
	if (dir.isEmpty()) { return; }
	QDir().mkpath(dir);
	QStringList text = rows;
	text.append(QStringLiteral("src/gui/ValueAnnouncementState.h - valueChangeAction()"));
	QLabel record(text.join(QLatin1Char('\n')));
	record.setFont(QFont(QStringLiteral("monospace")));
	record.setStyleSheet(QStringLiteral("color: #101010; background: #ffffff;"));
	record.setMargin(16);
	record.show();
	record.activateWindow();
	QVERIFY(QTest::qWaitForWindowExposed(&record));
	QTRY_VERIFY(QApplication::activeWindow() == &record);
	const ControlResult shot = run(QStringLiteral("window.screenshot"),
		{{QStringLiteral("path"), QDir(dir).filePath(QStringLiteral("value-announcement-pending-state.png"))},
			{QStringLiteral("window"), QStringLiteral("active")}});
	QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
}

QString actionName(lmms::a11y::detail::ValueChangeAction action)
{
	using lmms::a11y::detail::ValueChangeAction;
	switch (action)
	{
		case ValueChangeAction::NoChange: return QStringLiteral("NoChange");
		case ValueChangeAction::Defer: return QStringLiteral("Defer");
		default: return QStringLiteral("Announce");
	}
}

} // namespace

class MainWindowTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		getGUI()->mainWindow()->show();
		QCoreApplication::processEvents();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	// The accessible-value decision (cluster new-p14-359): a deferred change, then the settled value that is
	// announced. The flag the decision set itself must be clear when it returns. The record is drawn here, not
	// only in ItemListPanelTest's regression, because this test has the main window window.screenshot draws.
	void theAnnouncementDecisionLeavesNothingPending()
	{
		using a11y::detail::ValueChangeAction;
		using a11y::detail::valueChangeAction;
		bool pending = false;
		QStringList rows{QStringLiteral("step  value  said  settling  action    pending after")};
		const auto decide = [&](const QString& value, const QString& said, bool settling) {
			const ValueChangeAction action = valueChangeAction(value, said, settling, pending);
			rows.append(QStringLiteral("%1     %2      %3     %4        %5  %6").arg(rows.size())
				.arg(value, said, settling ? QStringLiteral("true") : QStringLiteral("false"), actionName(action),
					pending ? QStringLiteral("true") : QStringLiteral("false")));
			return action;
		};
		QCOMPARE(decide(QStringLiteral("B"), QStringLiteral("A"), true), ValueChangeAction::Defer);
		const ValueChangeAction announcement = decide(QStringLiteral("C"), QStringLiteral("A"), false);
		recordAnnouncementDecision(rows);  // before the assertion, so a run without the fix keeps its picture
		QCOMPARE(announcement, ValueChangeAction::Announce);
		QVERIFY2(!pending, "the announcement consumes the deferred change, so nothing stale may stay pending");
	}

	void hidingAFloatingEditorTakesItsWindowFrameWithIt()
	{
		QWidget* rack = getGUI()->getControllerRackView();
		QVERIFY(rack != nullptr);
		QWidget* frame = rack->parentWidget();
		QVERIFY(frame != nullptr);  // the SubWindow the floating editor lives in

		QVERIFY(run(QStringLiteral("window.toggle"), {{QStringLiteral("editor"), QStringLiteral("controller_rack")}}).ok);
		QTRY_VERIFY(rack->isVisible());
		// The floating editor floats out of the workspace: it becomes its own top-level window,
		// and SubWindow::floatOut() hides the workspace frame behind it on purpose.
		QVERIFY(rack->window() == rack);
		QVERIFY(!frame->isVisible());

		QVERIFY(run(QStringLiteral("window.toggle"), {{QStringLiteral("editor"), QStringLiteral("controller_rack")}}).ok);
		// Toggling off must take the whole thing off screen: no title bar and frame left behind
		// holding nothing, which is what the user would otherwise be left looking at.
		QTRY_VERIFY(!rack->isVisible());
		QVERIFY(!frame->isVisible());
	}

	//! A tab of the bottom region goes through window.toggle on the real shell (ShellRegionTabs::toggle): picking
	//! the Mixer tab while the Note Editor is open must leave the Mixer open and its tab the selected one.
	void pickingTheMixerTabOpensTheMixerPanel()
	{
		Shell* shell = getGUI()->mainWindow()->shell();
		shell->setView(ShellView::Arrange);
		ShellRegionTabs* tabs = shell->regionTabs(ShellRegion::Bottom);
		QVERIFY(tabs != nullptr);
		QVERIFY(shell->revealPanel(QStringLiteral("detail")));
		QCOMPARE(tabs->currentId(), QStringLiteral("detail"));
		const int index = static_cast<int>(tabs->tabIds().indexOf(QStringLiteral("mixer")));
		QVERIFY(index >= 0);
		tabs->bar()->setCurrentIndex(index);  // what a click on the tab does
		QVERIFY(shell->model().isVisible(QStringLiteral("mixer")));
		QCOMPARE(shell->model().openIn(ShellRegion::Bottom), QStringLiteral("mixer"));
		QCOMPARE(tabs->currentId(), QStringLiteral("mixer"));
	}

	//! new-p23-148-port: closing the main window with autosave DISABLED must still be accepted and
	//! must still run the session cleanup. closeEvent gated both sessionCleanup() and accept() on
	//! ui/enableautosave, so a clean close in that configuration left the recovery file behind (and
	//! acceptance relied on QCloseEvent's default instead of the handler agreeing). The close is
	//! driven through the widget itself (QWidget::close(), what the title-bar X delivers), with a
	//! recovery file planted at ConfigManager's recovery path, and the window is shown again for the
	//! tests that follow. Seam: MainWindow is WA_DeleteOnClose (MainWindow.cpp:193) and its destructor
	//! destroys the Engine, so this shared fixture would lose its window for every later test; the
	//! test clears that one attribute for the duration of the close and the scope guard restores it -
	//! the close path itself (mayChangeProject, closeEvent, hide-on-accept) runs unmodified.
	void closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile()
	{
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		Engine::getSong()->createNewProject();
		QCoreApplication::sendPostedEvents(nullptr, 0);
		QCoreApplication::processEvents();
		QVERIFY(!Engine::getSong()->isModified());
		window->setSession(MainWindow::SessionState::Normal);
		window->show();
		window->activateWindow();
		QCoreApplication::processEvents();

		const QString recoveryFile = ConfigManager::inst()->recoveryFile();
		QVERIFY(QDir().mkpath(QFileInfo(recoveryFile).absolutePath()));
		{
			QFile recovery(recoveryFile);
			QVERIFY(recovery.open(QIODevice::WriteOnly));
			QCOMPARE(recovery.write(QByteArrayLiteral("recover\n")), qint64(8));
			recovery.close();
		}
		QVERIFY(QFileInfo::exists(recoveryFile));

		const QString oldAutoSave = ConfigManager::inst()->value(
			QStringLiteral("ui"), QStringLiteral("enableautosave"));
		const auto restore = qScopeGuard([&] {
			ConfigManager::inst()->setValue(QStringLiteral("ui"),
				QStringLiteral("enableautosave"), oldAutoSave);
			QFile::remove(recoveryFile);
			window->setSession(MainWindow::SessionState::Normal);
			window->setAttribute(Qt::WA_DeleteOnClose, true);
			window->show();
			window->activateWindow();
			QCoreApplication::processEvents();
		});
		Q_UNUSED(restore);
		ConfigManager::inst()->setValue(QStringLiteral("ui"),
			QStringLiteral("enableautosave"), QStringLiteral("0"));
		window->setAttribute(Qt::WA_DeleteOnClose, false);
		captureScreenShot(QStringLiteral("close-autosave-disabled-1-open"), window);

		QVERIFY2(window->close(), "the main window refused to close with autosave disabled");
		QVERIFY2(!window->isVisible(), "an accepted close left the main window visible");
		QVERIFY2(!QFileInfo::exists(recoveryFile),
			"a clean close with autosave disabled left the recovery file behind");
		QCOMPARE(window->getSession(), MainWindow::SessionState::Normal);
		// Whole-screen pair, not a widget grab: window.screenshot grab()s the
		// widget itself and renders even a hidden window, so it cannot show the
		// closed state. A screen grab can: open window present here, gone in
		// the closed shot. Taken now, before the scope guard re-shows it.
		captureScreenShot(QStringLiteral("close-autosave-disabled-2-closed"));
	}

	//! gui-1201-session-transport-space: Space toggles the transport while the Note Editor's note area holds the
	//! keyboard. The header's Play button starts playback through transport.play and never sets
	//! Editor::lastPlayedEditor(), so the window's Space handler found no editor to play through and did nothing:
	//! playback ran on, the Play button stayed checked, and only the Stop button ended it. Both the song's state
	//! and the button are read back, since the finding names the button too.
	void spaceTogglesTransportWithTheNoteEditorFocused()
	{
		Song* song = Engine::getSong();
		QVERIFY(song != nullptr);
		QVERIFY(run(QStringLiteral("transport.stop")).ok);
		QVERIFY(!song->isPlaying());
		// The sweep's state: playback came from the header's Play button, so no Editor ever played.
		QVERIFY2(Editor::lastPlayedEditor() == nullptr, "an editor has already played in this run: the header's route is not what this drives");

		// The header's Play button, clicked as the sweep clicked it.
		QToolButton* play = headerButton(QStringLiteral("transport.play"));
		QVERIFY2(play != nullptr, "the header has no Play button");
		play->click();
		QTRY_VERIFY2(song->isPlaying(), "the header's Play button did not start playback");
		QTRY_VERIFY2(play->isChecked(), "the header's Play button did not show the running transport");

		// The note area takes the keyboard, as clicking into the Note Editor does.
		MainWindow* window = getGUI()->mainWindow();
		window->activateWindow();
		QVERIFY2(window->shell()->revealPanel(QStringLiteral("detail")), "the Note Editor did not open");
		NoteCanvas* canvas = getGUI()->noteEditor()->canvas();
		QVERIFY2(canvas != nullptr, "the Note Editor has no note area");
		canvas->setFocus(Qt::OtherFocusReason);  // what a click into the note area gives it
		QTRY_COMPARE(QApplication::focusWidget(), static_cast<QWidget*>(canvas));

		QTest::keyClick(canvas, Qt::Key_Space);
		QTRY_VERIFY2(!song->isPlaying(), "Space with the Note Editor focused left playback running");
		QTRY_VERIFY2(!play->isChecked(), "the header's Play button still says the transport is running");
		captureWindowShot(QStringLiteral("space-note-editor-1-stopped"));

		// A second Space starts it again: the key toggles the transport, it does not only stop it.
		QTest::keyClick(canvas, Qt::Key_Space);
		QTRY_VERIFY2(song->isPlaying(), "a second Space with the Note Editor focused did not start playback");
		captureWindowShot(QStringLiteral("space-note-editor-2-playing"));
		QVERIFY(run(QStringLiteral("transport.stop")).ok);
	}

	void anUnattendedFirstRunDoesNotRecordTheSetupAsDone()
	{
		// This run never showed the setup dialog (tests run on the offscreen platform, which
		// isUnattendedRun() reports as having no display), so nothing was configured by the
		// user: the next interactive launch must still be offered the dialog.
		QCOMPARE(ConfigManager::inst()->value(QStringLiteral("app"), QStringLiteral("configured")).toInt(), 0);
	}

	//! Edit > Settings dispatches window.settings, whose contract is a NON-modal dialog. The
	//! constructor used to call show() itself while still application-modal, so the command's
	//! later setModal(false) left the dialog as QApplication's active modal widget: the main
	//! window stopped answering menus and Space while Settings was open, and the first input
	//! after closing it was swallowed. Opening the command must not enter modal state at all.
	void settingsOpensWithoutBecomingTheActiveModalWidget()
	{
		MainWindow* window = getGUI()->mainWindow();
		QPointer<SetupDialog> settings;
		// Close and delete the dialog even if an assertion below fails: it holds project
		// journalling off until it is destroyed, and the undo tests that follow need it back.
		const auto closeSettings = qScopeGuard([&] {
			if (settings)
			{
				settings->close();
				QCoreApplication::processEvents();
				QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			}
			window->activateWindow();
			window->setFocus();
			QCoreApplication::processEvents();
		});
		Q_UNUSED(closeSettings);

		const ControlResult opened = run(QStringLiteral("window.settings"));
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));

		for (QWidget* top : QApplication::topLevelWidgets())
		{
			if (auto* dialog = qobject_cast<SetupDialog*>(top); dialog != nullptr && dialog->isVisible())
			{
				settings = dialog;
			}
		}
		QVERIFY2(settings != nullptr, "window.settings opened no visible Settings dialog");
		QVERIFY(!settings->isModal());
		QVERIFY2(QApplication::activeModalWidget() != settings,
			"Settings is the active modal widget, so the main window cannot answer input");

		// Asking again raises the one dialog instead of opening a second one, and it stays non-modal.
		const ControlResult again = run(QStringLiteral("window.settings"));
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		int visibleSettings = 0;
		for (QWidget* top : QApplication::topLevelWidgets())
		{
			if (qobject_cast<SetupDialog*>(top) != nullptr && top->isVisible()) { ++visibleSettings; }
		}
		QCOMPARE(visibleSettings, 1);
		QVERIFY(QApplication::activeModalWidget() != settings);

		settings->close();
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(settings == nullptr, "the closed Settings dialog was not delete-on-close");
		QVERIFY(QApplication::activeModalWidget() == nullptr);
		QVERIFY(Engine::projectJournal()->isJournalling());
	}

	void redoShortcutWorksAfterUndoWhileTheEditMenuIsClosed()
	{
		// Edit > Redo is refreshed only when the Edit menu opens, and a disabled QAction does not
		// fire its shortcut. Undoing a step therefore has to refresh Redo, or Ctrl+Shift+Z stays
		// dead until the menu is opened again.
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		journal->clearJournal();
		QAction* undoAction = editAction(QStringLiteral("control.undo"));
		QAction* redoAction = editAction(QStringLiteral("control.redo"));
		QVERIFY(undoAction != nullptr);
		QVERIFY(redoAction != nullptr);

		int undone = 0;
		int redone = 0;
		journal->addJournalAction([&undone]() { ++undone; }, [&redone]() { ++redone; });
		openEditMenu(undoAction);
		QVERIFY(undoAction->isEnabled());
		QVERIFY(!redoAction->isEnabled());  // nothing to redo yet, so the menu greys it out

		pressShortcut(undoAction);
		QCOMPARE(undone, 1);
		QVERIFY(redoAction->isEnabled());

		pressShortcut(redoAction);
		QCOMPARE(redone, 1);
	}

	void undoShortcutWorksForAnEditMadeWhileTheEditMenuIsClosed()
	{
		// The mirror of the Redo case: the menu was last opened with nothing to undo, so Undo was
		// greyed out. An edit that arrives afterwards must make Undo available without the menu
		// being reopened.
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		journal->clearJournal();
		QAction* undoAction = editAction(QStringLiteral("control.undo"));
		QVERIFY(undoAction != nullptr);

		openEditMenu(undoAction);
		QVERIFY(!undoAction->isEnabled());

		int undone = 0;
		journal->addJournalAction([&undone]() { ++undone; }, []() {});
		QVERIFY(undoAction->isEnabled());

		pressShortcut(undoAction);
		QCOMPARE(undone, 1);
	}

	//! Edit > Undo History on a FRESH project: starting one from the bundled default template must
	//! leave nothing to undo. Song::loadProject turns journalling off for the whole load, but
	//! clearProject() turned it back on halfway through, so the keymap state the load then restores
	//! reached the GUI's MicrotunerConfig, whose form refresh journalled the keymap models - one
	//! phantom step in a document the user never edited. This drives the startup path
	//! (createNewProject) and then the same command Edit > Undo History dispatches, over the real
	//! shell the sweep clicked.
	void aFreshProjectOpensWithAnEmptyUndoHistory()
	{
		// The startup path (main.cpp): start a new project directly, not as a command - a
		// project.new command deliberately records its own irreversible transaction row.
		Engine::getSong()->createNewProject();

		// The panel reads both of these on show: the stack `control.undo_depth` reports (the
		// "N step(s) to undo" line) and the recorded commands the list shows.
		const QJsonObject depth = run(QStringLiteral("control.undo_depth")).result;
		QCOMPARE(depth.value(QStringLiteral("depth")).toInt(), 0);
		QVERIFY(!depth.value(QStringLiteral("can_undo")).toBool());
		const ControlResult opened = run(QStringLiteral("window.undo_history"));
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QCOMPARE(opened.result.value(QStringLiteral("rows")).toInt(), 0);

		// ...and the window the menu opens says so: "0 step(s) to undo".
		UndoHistoryPanel* panel = nullptr;
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			if (auto* dialog = qobject_cast<QDialog*>(widget);
				dialog != nullptr && dialog->windowTitle() == QStringLiteral("Undo History"))
			{
				panel = dynamic_cast<UndoHistoryPanel*>(dialog);
			}
		}
		QVERIFY(panel != nullptr);
		QVERIFY2(panel->summary().contains(QStringLiteral("0 step(s) to undo")), qPrintable(panel->summary()));
		QCOMPARE(panel->rowCount(), 0);
		QCOMPARE(Engine::projectJournal()->undoDepth(), 0);
		panel->close();
	}

	void aStepUnwoundThroughTheJournalRefreshesRedo()
	{
		// control.undo and control.redo unwind the journal directly, not through the menu slots,
		// so the Edit menu's Redo must follow the stack whichever path moved it.
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		journal->clearJournal();
		QAction* redoAction = editAction(QStringLiteral("control.redo"));
		QVERIFY(redoAction != nullptr);

		journal->addJournalAction([]() {}, []() {});
		journal->undo();
		QVERIFY(redoAction->isEnabled());
		journal->redo();
		QVERIFY(!redoAction->isEnabled());
	}

	// gui-1030-main-mixer / -devices / -automation / -pattern-editor: each bottom tab, clicked.
	// gui-1030 (all four): the sweep clicked these tabs right after popping the Inspector out. The floated Inspector
	// then sits over the left of the window and the freed column moves the tab strip left under it, so those clicks
	// landed on the floating window, not on a tab. The tabs themselves answer a click (the four tests below).
	void aFloatedInspectorCoversTheFirstBottomTabsInTheLiveWindow()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->resize(1600, 1000);
		Shell* shell = window->shell();
		shell->setView(ShellView::Arrange);
		QVERIFY(shell->detachPanel(QStringLiteral("inspector")));
		QWidget* floating = shell->floatingWindow(QStringLiteral("inspector"));
		QVERIFY(floating != nullptr);
		ShellRegionTabs* tabs = shell->regionTabs(ShellRegion::Bottom);
		QTRY_VERIFY(tabs->bar()->isVisible());
		QTRY_VERIFY(floating->isVisible());
		const auto covered = [&] {
			int count = 0;
			for (const QString& id : {QStringLiteral("mixer"), QStringLiteral("devices"), QStringLiteral("automation"),
					 QStringLiteral("pattern")})
			{
				const int index = static_cast<int>(tabs->tabIds().indexOf(id));
				const QPoint centre = tabs->bar()->mapToGlobal(tabs->bar()->tabRect(index).center());
				count += index >= 0 && floating->frameGeometry().contains(centre) ? 1 : 0;
			}
			return count;
		};
		QTRY_COMPARE(covered(), 4);  // every one of the four sits under the floated Inspector window
		QVERIFY(shell->attachPanel(QStringLiteral("inspector")));
		QTRY_VERIFY(shell->floatingWindow(QStringLiteral("inspector")) == nullptr);
	}

	//! gui-1129: a progression written from Edit > Progression is one journal step, and the Undo shortcut
	//! must reach it while the panel (its own top-level window) is the active window - whichever of its
	//! controls holds the keyboard focus.
	void ctrlZUndoesAProgressionWrittenFromItsPanel()
	{
		const QString clip = chordtest::makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(chordtest::addNote(clip, 40, 0, 60));
		const QVector<chordtest::NoteAt> before = chordtest::notesOf(clip);
		selectClip(clip);
		const auto deselect = qScopeGuard([] { ShellSelection::instance()->setClip(nullptr); });
		Q_UNUSED(deselect);

		ChordProgressionPanel* panel = openProgressionPanel();
		QVERIFY(panel != nullptr);
		const auto closePanel = qScopeGuard([&] { panel->close(); QCoreApplication::processEvents(); });
		Q_UNUSED(closePanel);
		for (const char* focusName : {"progressionWrite", "progressionOctave", "progressionTable"})
		{
			writeProgressionFrom(panel);
			QCOMPARE(chordtest::notesOf(clip).size(), 12);
			captureProof(QStringLiteral("%1-1-written").arg(QLatin1String(focusName)), clip);
			focusPanelControl(panel, focusName);
			// The key goes to the focused control, as a real key press does: its ShortcutOverride is asked there.
			pressShortcut(editAction(QStringLiteral("control.undo")), QApplication::focusWidget());
			QVERIFY2((chordtest::notesOf(clip) == before), focusName);
			captureProof(QStringLiteral("%1-2-undone").arg(QLatin1String(focusName)), clip);
		}
	}

	void clickingTheMixerTabOpensTheMixer() { clickBottomTab(QStringLiteral("mixer"), QStringLiteral("mixer")); }
	void clickingTheDevicesTabOpensTheDevices() { clickBottomTab(QStringLiteral("devices"), QStringLiteral("devices")); }
	void clickingTheAutomationTabOpensTheAutomation() { clickBottomTab(QStringLiteral("automation"), QStringLiteral("automation")); }
	void clickingThePatternEditorTabOpensThePatternEditor() { clickBottomTab(QStringLiteral("pattern"), QStringLiteral("pattern")); }

	//! new-p16-102-port: the configured saveinterval is minutes in a text config, read as int
	//! and multiplied by 60*1000 in the autoSaveTimerReset() default argument. Past 35791
	//! minutes that product overflows int and wraps (negative, or a small positive) before the
	//! short-time guard ever sees it, so a huge configured interval arms the timer at the
	//! wrong period instead of the default. Clamping to the largest interval QTimer holds
	//! keeps a large-but-legitimate interval (and every ordinary one) exactly as configured.
	//! The timer's interval() is the observable seam; no waiting is involved.
	void autoSaveTimerResetClampsALargeConfiguredInterval()
	{
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		const auto restoreConfig = qScopeGuard([] {
			ConfigManager::inst()->deleteValue(QStringLiteral("ui"), QStringLiteral("saveinterval"));
			windowTimerRestore();
		});
		Q_UNUSED(restoreConfig);

		const int maxExactMinutes = std::numeric_limits<int>::max() / (60 * 1000);
		QCOMPARE(maxExactMinutes, 35791);

		const auto intervalForMinutes = [window](const QString& minutes) {
			ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("saveinterval"), minutes);
			window->autoSaveTimerReset();
			return window->getAutoSaveTimerInterval();
		};
		const auto expectIntervalForMinutes = [&intervalForMinutes](const QString& minutes, int expected) {
			QCOMPARE(intervalForMinutes(minutes), expected);
		};

		// Normal path: an ordinary configured interval is honoured exactly.
		expectIntervalForMinutes(QStringLiteral("5"), 5 * 60 * 1000);
		// Boundary: the largest minutes value whose millisecond product fits int.
		expectIntervalForMinutes(QStringLiteral("35791"), 35791 * 60 * 1000);
		// Overflow: one past the boundary used to wrap negative and fall to the default.
		expectIntervalForMinutes(QStringLiteral("35792"), std::numeric_limits<int>::max());
		// Large value: still positive after wrapping, but nowhere near the configured period.
		expectIntervalForMinutes(QStringLiteral("100000"), std::numeric_limits<int>::max());
		// Extreme value: wraps to -60000 in int arithmetic.
		expectIntervalForMinutes(QStringLiteral("2000000000"), std::numeric_limits<int>::max());
	}

	//! A missing or out-of-range saveinterval keeps its existing fallback to the default, and
	//! an explicit millisecond argument is untouched by the minutes clamp.
	void autoSaveTimerResetKeepsFallbacksAndExplicitIntervals()
	{
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		const auto restoreConfig = qScopeGuard([] {
			ConfigManager::inst()->deleteValue(QStringLiteral("ui"), QStringLiteral("saveinterval"));
			windowTimerRestore();
		});
		Q_UNUSED(restoreConfig);

		ConfigManager::inst()->deleteValue(QStringLiteral("ui"), QStringLiteral("saveinterval"));
		window->autoSaveTimerReset();
		QCOMPARE(window->getAutoSaveTimerInterval(), MainWindow::DEFAULT_AUTO_SAVE_INTERVAL);

		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("saveinterval"), QStringLiteral("0"));
		window->autoSaveTimerReset();
		QCOMPARE(window->getAutoSaveTimerInterval(), MainWindow::DEFAULT_AUTO_SAVE_INTERVAL);

		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("saveinterval"), QStringLiteral("-5"));
		window->autoSaveTimerReset();
		QCOMPARE(window->getAutoSaveTimerInterval(), MainWindow::DEFAULT_AUTO_SAVE_INTERVAL);

		// Explicit milliseconds below the short-time floor still fall back, as before.
		window->autoSaveTimerReset(5000);
		QCOMPARE(window->getAutoSaveTimerInterval(), MainWindow::DEFAULT_AUTO_SAVE_INTERVAL);

		// Explicit milliseconds at the clamp are honoured exactly.
		window->autoSaveTimerReset(std::numeric_limits<int>::max());
		QCOMPARE(window->getAutoSaveTimerInterval(), std::numeric_limits<int>::max());
	}

private:
	//! The header button that dispatches @a command: the shell declares it on `controlCommand`.
	static QToolButton* headerButton(const QString& command)
	{
		const auto buttons = getGUI()->mainWindow()->findChildren<QToolButton*>();
		for (QToolButton* button : buttons)
		{
			if (button->property("controlCommand").toString() == command) { return button; }
		}
		return nullptr;
	}

	// The Edit menu's undo/redo actions are found by the registry command they declare.
	static QAction* editAction(const QString& command)
	{
		const auto actions = getGUI()->mainWindow()->findChildren<QAction*>(QString(), Qt::FindChildrenRecursively);
		for( QAction* action : actions )
		{
			if( action->data().toString() == command ) { return action; }
		}
		return nullptr;
	}

	// Presses the first key combination the action is bound to on this platform (Ctrl+Y on the offscreen
	// theme, Ctrl+Shift+Z where that is the binding), so the test follows the shortcut the user has.
	static void pressShortcut(QAction* action, QWidget* target = getGUI()->mainWindow())
	{
		QVERIFY(!action->shortcut().isEmpty());
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
		const QKeyCombination combination = action->shortcut()[0];
		const Qt::Key key = combination.key();
		const Qt::KeyboardModifiers modifiers = combination.keyboardModifiers();
#else
		const int combined = action->shortcut()[0];
		const Qt::Key key = static_cast<Qt::Key>(combined & ~Qt::KeyboardModifierMask);
		const Qt::KeyboardModifiers modifiers = static_cast<Qt::KeyboardModifiers>(combined & Qt::KeyboardModifierMask);
#endif
		QTest::keyClick(target, key, modifiers);
	}

	static void selectClip(const QString& clip)
	{
		control::ClipRef ref;
		ControlResult error;
		QVERIFY2(control::resolveClip(clip, &ref, &error), qPrintable(error.errorMessage));
		ShellSelection::instance()->setClip(ref.clip);
	}

	//! The whole screen as the platform shows it, for the review record: only when
	//! ZENE_GUI_PROOF_DIR names a folder (modeled on TakeLanesPanelTest::keepScreenShot
	//! and MixerMeteringTest::writeScreen); otherwise a no-op, so a plain ctest run
	//! is unaffected. A widget grab renders even a hidden window, so only a screen
	//! grab can show a driven close's resulting state (the window gone). When
	//! @a waitFor is given it must be exposed and painted before the grab; the
	//! closed shot passes none, because the window is already hidden.
	static void captureScreenShot(const QString& stage, QWidget* waitFor = nullptr)
	{
		const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
		if (dir.isEmpty()) { return; } // the driver creates the proof folder
		if (waitFor != nullptr) { QVERIFY(QTest::qWaitForWindowExposed(waitFor)); }
		QCoreApplication::processEvents();
		QScreen* screen = QGuiApplication::primaryScreen();
		const QPixmap image = screen != nullptr ? screen->grabWindow(0) : QPixmap();
		QVERIFY(!image.isNull() && image.save(QDir(dir).filePath(stage + QStringLiteral(".png")), "PNG"));
	}

	// The main window as drawn, for the review record: only when ZENE_GUI_PROOF_DIR names a folder, as
	// captureProof() below; otherwise a no-op. The screenshot is the product's own window.screenshot.
	static void captureWindowShot(const QString& stage)
	{
		const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
		if (dir.isEmpty()) { return; }
		QDir().mkpath(dir);
		const ControlResult shot = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), QDir(dir).filePath(stage + QStringLiteral(".png"))}});
		QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
	}

	// Edit > Progression through the command the menu item dispatches; the panel it opened, or null.
	static ChordProgressionPanel* openProgressionPanel()
	{
		const ControlResult opened = run(QStringLiteral("window.progression"));
		if (!opened.ok) { return nullptr; }
		for (QWidget* top : QApplication::topLevelWidgets())
		{
			if (auto* panel = dynamic_cast<ChordProgressionPanel*>(top); panel != nullptr && panel->isVisible())
			{
				panel->activateWindow();
				return panel;
			}
		}
		return nullptr;
	}

	static void writeProgressionFrom(ChordProgressionPanel* panel)
	{
		panel->setScale(QStringLiteral("Major"), 0);
		QVERIFY(panel->selectProgression(QStringLiteral("I-V-vi-IV")));
		auto* write = panel->findChild<QPushButton*>(QStringLiteral("progressionWrite"));
		QVERIFY(write != nullptr);
		write->click();
	}

	// The Inspector's Notes row for the selected MIDI clip, as it is drawn now (empty when it shows none).
	static QString inspectorNotesText()
	{
		auto* inspector = getGUI()->mainWindow()->findChild<InspectorPanel*>();
		if (inspector == nullptr) { return {}; }
		for (QLabel* caption : inspector->findChildren<QLabel*>(QStringLiteral("deviceCaption")))
		{
			auto* grid = caption->text() == QLatin1String("Notes") && caption->parentWidget() != nullptr
				? qobject_cast<QGridLayout*>(caption->parentWidget()->layout()) : nullptr;
			if (grid == nullptr) { continue; }
			int row = 0;
			int column = 0;
			int rowSpan = 0;
			int columnSpan = 0;
			grid->getItemPosition(grid->indexOf(caption), &row, &column, &rowSpan, &columnSpan);
			QLayoutItem* item = grid->itemAtPosition(row, 1);
			if (auto* value = item != nullptr ? qobject_cast<QLabel*>(item->widget()) : nullptr) { return value->text(); }
		}
		return {};
	}

	// Proof capture for the review record: only when ZENE_GUI_PROOF_DIR names a folder; otherwise a no-op. The
	// Inspector follows the model on its own 250 ms poll (InspectorPanel::syncToggles), not on a signal, so the
	// capture first waits for its Notes row to show the clip's real note count, then takes the window as drawn.
	static void captureProof(const QString& stage, const QString& clip)
	{
		const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
		if (dir.isEmpty()) { return; }
		const QString expected = QString::number(chordtest::notesOf(clip).size());
		QTRY_COMPARE(inspectorNotesText(), expected);
		const QString stem = QDir(dir).filePath(QStringLiteral("progression-undo-%1").arg(stage));
		run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), stem + QStringLiteral("-panel.png")}, {QStringLiteral("window"), QStringLiteral("active")}});
		run(QStringLiteral("window.screenshot"), {{QStringLiteral("path"), stem + QStringLiteral("-window.png")}});
	}

	// Gives one of the panel's controls the keyboard focus, in the panel as the active window.
	static void focusPanelControl(ChordProgressionPanel* panel, const char* objectName)
	{
		panel->activateWindow();
		QTRY_VERIFY(QApplication::activeWindow() == panel);
		auto* control = panel->findChild<QWidget*>(QString::fromLatin1(objectName));
		QVERIFY(control != nullptr);
		control->setFocus(Qt::OtherFocusReason);
		QTRY_VERIFY(QApplication::focusWidget() != nullptr && panel->isAncestorOf(QApplication::focusWidget()));
	}

	// Opening the Edit menu is what refreshes its Undo/Redo enablement, so open it the same way.
	static void openEditMenu(QAction* action)
	{
		auto* menu = qobject_cast<QMenu*>(action->parent());
		QVERIFY(menu != nullptr);
		QMetaObject::invokeMethod(menu, "aboutToShow");
	}

	QTemporaryDir m_home;
	// Re-arms the window's timer with the config as the test found it (the real startup default
	// in the test home), so the next test does not inherit a clamped interval.
	static void windowTimerRestore()
	{
		MainWindow* window = getGUI()->mainWindow();
		if (window != nullptr) { window->autoSaveTimerReset(); }
	}
};

QTEST_MAIN(MainWindowTest)
#include "MainWindowTest.moc"