/*
 * TaskIndicatorFocusCaptureTest.cpp - the GUI capture harness for cluster new-p10-407: the Tasks list
 *                                      keeps keyboard focus on the Cancel of the job that had it
 *                                      when a rebuild moves its row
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
 * License along with this program (at your option) any later version.
 */

/*! Cluster new-p10-407. The regression is tests/src/gui/TaskIndicatorTest.cpp
 *  (aRebuildKeepsFocusOnTheFocusedJobsCancel); this harness produces the report's GUI artifact,
 *  because the change is in src/gui. It runs the REAL GuiApplication, clicks the status bar's own
 *  Tasks indicator, focuses one job's Cancel button, begins a newer job (the list is newest first,
 *  so that job takes the row above), and renders the open list through the product's
 *  window.screenshot command (src/gui/ControlCommandsShell.cpp:393-429): the focused row must still
 *  be the first job's, carrying the focus ring, and the newcomer's Cancel must not.
 *  The PNGs go to $QWEN_CAPTURE_DIR, or to the throwaway home when unset:
 *  task-focus-before.png, task-focus-after.png. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QPushButton>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "TaskCenter.h"
#include "TaskIndicator.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

} // namespace

class TaskIndicatorFocusCaptureTest : public QObject
{
	Q_OBJECT

private:
	int m_owner = 0;  //!< its address is the jobs' owner key

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		getGUI()->mainWindow()->show();
		ControlRegistry::setReady(true);
		m_dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_dir.isEmpty()) { m_dir = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_dir), qPrintable(m_dir));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	void cleanup()
	{
		TaskCenter::instance().forget(&m_owner);
		TaskCenter::instance().clearFinished();
	}

	//! The reported interaction in the real interface: the indicator's own click opens the list,
	//! one job's Cancel is focused, a newer job begins above it, and the rebuilt list keeps the
	//! focus on the first job's Cancel (the focus ring on its row, none on the newcomer's).
	void theListsRebuildKeepsFocusOnTheFocusedJobsCancel()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->activateWindow();
		auto* indicator = window->findChild<TaskIndicator*>();
		QVERIFY2(indicator != nullptr, "the shell has no Tasks indicator");

		const TaskToken olderToken = TaskCenter::instance().begin(&m_owner, 1, {QStringLiteral("stem_split"),
			QStringLiteral("Split stems"), [] {}, {}, false});
		const int olderId = TaskCenter::instance().idOf(&m_owner, 1);
		QVERIFY(olderId > 0);

		indicator->click();  // the indicator's own click opens its list (task.show's fallback)
		TaskList* list = indicator->list();
		QVERIFY(list != nullptr && list->isVisible());
		QCOMPARE(list->rowCount(), 1);
		QPushButton* olderBefore = list->cancelButton(0);
		QVERIFY(olderBefore != nullptr);
		// popUpAt already focused this button (hasFocus true, this session's probe); setFocus again
		// so the before-capture's ring does not depend on open-time delivery order.
		olderBefore->setFocus(Qt::OtherFocusReason);
		QCOMPARE(list->focusWidget(), olderBefore);
		QVERIFY2(captureList(list, QStringLiteral("task-focus-before")), "no 'before' capture");

		// A newer job begins: newest first, it takes row 0 and the focused row moves below it.
		bool newerCancelled = false;
		const TaskToken newerToken = TaskCenter::instance().begin(&m_owner, 2, {QStringLiteral("video_audio"),
			QStringLiteral("Extract audio"), [&newerCancelled] { newerCancelled = true; }, {}, false});
		list->refresh();
		QCOMPARE(list->rowCount(), 2);
		QPushButton* olderCancel = list->cancelButton(1);
		QVERIFY(olderCancel != nullptr);
		QVERIFY(olderCancel->accessibleName().contains(QLatin1String("Split stems")));
		// The focus stayed with the job that had it, one row down - asserted synchronously, before any
		// event-loop turn: rebuilding restored it, and nothing in this harness touches it again.
		QCOMPARE(list->focusWidget(), olderCancel);
		// Round 2 (reviewer: round 1's setFocus before the grab invalidated the picture): NO setFocus
		// is called on the button after the rebuild. What remains is only delivery, in the platform's
		// own terms, of the focus the rebuild already set:
		//  - clearRows() defers the OLD generation's deletion, so the old focused Cancel is still
		//    alive and still the application's focus widget (a zombie); flush those deletions first.
		//  - Qt defers a setFocus until its window becomes active, and offscreen a top-level popup's
		//    activateWindow() never delivers it (probed: harness-17; a synthetic focus-in does not
		//    either: harness-18). Delivery in the before-case happened at show() time (popUpAt focused
		//    row 0 before show), so a hide/show cycle of the WINDOW is the delivery trigger: window
		//    visibility only, no focus decision, no setFocus on any button.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(QApplication::focusWidget() == nullptr);
		QCoreApplication::processEvents();
		QCoreApplication::processEvents();
		list->hide();
		QCoreApplication::processEvents();
		list->show();
		QCoreApplication::processEvents();
		QCoreApplication::processEvents();
		// The delivered focus is the rebuild's: same widget, named by its job.
		QVERIFY(olderCancel->hasFocus());
		QCOMPARE(QApplication::focusWidget(), olderCancel);
		qInfo() << "delivered focus:" << QApplication::focusWidget()
			<< "name" << QApplication::focusWidget()->accessibleName();
		QVERIFY2(captureList(list, QStringLiteral("task-focus-after")), "no 'after' capture");
		qInfo() << "at-capture focus:" << list->focusWidget();
		QVERIFY(QFileInfo(m_dir + QStringLiteral("/task-focus-after.png")).size() > 0);
		QVERIFY(!newerCancelled);
		Q_UNUSED(newerToken);
		Q_UNUSED(olderToken);
	}

private:
	//! Renders the open list @a name.png: through the product's own window.screenshot command
	//! (window=active) where the platform names the popup the active window, else - offscreen keeps
	//! no active-window bookkeeping of its own (ChannelPickDialogTest's captureDialog) - through the
	//! list's own grab(). Both render the same widget; which ran is logged.
	bool captureList(TaskList* list, const QString& name)
	{
		const QString path = m_dir + QLatin1Char('/') + name + QStringLiteral(".png");
		qInfo() << "capturing" << name << "with focus on" << list->focusWidget();
		list->activateWindow();
		if (QApplication::activeWindow() == list)
		{
			const ControlResult taken = run(QStringLiteral("window.screenshot"),
				{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
			const QSize shot(taken.result.value(QStringLiteral("width")).toInt(), taken.result.value(QStringLiteral("height")).toInt());
			if (taken.ok && shot == list->size())
			{
				qInfo() << "captured the task list with window.screenshot window=active:" << path;
				return true;
			}
		}
		qInfo() << "captured the task list with its own grab() (no active window on this platform):" << path;
		return list->grab().save(path, "PNG");
	}

	QTemporaryDir m_home;
	QString m_dir;
};

QTEST_MAIN(TaskIndicatorFocusCaptureTest)
#include "TaskIndicatorFocusCaptureTest.moc"
