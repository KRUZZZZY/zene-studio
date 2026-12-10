/*
 * TaskCenterAffinityTest.h - TaskCenter's thread affinity when first made before an application existed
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

// Definitions split from TaskCenterTest.cpp to keep it under the file-length ratchet.
// cluster new-p9-468: a centre first made before any application existed kept its maker's thread affinity
// for good, so queued reports targeted a worker whose event loop may never run. instance() must correct the
// affinity on every call: pull an affinity-less centre to the application thread, push one from its own
// thread, or queue the push onto that thread; and a report must reach the application thread even when the
// affinity thread never runs an event loop.
void TaskCenterTest::instanceWithoutAffinityIsPulledToTheApplicationThread()
{
	TaskCenter& tasks = TaskCenter::instance();
	QThread* const appThread = QCoreApplication::instance()->thread();
	QVERIFY(tasks.thread() == appThread);
	tasks.moveToThread(nullptr);  // the state of a centre first made before any application existed
	TaskCenter::instance();
	const QThread* const corrected = tasks.thread();
	if (corrected == nullptr) { tasks.moveToThread(appThread); }  // leave the singleton usable for later tests
	QCOMPARE(corrected, appThread);
}

void TaskCenterTest::instanceCalledOnItsWorkerThreadMovesItToTheApplicationThread()
{
	TaskCenter& tasks = TaskCenter::instance();
	QThread* const appThread = QCoreApplication::instance()->thread();
	QVERIFY(tasks.thread() == appThread);
	QThread worker;
	worker.start();
	tasks.moveToThread(&worker);
	QSemaphore called;
	QMetaObject::invokeMethod(&tasks,
		[&called] {
			TaskCenter::instance();  // on the worker: the object's own thread can push it to the application thread
			called.release();
		},
		Qt::QueuedConnection);
	called.acquire();
	const QThread* const corrected = tasks.thread();
	if (corrected != appThread)
	{
		QSemaphore restored;
		QMetaObject::invokeMethod(&tasks,
			[&tasks, appThread, &restored] {
				tasks.moveToThread(appThread);
				restored.release();
			},
			Qt::QueuedConnection);
		restored.acquire();
	}
	worker.quit();
	const bool stopped = worker.wait(5000);
	QVERIFY(stopped);
	QCOMPARE(corrected, appThread);
}

void TaskCenterTest::instanceCalledFromTheApplicationThreadMovesAWorkerAffinityBack()
{
	TaskCenter& tasks = TaskCenter::instance();
	QThread* const appThread = QCoreApplication::instance()->thread();
	QVERIFY(tasks.thread() == appThread);
	QThread worker;
	QObject sentinel;
	sentinel.moveToThread(&worker);
	worker.start();
	tasks.moveToThread(&worker);
	TaskCenter::instance();  // on the application thread: the move is queued onto the worker, its own thread
	QSemaphore reached;
	QMetaObject::invokeMethod(&sentinel, [&reached] { reached.release(); }, Qt::QueuedConnection);
	reached.acquire();  // the sentinel is behind the queued move in the worker's queue
	const QThread* const corrected = tasks.thread();
	if (corrected != appThread)
	{
		QSemaphore restored;
		QMetaObject::invokeMethod(&tasks,
			[&tasks, appThread, &restored] {
				tasks.moveToThread(appThread);
				restored.release();
			},
			Qt::QueuedConnection);
		restored.acquire();
	}
	worker.quit();
	const bool stopped = worker.wait(5000);
	QVERIFY(stopped);
	QCOMPARE(corrected, appThread);
}

void TaskCenterTest::aReportReachesTheApplicationThreadWhenTheAffinityThreadNeverRuns()
{
	TaskCenter& tasks = TaskCenter::instance();
	QThread* const appThread = QCoreApplication::instance()->thread();
	QVERIFY(tasks.thread() == appThread);
	const TaskToken token = tasks.begin(&m_ownerA, 77, {QStringLiteral("index"), QStringLiteral("Index"), {}, {}, false});
	const int id = tasks.idOf(&m_ownerA, 77);
	QThread idle;
	QObject sentinel;
	sentinel.moveToThread(&idle);
	tasks.moveToThread(&idle);  // idle is never started here: no event loop ever runs for it
	std::thread worker([token] { TaskCenter::instance().progress(token, 0.5, QStringLiteral("half")); });
	worker.join();
	bool delivered = false;
	for (int attempt = 0; attempt < 100 && !delivered; ++attempt)
	{
		QCoreApplication::processEvents();
		delivered = taskWithId(id).progress == 0.5;
	}
	const double observed = taskWithId(id).progress;
	idle.start();  // only now, to put the singleton back for later tests
	QSemaphore running;
	QMetaObject::invokeMethod(&sentinel, [&running] { running.release(); }, Qt::QueuedConnection);
	running.acquire();
	if (tasks.thread() != appThread)
	{
		QSemaphore restored;
		QMetaObject::invokeMethod(&tasks,
			[&tasks, appThread, &restored] {
				tasks.moveToThread(appThread);
				restored.release();
			},
			Qt::QueuedConnection);
		restored.acquire();
	}
	idle.quit();
	const bool stopped = idle.wait(5000);
	tasks.finish(token, TaskState::Done);
	QVERIFY(stopped);
	QVERIFY(delivered);
	QCOMPARE(observed, 0.5);
}
