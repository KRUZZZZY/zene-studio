/*
 * TaskCenterOwnerLifetimeTest.cpp - an owner's callbacks stop when it is forgotten, on any thread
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

/*! 0.5.0 theme 24, cluster new-p9-464: an owner destroyed on its own worker calls TaskCenter::forget() there. Off the
 *  main thread forget() only posts its cleanup, so it returns while the entry - and the cancel and probe functions it
 *  holds - still exist. Those functions capture the owner, whose destructor has already returned; forget() must make
 *  them uncallable before it returns, and the cleanup it posts must still end the tasks as cancelled. A job the same
 *  owner starts afterwards runs its callbacks normally. */

#include <QtTest>

#include <QCoreApplication>

#include <thread>
#include <vector>

#include "TaskCenter.h"

using namespace lmms;

namespace
{

//! The listed task @a id in @a listed; a default one (id 0) when there is none.
TaskInfo taskWithId(const std::vector<TaskInfo>& listed, int id)
{
	for (const TaskInfo& task : listed)
	{
		if (task.id == id) { return task; }
	}
	return TaskInfo{};
}

//! Run the main thread's posted events until the one forget() queued has been handled.
void drainTaskCenterEvents(TaskCenter& tasks)
{
	bool drained = false;
	QMetaObject::invokeMethod(&tasks, [&drained] { drained = true; }, Qt::QueuedConnection);
	QTRY_VERIFY(drained);
}

/*! What a job's cancel and probe callbacks point into - its owner - and what they notice about its lifetime: a call
 *  after the owner's destructor returned is the use after free a callback must not make. */
struct CallbackTarget
{
	int cancelCalls = 0;
	int probeCalls = 0;
	int callsAfterDestruction = 0;  //!< of those calls, the ones that came after the owner was gone
	bool destroyed = false;

	void cancelled()
	{
		++cancelCalls;
		if (destroyed) { ++callsAfterDestruction; }
	}

	double probed()
	{
		++probeCalls;
		if (destroyed) { ++callsAfterDestruction; }
		return 0.4;
	}
};

} // namespace

class TaskCenterOwnerLifetimeTest : public QObject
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

	void forgettingAnOwnerOffThreadStopsItsCallbacks()
	{
		TaskCenter& tasks = TaskCenter::instance();
		CallbackTarget target;
		tasks.begin(&m_owner, 1, {QStringLiteral("stem_split"), QStringLiteral("Split stems"),
			[&target] { target.cancelled(); }, [&target] { return target.probed(); }, false});
		const int id = tasks.idOf(&m_owner, 1);
		QVERIFY(id > 0);
		QVERIFY(taskWithId(tasks.tasks(), id).cancellable);

		const int probesBeforeForget = target.probeCalls;  // the list read it while the owner was still alive
		std::thread worker([this] { TaskCenter::instance().forget(&m_owner); });
		worker.join();
		target.destroyed = true;  // its destructor has returned on that worker

		const std::vector<TaskInfo> listed = tasks.tasks();
		const bool cancelled = tasks.cancel(id);
		drainTaskCenterEvents(tasks);  // the cleanup forget() posted runs here
		const TaskInfo ended = taskWithId(tasks.tasks(), id);
		QCOMPARE(target.callsAfterDestruction, 0);
		QCOMPARE(target.cancelCalls, 0);
		QCOMPARE(target.probeCalls, probesBeforeForget);
		QVERIFY(!cancelled);
		QCOMPARE(taskWithId(listed, id).progress, -1.0);  // the list did not read it either
		QVERIFY(!taskWithId(listed, id).cancellable);
		QCOMPARE(ended.state, TaskState::Cancelled);

		// A job the same owner starts afterwards runs its callbacks: forget() leaves nothing retired behind for it.
		int later = 0;
		const TaskToken laterToken = tasks.begin(&m_owner, 2, {QStringLiteral("index"), QStringLiteral("Index"),
			[&later] { ++later; }, {}, false});
		const bool laterCancelled = tasks.cancel(tasks.idOf(&m_owner, 2));
		tasks.finish(laterToken, TaskState::Cancelled);
		QVERIFY(laterCancelled);
		QCOMPARE(later, 1);
	}

	/*! begin() for an owner and local id that already has a task maps a new generation, and the old entry stays listed
	 *  - and callable - until the main thread runs the queued replacement. A forget() from another thread must reach
	 *  that older generation too: its callbacks capture the same owner, which is freed as forget() returns. */
	void aSupersededGenerationIsForgottenWithTheRest()
	{
		TaskCenter& tasks = TaskCenter::instance();
		CallbackTarget first;
		tasks.begin(&m_owner, 3, {QStringLiteral("stem_split"), QStringLiteral("Split stems"),
			[&first] { first.cancelled(); }, [&first] { return first.probed(); }, false});
		const int firstId = tasks.idOf(&m_owner, 3);
		QVERIFY(firstId > 0);
		QVERIFY(taskWithId(tasks.tasks(), firstId).cancellable);

		// The replacement is begun on the owner's own worker, so its begin is still queued and the old entry is the
		// listed one; the owner is then forgotten on that same thread.
		CallbackTarget second;
		std::thread worker([this, &second] {
			TaskCenter::instance().begin(&m_owner, 3, {QStringLiteral("stem_split"), QStringLiteral("Split again"),
				[&second] { second.cancelled(); }, [&second] { return second.probed(); }, false});
			TaskCenter::instance().forget(&m_owner);
		});
		worker.join();
		first.destroyed = true;
		second.destroyed = true;

		const bool cancelled = tasks.cancel(firstId);
		const std::vector<TaskInfo> listed = tasks.tasks();
		drainTaskCenterEvents(tasks);  // the queued replacement, and forget()'s cleanup, run here
		QCOMPARE(first.callsAfterDestruction, 0);
		QCOMPARE(second.callsAfterDestruction, 0);
		QVERIFY(!cancelled);
		QCOMPARE(taskWithId(listed, firstId).progress, -1.0);  // the old entry's probe was not read
		QVERIFY(!taskWithId(listed, firstId).cancellable);
		QCOMPARE(tasks.idOf(&m_owner, 3), -1);
	}
};

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	TaskCenterOwnerLifetimeTest test;
	return QTest::qExec(&test, argc, argv);
}
#include "TaskCenterOwnerLifetimeTest.moc"
