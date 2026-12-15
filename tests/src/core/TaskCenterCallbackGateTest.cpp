/*
 * TaskCenterCallbackGateTest.cpp - a callback that ends its own task stays behind its owner's gate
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

/*! 0.5.0 theme 24, cluster new-p9-464: a job's cancel or probe may end that same job from inside itself (a job that
 *  reports its end as it stops). When it does, the entry it belonged to is finished before the call returns, while the
 *  call keeps going - and a forget() on the owner's own thread must still find something to wait on for it, or it
 *  would free the owner while that call is still using it.
 *
 *  That wait is not observable through the task list (nothing of the finished entry is callable any more), so the
 *  test reads the state the wait rests on: TaskCenter::callbacksKeptForTesting() answers 1 while a forget() from
 *  another thread would still have to wait for the owner's callbacks - a running one included - and 0 once every one
 *  of them is retired. */

#include <QtTest>

#include <QCoreApplication>

#include "TaskCenter.h"

using namespace lmms;

class TaskCenterCallbackGateTest : public QObject
{
	Q_OBJECT

private:
	int m_owner = 0;  //!< its address is the job's owner key

private slots:
	void initTestCase()
	{
		TaskCenter::instance().clearFinished();
	}

	void cleanup()  // after a failure too: the next test starts with no job of this owner
	{
		TaskCenter::instance().forget(&m_owner);
		TaskCenter::instance().clearFinished();
	}

	void aCallbackThatEndsItsOwnTaskStaysGuarded()
	{
		TaskCenter& tasks = TaskCenter::instance();
		TaskToken token;  //!< the token the job finishes itself with, from inside its own cancel
		int keptWhileRunning = -1;
		token = tasks.begin(&m_owner, 1, {QStringLiteral("stem_split"), QStringLiteral("Split stems"),
			[this, &tasks, &token, &keptWhileRunning] {
				// The job stops by reporting its own end; this call keeps running after the entry is finished.
				tasks.finish(token, TaskState::Cancelled);
				keptWhileRunning = tasks.callbacksKeptForTesting(&m_owner);
			}, {}, false});
		QCOMPARE(tasks.callbacksKeptForTesting(&m_owner), 1);  // the cancel is callable, so forget() would wait
		QVERIFY(tasks.cancel(tasks.idOf(&m_owner, 1)));

		QCOMPARE(keptWhileRunning, 1);  // still kept while it runs: forget() has something to wait on for it
		QCOMPARE(tasks.idOf(&m_owner, 1), -1);  // and its entry has ended

		tasks.forget(&m_owner);  // the owner goes away: now there is nothing left to wait for
		QCOMPARE(tasks.callbacksKeptForTesting(&m_owner), 0);

		// A job the same owner starts afterwards is guarded again: forget() leaves nothing retired behind for it.
		tasks.begin(&m_owner, 2, {QStringLiteral("index"), QStringLiteral("Index"), {}, {}, false});
		QCOMPARE(tasks.callbacksKeptForTesting(&m_owner), 1);
		tasks.forget(&m_owner);
		QCOMPARE(tasks.callbacksKeptForTesting(&m_owner), 0);
	}
};

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	TaskCenterCallbackGateTest test;
	return QTest::qExec(&test, argc, argv);
}
#include "TaskCenterCallbackGateTest.moc"
