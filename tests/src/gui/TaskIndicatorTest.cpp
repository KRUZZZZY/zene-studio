/*
 * TaskIndicatorTest.cpp - the status bar's Tasks indicator and its list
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

/*! 0.5.0 UX decision (theme 24): the indicator counts the running jobs in words ("TASKS 2"), is a keyboard target
 *  of at least the token size, opens a non-modal list with a row per job - Cancel only where the job can stop, wired
 *  to task.cancel - and moves only the progress bars while nothing else changes, so a focused Cancel keeps its focus.
 *  task.show refuses, typed, without a main window. */

#include <QtTest>

#include <QApplication>
#include <QProgressBar>
#include <QPushButton>
#include <QSpacerItem>

#include <cmath>
#include <limits>

#include "ControlRegistry.h"
#include "ControlLayout.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "TaskCenter.h"
#include "TaskIndicator.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The listed task @a id; a default one (id 0) when there is none.
TaskInfo listedTask(int id)
{
	for (const TaskInfo& task : TaskCenter::instance().tasks())
	{
		if (task.id == id) { return task; }
	}
	return TaskInfo{};
}

} // namespace

class TaskIndicatorTest : public QObject
{
	Q_OBJECT

private:
	int m_owner = 0;  //!< its address is the jobs' owner key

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

	void cleanup()
	{
		TaskCenter::instance().forget(&m_owner);
		TaskCenter::instance().clearFinished();
	}

	void theIndicatorCountsRunningJobsInWords()
	{
		TaskIndicator indicator;
		QCOMPARE(indicator.label(), QStringLiteral("TASKS"));
		QCOMPARE(indicator.focusPolicy(), Qt::TabFocus);
		QVERIFY(indicator.sizeHint().height() >= tokens::targetSize());
		QCOMPARE(indicator.accessibleName(), QStringLiteral("Tasks"));
		const TaskToken renderToken = TaskCenter::instance().begin(&m_owner, 1, {QStringLiteral("render"), QStringLiteral("Render a.wav"), {}, {}, false});
		TaskCenter::instance().begin(&m_owner, 2, {QStringLiteral("index"), QStringLiteral("Index"), {}, {}, true});
		QCOMPARE(indicator.label(), QStringLiteral("TASKS 2"));
		QVERIFY(indicator.accessibleDescription().contains(QLatin1Char('2')));
		TaskCenter::instance().finish(renderToken, TaskState::Done);
		QCOMPARE(indicator.label(), QStringLiteral("TASKS 1"));
	}

	void theListShowsARowPerJobWithCancelWhereItCanStop()
	{
		bool stopped = false;
		TaskCenter::instance().begin(&m_owner, 3, {QStringLiteral("stem_split"), QStringLiteral("Split stems"),
			[&stopped] { stopped = true; }, {}, false});
		TaskCenter::instance().begin(&m_owner, 4, {QStringLiteral("mastering"), QStringLiteral("Master the mix"), {}, {}, false});
		QWidget host;
		host.resize(400, 300);
		auto* indicator = new TaskIndicator(&host);
		indicator->move(10, 260);
		host.show();
		QVERIFY(indicator->setListShown(1));
		TaskList* list = indicator->list();
		QCOMPARE(list->rowCount(), 2);
		QVERIFY(list->cancelButton(0) == nullptr);  // newest first: the mastering run, which runs to its end
		QPushButton* cancel = list->cancelButton(1);
		QVERIFY(cancel != nullptr);
		QVERIFY(!cancel->accessibleName().isEmpty());
		cancel->click();  // task.cancel through the registry
		QVERIFY(stopped);
		QVERIFY(!indicator->setListShown(0));
		QVERIFY(!list->isVisible());
	}

	void onlyTheProgressMovesWhileNothingElseChanges()
	{
		double done = 0.2;
		const TaskToken extractToken = TaskCenter::instance().begin(&m_owner, 5, {QStringLiteral("video_audio"),
			QStringLiteral("Extract audio"), [] {}, [&done] { return done; }, false});
		TaskList list;
		list.show();
		list.refresh();
		QPushButton* cancel = list.cancelButton(0);
		QVERIFY(cancel != nullptr);
		auto* bar = list.findChild<QProgressBar*>();
		QVERIFY(bar != nullptr);
		QCOMPARE(bar->value(), 200);
		done = 0.6;
		list.refresh();
		QCOMPARE(list.cancelButton(0), cancel);  // the same row: not rebuilt
		QCOMPARE(bar->value(), 600);
		TaskCenter::instance().finish(extractToken, TaskState::Done);
		list.refresh();
		QVERIFY(list.cancelButton(0) == nullptr);  // ended: rebuilt, without Cancel
	}

