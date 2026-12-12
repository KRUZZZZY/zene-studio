/*
 * DummyPacingTest.cpp - the Dummy audio device keeps real time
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

/*! The headless Dummy device is the clock every harness test and every agent session without an
 *  audio interface plays by. It used to sleep "a period minus the render time" and lose each
 *  sleep's overshoot, so on a host with coarse sleep slack it fell far behind real time (the
 *  hosted macOS runner played two bars in 25 s). Here the device's own thread drives the song
 *  for two seconds of wall time and the song must have advanced at least 80 % of two seconds of
 *  ticks - a bound loose enough for a loaded runner and far tighter than the drift it guards. */

#include <QtTest>

#include <QElapsedTimer>

#ifdef Q_OS_LINUX
#include <QDir>
#include <QFile>
#include <dlfcn.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <mutex>
#include <vector>
#endif

#include "AudioDevice.h"
#include "AudioDummy.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Song.h"

using namespace lmms;

#ifdef Q_OS_LINUX
namespace
{
//! One sched_setscheduler() call a thread of this process made.
struct SchedRequest
{
	int tid = 0;
	int policy = 0;
	int priority = 0;
};

std::mutex g_requestsMutex;
std::vector<SchedRequest> g_requests;

//! The first request thread @a tid made (SCHED_FIFO is asked for before any fallback), or tid 0 when it made none.
SchedRequest requestOf(int tid)
{
	const std::lock_guard<std::mutex> lock(g_requestsMutex);
	SchedRequest found;
	for (const SchedRequest& request : g_requests) { if (request.tid == tid) { return request; } }
	return found;
}
} // namespace

/*! The seam for "which scheduling class does a thread ask for": this test executable defines
 *  sched_setscheduler itself, so the calls the engine's threads make resolve to it, it records them and
 *  passes them on to the real one. What a thread ASKS for is then independent of what the host lets it
 *  have (RLIMIT_RTPRIO, privileges), which the kernel read-back below cannot be. */
extern "C" int sched_setscheduler(pid_t pid, int policy, const struct sched_param* param) noexcept
{
	using Real = int (*)(pid_t, int, const struct sched_param*);
	static const Real real = reinterpret_cast<Real>(dlsym(RTLD_NEXT, "sched_setscheduler"));
	{
		const std::lock_guard<std::mutex> lock(g_requestsMutex);
		g_requests.push_back({pid == 0 ? static_cast<int>(syscall(SYS_gettid)) : static_cast<int>(pid), policy,
			param != nullptr ? param->sched_priority : 0});
	}
	return real(pid, policy, param);
}
#endif

class DummyPacingTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void theSongAdvancesInRealTime()
	{
		Song* song = Engine::getSong();
		song->playSong();
		QElapsedTimer wall;
		wall.start();
		const tick_t from = song->getPlayPos().getTicks();
		QTest::qWait(2000);
		const tick_t to = song->getPlayPos().getTicks();
		const double seconds = wall.elapsed() / 1000.0;
		song->stop();
		const double ticksPerSecond = song->getTempo() / 60.0 * DefaultTicksPerBar / 4.0;
		const double ratio = (to - from) / (ticksPerSecond * seconds);
		std::printf("DUMMY_PACING %.3f of real time over %.2f s\n", ratio, seconds);
		QVERIFY2(ratio >= 0.8, qPrintable(QStringLiteral("the Dummy played %1 of real time").arg(ratio)));
		QVERIFY2(ratio <= 1.2, qPrintable(QStringLiteral("the Dummy played %1 of real time - faster than real").arg(ratio)));
	}

	/*! R2.2: a loopback latency read from the environment must not size the delay line without a
	 *  ceiling. The value here is far past any device figure; the device has to clamp it rather
	 *  than try to allocate a cable of that length. */
	void loopbackLatencyFromTheEnvironmentIsBounded()
	{
		qputenv("LMMS_DUMMY_LOOPBACK", "1");
		qputenv("LMMS_DUMMY_INPUT_LATENCY", "5000000");
		qputenv("LMMS_DUMMY_OUTPUT_LATENCY", "5000000");
		{
			bool success = false;
			AudioDummy device(success, Engine::audioEngine());
			QVERIFY(success);
			QCOMPARE(device.inputLatencyFrames(), f_cnt_t(1 << 20));
			QCOMPARE(device.outputLatencyFrames(), f_cnt_t(1 << 20));
		}
		qunsetenv("LMMS_DUMMY_LOOPBACK");
		qunsetenv("LMMS_DUMMY_INPUT_LATENCY");
		qunsetenv("LMMS_DUMMY_OUTPUT_LATENCY");
	}

	/*! gui-1211: the Dummy render thread must run ahead of the host's default priority, like
	 *  every other QThread audio backend in the tree (AudioAlsa, AudioOss, AudioPulseAudio and
	 *  AudioSndio all start at QThread::HighPriority). At the inherited/default priority a
	 *  loaded host can starve the sleeping render thread past its period, and the engine then
	 *  records a late period (12.19 ms and 6.20 ms against a 5.80 ms period in train-63) even
	 *  though the render work itself was ~2 % of the period. QThread::priority() reports the
	 *  requested scheduling priority, so this needs no wall-clock timing. The engine's own
	 *  device is stopped for the check - two render threads must never drive the engine - and
	 *  restarted afterwards. */
	void theRenderThreadStartsAtHighPriority()
	{
		AudioEngine* engine = Engine::audioEngine();
		bool success = false;
		AudioDummy device(success, engine);
		QVERIFY(success);

		AudioDevice* engineDevice = engine->audioDev();
		const bool wasRunning = engineDevice != nullptr && engineDevice->isRunning();
		if( engineDevice != nullptr ) { engineDevice->stopProcessing(); }

		device.startProcessing();
		const QThread::Priority firstRun = device.priority();
		device.stopProcessing();
		device.startProcessing();  // a restart (device reconfiguration) takes the same path
		const QThread::Priority secondRun = device.priority();
		device.stopProcessing();

		if( wasRunning ) { engineDevice->startProcessing(); }

		QCOMPARE(firstRun, QThread::HighPriority);
		QCOMPARE(secondRun, QThread::HighPriority);
	}

