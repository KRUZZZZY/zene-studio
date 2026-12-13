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

//! Drives the application thread's event loop a bounded number of times until @a done holds or the bound runs out.
inline bool pumpTaskCenterEvents(const std::function<bool()>& done)
{
	for (int attempt = 0; attempt < 100 && !done(); ++attempt) { QCoreApplication::processEvents(); }
	return done();
}

//! The one task of the probe process (its singleton is fresh), copied into @a out.
inline bool findPreApplicationTask(TaskInfo& out)
{
	for (const TaskInfo& task : TaskCenter::instance().tasks())
	{
		if (task.kind == QStringLiteral("index")) { out = task; return true; }
	}
	return false;
}

//! Run @a work on a fresh worker thread and wait (join) for it: the probe's per-step synchronisation.
inline void runOnWorkerThread(std::function<void()> work)
{
	std::thread worker(std::move(work));
	worker.join();
}

//! Whether the probe task has been delivered with progress 0.5, pumping the application loop until it has.
inline bool preApplicationProgressDelivered()
{
	return pumpTaskCenterEvents([] {
		TaskInfo task;
		return findPreApplicationTask(task) && task.progress == 0.5;
	});
}

//! Whether the probe task has been delivered in the Done state, pumping the application loop until it has.
inline bool preApplicationFinished()
{
	return pumpTaskCenterEvents([] {
		TaskInfo task;
		return findPreApplicationTask(task) && task.state == TaskState::Done;
	});
}

//! Print the probe's one PREAPP line and return the process exit code: 0 only when every part held.
inline int reportPreApplicationProbe(std::size_t entries, bool found, double progress, bool affinityOk,
	bool progressDelivered, bool finished)
{
	std::fprintf(stderr, "PREAPP entries=%zu progress=%f affinity_ok=%d progress_delivered=%d finished=%d\n",
		entries, progress, static_cast<int>(affinityOk), static_cast<int>(progressDelivered && found),
		static_cast<int>(finished));
	const bool held = found && progressDelivered && affinityOk && finished && entries == 1;
	return held ? 0 : 1;
}

/*! Child-process probe, run by aTaskBegunBeforeStartupKeepsItsProgressAfterStartup with the
 *  "preapp-taskcenter" argument, before this binary creates any QCoreApplication: a worker makes the
 *  singleton and begins a task, the application then starts, a second worker reports progress and a third
 *  finishes it. The begin must stay ahead of the progress in the delivered order, and the centre must end
 *  up on the application thread. Prints one PREAPP line; returns 0 only when every part held. */
inline int preApplicationTaskCenterProbe(int argc, char** argv)
{
	static int owner = 0;
	const void* const ownerPtr = &owner;
	TaskToken token;
	runOnWorkerThread([ownerPtr, &token] {
		token = TaskCenter::instance().begin(ownerPtr, 5, {QStringLiteral("index"), QStringLiteral("Index"), {}, {}, false});
	});  // the singleton was first made here, on a worker, before any application existed
	QCoreApplication app(argc, argv);
	runOnWorkerThread([&token] { TaskCenter::instance().progress(token, 0.5, QStringLiteral("half")); });
	TaskCenter::instance();  // application thread: pull the centre here; delivery happens in the pumps below
	const bool progressDelivered = preApplicationProgressDelivered();
	TaskInfo afterProgress;
	const bool found = findPreApplicationTask(afterProgress);
	const std::size_t entries = TaskCenter::instance().tasks().size();
	const bool affinityOk = TaskCenter::instance().thread() == app.thread();
	runOnWorkerThread([&token] { TaskCenter::instance().finish(token, TaskState::Done); });
	const bool finished = preApplicationFinished();
	return reportPreApplicationProbe(entries, found, found ? afterProgress.progress : -1.0, affinityOk,
		progressDelivered, finished);
}

/*! Second child-process probe ("preapp-taskcenter-begin"): a worker begins a task before any QCoreApplication
 *  exists, the application starts, and only the application thread calls instance() - no worker reports again.
 *  The begin queued before startup must still be delivered by the application's own loop. Prints one PREAPP2 line;
 *  returns 0 only when exactly one task is listed, it is Running and the centre lives on the application thread. */
inline int preApplicationBeginOnlyProbe(int argc, char** argv)
{
	static int owner = 0;
	runOnWorkerThread([] {
		TaskCenter::instance().begin(&owner, 6, {QStringLiteral("index"), QStringLiteral("Index"), {}, {}, false});
	});
	QCoreApplication app(argc, argv);
	TaskCenter& tasks = TaskCenter::instance();  // the application thread alone pulls the centre here
	TaskInfo task;
	const bool found = pumpTaskCenterEvents([&task] { return findPreApplicationTask(task); });
	const std::size_t entries = tasks.tasks().size();
	const bool running = found && task.state == TaskState::Running;
	const bool affinityOk = tasks.thread() == app.thread();
	std::fprintf(stderr, "PREAPP2 entries=%zu running=%d affinity_ok=%d\n", entries, static_cast<int>(running),
		static_cast<int>(affinityOk));
	return (entries == 1 && running && affinityOk) ? 0 : 1;
}

//! Run this test binary as the probe @a mode (a command-line argument) and return its output; @a exitCode gets its exit code.
inline QString runPreApplicationProbe(const QString& mode, int& exitCode)
{
	QProcess probe;
	probe.setProgram(QCoreApplication::applicationFilePath());
	probe.setArguments({mode});
	probe.start();
	if (!probe.waitForFinished(30000)) { exitCode = -1; return QStringLiteral("probe did not finish"); }  // the child's exit, not a sleep
	exitCode = probe.exitStatus() == QProcess::NormalExit ? probe.exitCode() : -2;
	return QString::fromLocal8Bit(probe.readAllStandardOutput() + probe.readAllStandardError());
}

void TaskCenterTest::aTaskBegunBeforeStartupKeepsItsProgressAfterStartup()
{
	int exitCode = -1;
	const QString output = runPreApplicationProbe(QStringLiteral("preapp-taskcenter"), exitCode);
	QVERIFY2(output.contains(QStringLiteral("PREAPP")), qPrintable(output));
	QVERIFY2(output.contains(QStringLiteral("progress_delivered=1")), qPrintable(output));
	QVERIFY2(output.contains(QStringLiteral("affinity_ok=1")), qPrintable(output));
	QVERIFY2(output.contains(QStringLiteral("finished=1")), qPrintable(output));
	QVERIFY2(exitCode == 0, qPrintable(output));
}

void TaskCenterTest::aTaskBegunBeforeStartupIsDeliveredWithoutAnotherReport()
{
	int exitCode = -1;
	const QString output = runPreApplicationProbe(QStringLiteral("preapp-taskcenter-begin"), exitCode);
	QVERIFY2(output.contains(QStringLiteral("PREAPP2 entries=1 running=1 affinity_ok=1")), qPrintable(output));
	QVERIFY2(exitCode == 0, qPrintable(output));
}