	//! Cluster new-p10-407: a rebuild must keep focus on the Cancel of the job that had it, by the job's id.
	//! The list is newest first, so a job that begins while one Cancel is focused pushes that row down one;
	//! restoring the old row number would focus the new job's Cancel, and Enter would cancel the wrong job.
	void aRebuildKeepsFocusOnTheFocusedJobsCancel()
	{
		bool olderCancelled = false;
		bool newerCancelled = false;
		const TaskToken olderToken = TaskCenter::instance().begin(&m_owner, 40, {QStringLiteral("stem_split"),
			QStringLiteral("Split stems"), [&olderCancelled] { olderCancelled = true; }, {}, false});
		const int olderId = TaskCenter::instance().idOf(&m_owner, 40);
		QVERIFY(olderId > 0);
		TaskList list;
		list.show();
		list.refresh();
		QPushButton* olderBefore = list.cancelButton(0);
		QVERIFY(olderBefore != nullptr);
		// The popup's own focus is what a rebuild must preserve, and QWidget::focusWidget() reads it
		// (Qt 6 docs: the last child of this widget that setFocus had been called on) where
		// QApplication::focusWidget() - the active window's - is null offscreen until activation lands.
		olderBefore->setFocus(Qt::OtherFocusReason);
		QCOMPARE(list.focusWidget(), olderBefore);

		// A newer job begins: it takes row 0 and the focused row moves to row 1.
		const TaskToken newerToken = TaskCenter::instance().begin(&m_owner, 41, {QStringLiteral("video_audio"),
			QStringLiteral("Extract audio"), [&newerCancelled] { newerCancelled = true; }, {}, false});
		list.refresh();
		QCOMPARE(list.rowCount(), 2);
		QVERIFY(list.cancelButton(0) != nullptr);
		QPushButton* olderCancel = list.cancelButton(1);
		QVERIFY(olderCancel != nullptr);
		QVERIFY(olderCancel->accessibleName().contains(QLatin1String("Split stems")));
		// The job keeps its focus, one row down - the point of cluster new-p10-407.
		QCOMPARE(list.focusWidget(), olderCancel);

		// The focused button is the older job's: activating it cancels that job, not the newcomer at the old row.
		// TaskCenter::cancel runs the job's own stop function; the state stays Running until the job reports.
		olderCancel->click();
		QVERIFY(olderCancelled);
		QVERIFY(!newerCancelled);
		Q_UNUSED(newerToken);
		Q_UNUSED(olderToken);
	}

	void anUnknownLengthShowsABusyBar()
	{
		TaskCenter::instance().begin(&m_owner, 6, {QStringLiteral("mastering"), QStringLiteral("Master"), {}, {}, false});
		TaskList list;
		list.show();
		list.refresh();
		auto* bar = list.findChild<QProgressBar*>();
		QVERIFY(bar != nullptr);
		QCOMPARE(bar->maximum(), 0);  // Qt's busy indicator
	}

	//! A probe or a report that cannot name a fraction is unknown, never NaN: the bar shows the busy state instead of a
	//! value converted from NaN (showProgress's static_cast<int> of a NaN is undefined).
	void anInvalidFractionIsUnknownRatherThanNaN()
	{
		TaskCenter& tasks = TaskCenter::instance();
		const double nan = std::numeric_limits<double>::quiet_NaN();
		double probed = nan;
		const TaskToken probedToken = tasks.begin(&m_owner, 7, {QStringLiteral("video_audio"), QStringLiteral("Extract audio"), {},
			[&probed] { return probed; }, false});
		const int probedId = tasks.idOf(&m_owner, 7);
		TaskList list;
		list.show();
		list.refresh();
		auto* bar = list.findChild<QProgressBar*>();
		QVERIFY(bar != nullptr);
		QCOMPARE(bar->maximum(), 0);  // zero over zero: the job cannot say
		QVERIFY(std::isfinite(listedTask(probedId).progress));
		QCOMPARE(listedTask(probedId).progress, -1.0);
		probed = std::numeric_limits<double>::infinity();
		QCOMPARE(listedTask(probedId).progress, -1.0);  // an infinity names no fraction either
		probed = 0.4;
		QCOMPARE(listedTask(probedId).progress, 0.4);  // a finite probe is read as it is
		tasks.finish(probedToken, TaskState::Done);
		// A report follows the same rule, and the finite clamping it always had is unchanged.
		const TaskToken reportToken = tasks.begin(&m_owner, 8, {QStringLiteral("index"), QStringLiteral("Index"), {}, {}, false});
		const int reportId = tasks.idOf(&m_owner, 8);
		tasks.progress(reportToken, nan);
		QCOMPARE(listedTask(reportId).progress, -1.0);
		tasks.progress(reportToken, 1.5);
		QCOMPARE(listedTask(reportId).progress, 1.0);
		tasks.progress(reportToken, -0.25);
		QCOMPARE(listedTask(reportId).progress, -1.0);
		tasks.progress(reportToken, 0.25);
		QCOMPARE(listedTask(reportId).progress, 0.25);
		tasks.finish(reportToken, TaskState::Done);
	}

	void showingTheListNeedsAWindow()
	{
		const ControlResult shown = ControlRegistry::instance()->invoke(QStringLiteral("task.show"));
		QVERIFY(!shown.ok);
		QCOMPARE(shown.errorKind, ControlErrorKind::Requires);
	}

	void nonWidgetItemsCanBeIndexedAndTaken()
	{
		QWidget parent;
		ControlLayout layout(&parent);
		auto* spacer = new QSpacerItem(8, 8);
		layout.addItem(spacer);

		QCOMPARE(layout.count(), 1);
		QCOMPARE(layout.itemAt(0), static_cast<QLayoutItem*>(spacer));
		QCOMPARE(layout.takeAt(0), static_cast<QLayoutItem*>(spacer));
		delete spacer;
	}

	void nonWidgetItemsAreDrainedOnDestruction()
	{
		QWidget parent;
		{
			ControlLayout layout(&parent);
			layout.addItem(new QSpacerItem(8, 8));
			QCOMPARE(layout.count(), 1);
		}
	}
};

QTEST_MAIN(TaskIndicatorTest)
#include "TaskIndicatorTest.moc"