#ifdef Q_OS_LINUX
	//! The tid of the (single, while the engine's device is stopped) Dummy render thread,
	//! found by its thread name - or -1 while it has not appeared yet.
	int dummyRenderTid() const
	{
		const QDir task(QStringLiteral("/proc/self/task"));
		for (const QString& name : task.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
			QFile f(QStringLiteral("/proc/self/task/%1/comm").arg(name));
			if (f.open(QIODevice::ReadOnly)
				&& QString::fromUtf8(f.readAll()).trimmed().startsWith(QStringLiteral("lmms::AudioDumm"))) {
				return name.toInt();
			}
		}
		return -1;
	}

	//! Whether an unprivileged thread may raise itself to a realtime class here
	//! (RLIMIT_RTPRIO). Where it may not, the device must keep its timesharing class.
	bool realtimePermitted() const
	{
		rlimit limit{};
		return getrlimit(RLIMIT_RTPRIO, &limit) == 0 && limit.rlim_cur > 0;
	}

	/*! gui-1211 (round 2): QThread::HighPriority only records a requested priority; on
	 *  Linux it does not change the thread's kernel scheduling class or nice value for an
	 *  unprivileged user (measured: TS/nice unchanged - see the cluster report). The render
	 *  thread must therefore raise ITSELF, which this reads back from the kernel with
	 *  sched_getscheduler(): SCHED_FIFO where realtime priorities are permitted, and the
	 *  untouched SCHED_OTHER where they are not. Polling the kernel state is the
	 *  synchronisation - the thread applies its policy as the first thing run() does. */
	void theRenderThreadReallyRunsFifo()
	{
		AudioEngine* engine = Engine::audioEngine();
		bool success = false;
		AudioDummy device(success, engine);
		QVERIFY(success);
		const int expected = realtimePermitted() ? SCHED_FIFO : SCHED_OTHER;

		AudioDevice* engineDevice = engine->audioDev();
		const bool wasRunning = engineDevice != nullptr && engineDevice->isRunning();
		if( engineDevice != nullptr ) { engineDevice->stopProcessing(); }

		int seenFirst = SCHED_OTHER;
		int seenSecond = SCHED_OTHER;
		for (int run = 0; run < 2; ++run) {
			device.startProcessing();
			int policy = -1;
			for (int attempt = 0; attempt < 400 && policy != expected; ++attempt) {
				const int tid = dummyRenderTid();
				if (tid > 0) { policy = sched_getscheduler(tid); }
				if (policy != expected) { QTest::qWait(5); }
			}
			if (run == 0) { seenFirst = policy; } else { seenSecond = policy; }
			device.stopProcessing();
		}

		if( wasRunning ) { engineDevice->startProcessing(); }

		QCOMPARE(seenFirst, expected);
		QCOMPARE(seenSecond, expected);
	}

	//! The tids of the engine's pool workers, found by thread name (AudioEngineWorkerThread, 15 characters).
	QList<int> workerTids() const
	{
		QList<int> tids;
		const QDir task(QStringLiteral("/proc/self/task"));
		for (const QString& name : task.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
			QFile f(QStringLiteral("/proc/self/task/%1/comm").arg(name));
			if (f.open(QIODevice::ReadOnly)
				&& QString::fromUtf8(f.readAll()).trimmed().startsWith(QStringLiteral("lmms::AudioEngi"))) {
				tids.append(name.toInt());
			}
		}
		return tids;
	}

	//! Polls (the threads apply their class as the first thing run() does) until every tid has made a request.
	bool waitForRequests(const QList<int>& tids) const
	{
		for (int attempt = 0; attempt < 400; ++attempt) {
			bool all = true;
			for (const int tid : tids) { all = all && requestOf(tid).tid == tid; }
			if (all) { return true; }
			QTest::qWait(5);
		}
		return false;
	}

	/*! gui-1211 (round 3), the measured cause: every late period in the seeded session (bar 1 to 5, six
	 *  instrument tracks) had the render thread's own jobs done in under 100 us while it spun 10-67 ms in
	 *  JobQueue::wait() for a pool worker that held a job and was descheduled - a timesharing thread, because
	 *  QThread::TimeCriticalPriority changes nothing on Linux. Every pool worker must therefore ask the kernel
	 *  for the realtime class itself, at least as high as the render thread. This reads what each thread ASKED
	 *  for through the interposed sched_setscheduler above - the same on a host with realtime privileges and
	 *  on one without (ulimit -r 0), where a read-back of the granted class could not tell the fix from its
	 *  absence. */
	void thePoolWorkersAskForTheRealtimeClass()
	{
		if (QThread::idealThreadCount() < 2) { return; }  // no pool on a one-core host: nothing to ask
		const QList<int> workers = workerTids();
		QVERIFY2(!workers.isEmpty(), "the engine's pool has worker threads");
		QVERIFY2(waitForRequests(workers), "every pool worker asked for a scheduling class");

		AudioEngine* engine = Engine::audioEngine();
		bool success = false;
		AudioDummy device(success, engine);
		QVERIFY(success);
		AudioDevice* engineDevice = engine->audioDev();
		const bool wasRunning = engineDevice != nullptr && engineDevice->isRunning();
		if( engineDevice != nullptr ) { engineDevice->stopProcessing(); }
		device.startProcessing();
		int renderTid = -1;
		for (int attempt = 0; attempt < 400 && renderTid < 0; ++attempt) {
			renderTid = dummyRenderTid();
			if (renderTid < 0) { QTest::qWait(5); }
		}
		QVERIFY(renderTid > 0 && waitForRequests({renderTid}));
		const SchedRequest render = requestOf(renderTid);
		device.stopProcessing();
		if( wasRunning ) { engineDevice->startProcessing(); }

		QCOMPARE(render.policy, SCHED_FIFO);
		for (const int tid : workers) {
			const SchedRequest worker = requestOf(tid);
			QCOMPARE(worker.policy, SCHED_FIFO);
			QVERIFY2(worker.priority >= render.priority && worker.priority >= 1,
				qPrintable(QStringLiteral("worker %1 asked for priority %2, the render thread for %3")
					.arg(tid).arg(worker.priority).arg(render.priority)));
		}
	}
#endif
};

QTEST_GUILESS_MAIN(DummyPacingTest)
#include "DummyPacingTest.moc"
