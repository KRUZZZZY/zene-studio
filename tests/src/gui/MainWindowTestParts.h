/*
 * MainWindowTestParts.h - included by MainWindowTest.cpp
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

// The accessible-value decision (cluster new-p14-359): a deferred change, then the settled value that is
// announced. The flag the decision set itself must be clear when it returns. The record is drawn here, not
// only in ItemListPanelTest's regression, because this test has the main window window.screenshot draws.
void MainWindowTest::theAnnouncementDecisionLeavesNothingPending()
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

void MainWindowTest::hidingAFloatingEditorTakesItsWindowFrameWithIt()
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
void MainWindowTest::pickingTheMixerTabOpensTheMixerPanel()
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
void MainWindowTest::closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile()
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
void MainWindowTest::spaceTogglesTransportWithTheNoteEditorFocused()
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

void MainWindowTest::anUnattendedFirstRunDoesNotRecordTheSetupAsDone()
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
void MainWindowTest::settingsOpensWithoutBecomingTheActiveModalWidget()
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
