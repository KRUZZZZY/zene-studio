/*
 * RenderJobQueueTest.cpp - the offline render's job-queue contract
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

// Regression test for the offline render's determinism switch
// (docs/RENDER-DETERMINISM.md). The engine spreads each period's play-handles, bus effects
// and mixer channels over a worker pool; which thread runs which job is a scheduling
// decision, and on a project whose effect chains amplify a one-ULP difference the exported
// file stops being reproducible. ProjectRenderer therefore sets
// AudioEngineWorkerThread::setDeterministicProcessing(true) for the duration of an export,
// which must mean: every job is processed exactly once, on the calling thread.
//
// The cases are deterministic by construction, including `inlineModeNeverLetsThePoolTakeAJob`,
// which starts a real worker thread, gives it a real opportunity to steal work, and then
// wakes that worker every 5 ms for as long as the render is open (the workers sleep until
// woken; they used to re-check every 100 ms on their own) so a worker that ignores the
// switch takes a job *with certainty* rather than by luck - which is what the macOS jobs
// caught when this case was paced at 4 ms a job and the worker happened to win the race.
// The case therefore pins the switch end to end: every job runs exactly once, and every one
// of them on the calling thread. Deleting the switch's worker-side check in run() turns it
// red with certainty (measured: 5 of 5 runs red with it removed, 20 of 20 green with it,
// on the box that could not lose this race at 4 ms a job); deleting the inline branch in
// startAndWaitForJobs() alone no longer does, and that is deliberate - see the note in that
// branch. Keeping this a test that asserts the property instead of the schedule is the
// point: a render is reproducible only if no worker can be the runner of a job, and the
// property is what a release depends on.
//
// Two functions of this file's own test harness are also load-bearing (report:
// docs/TEARDOWN-ABORT-SWEEP.md):
//
//  * `poolModeStillRunsEveryJobExactlyOnce` counted the jobs it ran in a plain `int&`
//    that BOTH the pool worker and the calling thread increment. Two threads
//    incrementing one int lose an update whenever they overlap - measured 3 aborts in
//    10 runs on the release line's instrumented coverage configuration, 6 in 50 runs
//    with this case's object built the way that configuration builds it, and 3 in 68
//    runs in the release configuration while sibling lanes were compiling (0 in 205
//    once the box went quiet), so the rate is a property of the box, not of the code.
//    The lost update was NOT a lost job: the failure is reported by the aggregate after
//    all 64 per-job `runs` assertions passed, so every job ran exactly once and only
//    the counter lost an increment. It is atomic now, which makes the aggregate a real
//    cross-check of the per-job observations.
//  * a failed QCOMPARE/QVERIFY returns from the case before `stopWorker()` runs, so the
//    case's own AudioEngineWorkerThread was destroyed while its thread was still parked
//    in the wait condition. Qt answers that with
//        qFatal("QThread: Destroyed while thread is still running")
//    i.e. SIGABRT / exit 134 - which hides the assertion that actually failed and throws
//    away the whole test binary's results. Every case here now observes, joins, and only
//    then asserts.

#include "AudioEngineWorkerThread.h"
#include "ThreadableJob.h"

#include <QtTest>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

using namespace lmms;

namespace
{

//! A job that records where it ran, and can queue a follow-up from inside doProcessing
//! (the pattern MixerChannel uses: a channel whose dependencies are met queues its
//! receivers while the queue is draining).
//!
//! Held by pointer in the tests: ThreadableJob holds an atomic state, so it is neither
//! copyable nor movable and std::vector<CountingJob> does not compile.
//!
//! The counter it feeds is atomic and shared: in pool mode the calling thread and the
//! pool worker both run these jobs, so `++total` has two writers. As a plain int it
//! lost an increment in about one run in three on a loaded box, and a lost increment
//! is indistinguishable from a dropped job unless the per-job observations are also
//! exact (see the file comment).
class CountingJob : public ThreadableJob
{
public:
	explicit CountingJob(std::atomic<int>& total, std::chrono::milliseconds settle = std::chrono::milliseconds{0})
		: m_total(total), m_settle(settle)
	{
	}

	bool requiresProcessing() const override { return !m_done; }

	//! Pretend an earlier period already ran this job, so it must not be enqueued.
	void markDone() { m_done = true; }

	CountingJob* followUp = nullptr;
	//! Per-job observations: written once by the thread that ran the job, read by the
	//! test only after the worker has been joined.
	int runs = 0;
	std::thread::id runner;

protected:
	void doProcessing() override
	{
		++runs;
		++m_total;
		runner = std::this_thread::get_id();
		if (m_settle.count() > 0)
		{
			std::this_thread::sleep_for(m_settle);
		}
		m_done = true;
		if (followUp != nullptr)
		{
			AudioEngineWorkerThread::addJob(followUp);
		}
	}

private:
	std::atomic<int>& m_total;
	std::chrono::milliseconds m_settle;
	bool m_done = false;
};

class DestructionTrackingJob : public ThreadableJob
{
public:
	explicit DestructionTrackingJob(bool& destroyed) : m_destroyed(destroyed) {}
	~DestructionTrackingJob() { m_destroyed = true; }

	bool requiresProcessing() const override { return false; }

protected:
	void doProcessing() override {}

private:
	bool& m_destroyed;
};

//! BUG new-p12-262: a job a worker is inside must not be claimable again. Both jobs below
//! requeue themselves the way the mixer does - from inside doProcessing()
//! (MixerChannel::processed() queues the receivers the sender just satisfied) - and record
//! a second entry instead of hiding it.

//! One thread: the job's own doProcessing() requeues it and then makes the claim a second
//! worker would make.
class NestedRequeueJob : public ThreadableJob
{
public:
	bool requiresProcessing() const override { return true; }

	//! One period's work for this job: queue(), then process().
	void claimOnce()
	{
		queue();
		process();
	}

	int runs() const { return m_runs.load(); }
	//! Entries into doProcessing() that began while another entry was still running.
	int overlappingEntries() const { return m_overlapping.load(); }

protected:
	void doProcessing() override
	{
		const int run = ++m_runs;
		if (m_inside.exchange(true)) { ++m_overlapping; }
		if (run == 1)
		{
			// The requeue from inside the run, and the claim a second worker would make
			// with the Queued state that requeue just wrote.
			queue();
			process();
		}
		m_inside.store(false);
	}

private:
	std::atomic<int> m_runs{0};
	std::atomic<int> m_overlapping{0};
	std::atomic<bool> m_inside{false};
};

//! Two threads: a worker is held inside doProcessing() by a handshake (no sleep, no
//! timing) while the case makes the second claim on its own thread.
class CrossThreadRequeueJob : public ThreadableJob
{
public:
	bool requiresProcessing() const override { return true; }

	void claimWhileWorkerIsInside()
	{
		queue();
		std::thread worker([this] { process(); });
		{
			std::unique_lock<std::mutex> lock(m_mutex);
			m_entered.wait(lock, [this] { return m_insideRun; });
		}
		queue();
		process();
		{
			const std::lock_guard<std::mutex> lock(m_mutex);
			m_release = true;
		}
		m_entered.notify_all();
		worker.join();
	}

	int runs() const { return m_runs.load(); }
	int overlappingEntries() const { return m_overlapping.load(); }

protected:
	void doProcessing() override
	{
		const int run = ++m_runs;
		if (m_inside.exchange(true)) { ++m_overlapping; }
		if (run == 1)
		{
			std::unique_lock<std::mutex> lock(m_mutex);
			m_insideRun = true;
			m_entered.notify_all();
			m_entered.wait(lock, [this] { return m_release; });
		}
		m_inside.store(false);
	}

private:
	std::atomic<int> m_runs{0};
	std::atomic<int> m_overlapping{0};
	std::atomic<bool> m_inside{false};
	std::mutex m_mutex;
	std::condition_variable m_entered;
	bool m_insideRun = false;
	bool m_release = false;
};

//! Always claimable, so every addJob() call really takes a slot: a job that reports
//! itself done would be skipped and the queue would never reach capacity.
class OverflowFillerJob : public ThreadableJob
{
public:
	bool requiresProcessing() const override { return true; }

protected:
	void doProcessing() override {}
};

//! Queues its successor from inside doProcessing() - the shape MixerChannel::processed()
//! has when it schedules the receivers it just satisfied - and records how deeply that
//! nests: `depth` is one while a single doProcessing() runs and two when a second one runs
//! inside it. The two counters belong to the calling thread, so no atomics are needed.
class ChainedOverflowJob : public ThreadableJob
{
public:
	ChainedOverflowJob(int& depth, int& maxDepth) : m_depth(depth), m_maxDepth(maxDepth) {}

	bool requiresProcessing() const override { return true; }

	ChainedOverflowJob* successor = nullptr;
	int runs = 0;

protected:
	void doProcessing() override
	{
		++runs;
		const int nested = ++m_depth;
		if (nested > m_maxDepth) { m_maxDepth = nested; }
		if (successor != nullptr) { AudioEngineWorkerThread::addJob(successor); }
		--m_depth;
	}

private:
	int& m_depth;
	int& m_maxDepth;
};

//! Queues a whole list of successors from inside doProcessing() - the wide fan-out a
//! mixer graph produces when one channel sends to many receivers - and records whether
//! it nested, the same way ChainedOverflowJob does.
class FanOutOverflowJob : public ThreadableJob
{
public:
	FanOutOverflowJob(int& depth, int& maxDepth, std::vector<ThreadableJob*>& successors) :
		m_depth(depth),
		m_maxDepth(maxDepth),
		m_successors(successors)
	{
	}

	bool requiresProcessing() const override { return true; }

	int runs = 0;
	//! Queued after every successor, i.e. from the same frame that just filled the fallback.
	ThreadableJob* trailing = nullptr;

protected:
	void doProcessing() override
	{
		++runs;
		const int nested = ++m_depth;
		if (nested > m_maxDepth) { m_maxDepth = nested; }
		for (ThreadableJob* successor : m_successors) { AudioEngineWorkerThread::addJob(successor); }
		if (trailing != nullptr) { AudioEngineWorkerThread::addJob(trailing); }
		--m_depth;
	}

private:
	int& m_depth;
	int& m_maxDepth;
	std::vector<ThreadableJob*>& m_successors;
};

//! Stop a test worker the way AudioEngine's own shutdown does (src/core/AudioEngine.cpp:
//! quit(), then one startAndWaitForJobs() to wake the condition, then join()).
//!
//! The switch is cleared first on purpose: a deterministic render never wakes the pool, so
//! a worker left blocked by one can only be released once the switch is off.
//!
//! Returns whether the thread ended within the budget. A caller that gets false must NOT
//! let the worker be destroyed: destroying a running QThread is qFatal (SIGABRT), which
//! would hide the assertion that has already failed, so it releases the pointer instead -
//! the same deliberate leak as AudioEngineTeardownTest's stranded-worker case.
bool stopWorker(AudioEngineWorkerThread& worker)
{
	AudioEngineWorkerThread::setDeterministicProcessing(false);
	worker.quit();
	AudioEngineWorkerThread::startAndWaitForJobs();
	return worker.wait(5000) && !worker.isRunning();
}

//! `count` jobs, each sleeping `settle`, plus the pointer list the queue takes.
std::vector<std::unique_ptr<CountingJob>> makeJobs(std::atomic<int>& total, int count,
	std::chrono::milliseconds settle = std::chrono::milliseconds{0},
	std::vector<ThreadableJob*>* pointers = nullptr)
{
	std::vector<std::unique_ptr<CountingJob>> jobs;
	for (int i = 0; i < count; ++i)
	{
		jobs.push_back(std::make_unique<CountingJob>(total, settle));
		if (pointers != nullptr)
		{
			pointers->push_back(jobs.back().get());
		}
	}
	return jobs;
}

//! Every job ran exactly once, on `expected`.
void expectAllRanOn(const std::vector<std::unique_ptr<CountingJob>>& jobs,
	const std::thread::id& expected)
{
	for (const auto& job : jobs)
	{
		QCOMPARE(job->runs, 1);
		QVERIFY2(job->runner == expected, "a job ran on a thread other than the expected one");
	}
}

//! The gate the drain probe uses below. `BeforeWait` proves the worker has read the
//! current wake generation; `BeforeQueue` parks it after it has read the switch as off
//! and before it can take the queue; `AfterQueue` tells the test that the worker has
//! left the drain path, so the test's own drain and the assertions that follow have a
//! deterministic order. No sleeps or wall-clock waits.
struct WorkerDrainGate
{
	std::mutex mutex;
	std::condition_variable cv;
	bool beforeWait = false;
	bool beforeQueue = false;
	bool releaseBeforeQueue = false;
	bool afterQueue = false;
};

WorkerDrainGate* g_workerDrainGate = nullptr;

void observeWorkerDrain(AudioEngineWorkerThread::WorkerDrainProbeStage stage)
{
	WorkerDrainGate* const gate = g_workerDrainGate;
	if (gate == nullptr) { return; }
	std::unique_lock<std::mutex> lock(gate->mutex);
	if (stage == AudioEngineWorkerThread::WorkerDrainProbeStage::BeforeWait)
	{
		gate->beforeWait = true;
		gate->cv.notify_all();
		return;
	}
	if (stage == AudioEngineWorkerThread::WorkerDrainProbeStage::BeforeQueue)
	{
		gate->beforeQueue = true;
		gate->cv.notify_all();
		gate->cv.wait(lock, [gate] { return gate->releaseBeforeQueue; });
		return;
	}
	gate->afterQueue = true;
	gate->cv.notify_all();
}

} // namespace


class RenderJobQueueTest : public QObject
{
	Q_OBJECT

private slots:
	void deletingThroughBasePointerRunsDerivedDestructor()
	{
		bool destroyed = false;
		std::unique_ptr<ThreadableJob> job = std::make_unique<DestructionTrackingJob>(destroyed);

		job.reset();

		QVERIFY2(destroyed, "deleting a ThreadableJob must run the derived destructor");
	}

	//! BUG new-p12-262: queue() must not offer a job a worker is inside to another worker.
	//! Requeueing an active job used to force it back to Queued, so the next process() -
	//! the second worker's claim - ran doProcessing() a second time, overlapping the run
	//! that was still in flight. Only Unstarted and Done may become Queued.
	void requeueingAnActiveJobDoesNotRunItTwice()
	{
		NestedRequeueJob job;

		job.claimOnce();

		QCOMPARE(job.runs(), 1);
		QCOMPARE(job.overlappingEntries(), 0);
		QVERIFY2(job.state() == ThreadableJob::ProcessingState::Done,
			"a job that finished its run must report Done");

		// The guard must not swallow the ordinary per-period requeue: a Done job is
		// claimable again, which is how every stage reuses its jobs.
		job.claimOnce();
		QCOMPARE(job.runs(), 2);
		QVERIFY2(job.state() == ThreadableJob::ProcessingState::Done,
			"the second period's run must end Done as well");
	}

	//! The reported window with the second claim on a second thread: the worker is held
	//! inside doProcessing() by a handshake while this thread calls queue() and process().
	void aRequeuedActiveJobIsNotClaimedByASecondThread()
	{
		CrossThreadRequeueJob job;

		job.claimWhileWorkerIsInside();

		QCOMPARE(job.runs(), 1);
		QCOMPARE(job.overlappingEntries(), 0);
		QVERIFY2(job.state() == ThreadableJob::ProcessingState::Done,
			"the worker's run must end Done, not stay Queued for another claim");
	}

	void initTestCase()
	{
		// One pool worker for the whole run: it is the thread that steals a job from a
		// render that lets the pool take the work - which is the failure the regression
		// case below is looking for. (It used to also make the wake condition non-null;
		// the wake is an atomic generation now, BUGS_FOUND 11.22 a.)
		m_poolWorker = std::make_unique<AudioEngineWorkerThread>(nullptr);
		m_poolWorker->start();
	}

	void cleanupTestCase()
	{
		// Joined the same way the cases join their own workers, and not destroyed if
		// the join failed: ~QThread on a running thread is qFatal, i.e. an abort that
		// would be attributed to whichever case ran last.
		const bool joined = stopWorker(*m_poolWorker);
		if (!joined)
		{
			m_poolWorker.release();
		}
		QVERIFY2(joined, "the fixture's worker thread did not stop");
	}

	void init()
	{
		// Every case starts from the engine's own default.
		AudioEngineWorkerThread::setDeterministicProcessing(false);
		QVERIFY(!AudioEngineWorkerThread::deterministicProcessing());
	}

	//! The renderer's switch must not leak into live playback.
	void deterministicProcessingIsOffByDefaultAndResettable()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);
		QVERIFY(AudioEngineWorkerThread::deterministicProcessing());
		AudioEngineWorkerThread::setDeterministicProcessing(false);
		QVERIFY(!AudioEngineWorkerThread::deterministicProcessing());
	}

	//! A worker that has read the switch as OFF must not take an export job when the
	//! renderer enables the switch after that read. THE regression case for the
	//! enable-side race: the probe parks the fixture worker in exactly that window, so
	//! this is deterministic rather than a timing race. Enabling deterministic mode
	//! must wait for a worker that could still drain; the worker then re-reads the
	//! switch and skips the queue, leaving the export jobs to the calling thread.
	void enablingDeterministicProcessingWaitsForAWorkerThatReadItAsOff()
	{
		WorkerDrainGate gate;
		g_workerDrainGate = &gate;
		AudioEngineWorkerThread::setWorkerDrainProbeForTesting(&observeWorkerDrain);

		// First let the worker read the current wake generation and report that it is
		// about to wait. From that signal on, a wake cannot be lost: waitForWake()
		// returns at once if the generation moved after the read.
		AudioEngineWorkerThread::wakeWorkers();
		{
			std::unique_lock<std::mutex> lock(gate.mutex);
			gate.cv.wait(lock, [&gate] { return gate.beforeWait; });
		}

		std::atomic<int> total{0};
		auto liveJob = std::make_unique<CountingJob>(total);
		AudioEngineWorkerThread::resetJobQueue(
			AudioEngineWorkerThread::JobQueue::OperationMode::Dynamic);
		AudioEngineWorkerThread::addJob(liveJob.get());
		AudioEngineWorkerThread::wakeWorkers();

		{
			std::unique_lock<std::mutex> lock(gate.mutex);
			gate.cv.wait(lock, [&gate] { return gate.beforeQueue; });
		}

		// The export starts here. With the fix this returns because the worker has not
		// committed yet (it is before the drain guard); the worker will re-read the
		// switch after being released. Without the fix the worker proceeds straight
		// into globalJobQueue::run() and takes the job queued just below.
		AudioEngineWorkerThread::setDeterministicProcessing(true);

		auto exportJob = std::make_unique<CountingJob>(total);
		AudioEngineWorkerThread::addJob(exportJob.get());

		{
			const std::lock_guard<std::mutex> lock(gate.mutex);
			gate.releaseBeforeQueue = true;
		}
		gate.cv.notify_all();

		{
			std::unique_lock<std::mutex> lock(gate.mutex);
			gate.cv.wait(lock, [&gate] { return gate.afterQueue; });
		}

		// The worker has left the drain path. Drain whatever it did not take.
		AudioEngineWorkerThread::startAndWaitForJobs();

		AudioEngineWorkerThread::setWorkerDrainProbeForTesting(nullptr);
		g_workerDrainGate = nullptr;
		AudioEngineWorkerThread::setDeterministicProcessing(false);

		const auto caller = std::this_thread::get_id();
		QCOMPARE(liveJob->runs, 1);
		QCOMPARE(exportJob->runs, 1);
		QCOMPARE(total.load(), 2);
		QVERIFY2(liveJob->runner == caller,
			"a pool worker took a job after deterministic mode was enabled");
		QVERIFY2(exportJob->runner == caller,
			"a pool worker took the export job after deterministic mode was enabled");
	}

	//! Inline mode: every job once, on this thread, including a job queued mid-drain.
	void inlineModeRunsEveryJobOnceOnTheCallingThread()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);

		std::atomic<int> total{0};
		auto first = std::make_unique<CountingJob>(total, std::chrono::milliseconds{2});
		auto second = std::make_unique<CountingJob>(total, std::chrono::milliseconds{2});
		first->followUp = second.get();

		AudioEngineWorkerThread::resetJobQueue(
			AudioEngineWorkerThread::JobQueue::OperationMode::Dynamic);
		AudioEngineWorkerThread::addJob(first.get());
		AudioEngineWorkerThread::startAndWaitForJobs();

		QCOMPARE(first->runs, 1);
		QCOMPARE(second->runs, 1);
		QCOMPARE(total.load(), 2);
		const auto caller = std::this_thread::get_id();
		QVERIFY2(first->runner == caller, "the first job did not run on the calling thread");
		QVERIFY2(second->runner == caller, "the mid-drain job did not run on the calling thread");
	}

	//! Static mode (fillJobQueue, the play-handle and bus stages) behaves the same.
	void inlineModeDrainsAStaticQueueOnTheCallingThread()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);

		std::atomic<int> total{0};
		std::vector<ThreadableJob*> pointers;
		const auto jobs = makeJobs(total, 16, std::chrono::milliseconds{1}, &pointers);

		AudioEngineWorkerThread::fillJobQueue(pointers);
		AudioEngineWorkerThread::startAndWaitForJobs();

		expectAllRanOn(jobs, std::this_thread::get_id());
		QCOMPARE(total.load(), 16);
	}

	//! THE regression case. With the pool awake and jobs that take real time, a render that
	//! let the pool take the work would process some job on another thread - which is
	//! exactly the variability the export switch exists to remove.
	//!
	//! The jobs are paced so that the drain lasts 400 ms (16 jobs x 25 ms) while a waker
	//! thread wakes the pool every 5 ms, so dozens of wake-ups land inside the render and a
	//! worker that drains the queue when it wakes takes a job every time. That makes
	//! the case red-with-certainty for a build that ignores the switch, instead of red only
	//! when a 4 ms-per-job drain happens to overlap a 100 ms wake-up - which is how it
	//! behaved before, and why the loaded macOS runners redded a release over it.
	void inlineModeNeverLetsThePoolTakeAJob()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);

		auto poolWorker = std::make_unique<AudioEngineWorkerThread>(nullptr);
		poolWorker->start();

		std::atomic<int> total{0};
		std::vector<ThreadableJob*> pointers;
		const auto jobs = makeJobs(total, 16, std::chrono::milliseconds{25}, &pointers);

		AudioEngineWorkerThread::fillJobQueue(pointers);
		// Wake the pool every 5 ms for the whole render (a waker thread, since the render drains
		// on this one): a worker that drained the queue when woken would take a job with
		// certainty inside the 400 ms drain. Workers used to give themselves this opportunity
		// with a 100 ms idle re-check; they sleep until woken since BUGS_FOUND 11.22 a.
		std::atomic<bool> rendering{true};
		std::thread waker([&rendering] {
			while (rendering.load()) { AudioEngineWorkerThread::wakeWorkers(); std::this_thread::sleep_for(std::chrono::milliseconds{5}); }
		});
		AudioEngineWorkerThread::startAndWaitForJobs();
		rendering.store(false);
		waker.join();

		// Join before asserting: `expectAllRanOn` below can return early on a failed
		// comparison, and a return from this scope destroys `poolWorker` - whose thread
		// is parked in the wait condition. ~QThread on a running thread is qFatal
		// (SIGABRT), and that abort would replace the comparison that failed.
		const bool joined = stopWorker(*poolWorker);
		if (!joined)
		{
			poolWorker.release();
		}

		QVERIFY2(joined, "the test's own worker thread did not stop");
		expectAllRanOn(jobs, std::this_thread::get_id());
		QCOMPARE(total.load(), 16);
	}

	//! The same invariant, with the one thing the case above cannot control: WHEN the
	//! pool would take the work. A pool worker re-drains the queue on every wake, so with the export switch on it used to take anything queued
	//! between addJob() and the caller's own drain - the case above races that window
	//! and loses on a loaded runner, which is how it failed on both macOS jobs (three
	//! concurrent ctest tests, three cores). Waiting for many ticks instead of racing
	//! one turn makes the steal a fact rather than a schedule: with the switch on, NOT
	//! one of these jobs may be gone from the queue when the caller drains it.
	void inlineModeSurvivesWorkerTicksWhileJobsAreQueued()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);

		auto poolWorker = std::make_unique<AudioEngineWorkerThread>(nullptr);
		poolWorker->start();

		std::atomic<int> total{0};
		std::vector<ThreadableJob*> pointers;
		const auto jobs = makeJobs(total, 8, std::chrono::milliseconds{0}, &pointers);

		AudioEngineWorkerThread::resetJobQueue(
			AudioEngineWorkerThread::JobQueue::OperationMode::Dynamic);
		AudioEngineWorkerThread::fillJobQueue(pointers);

		// Thirty wakes over 600 ms: a worker that may drain in deterministic mode is woken
		// thirty times inside this window and takes all eight. This is the assertion that
		// fails before the guard exists. (The worker used to tick on its own every 100 ms;
		// it sleeps until woken since BUGS_FOUND 11.22 a, so the test wakes it.)
		for (int wake = 0; wake < 30; ++wake)
		{
			AudioEngineWorkerThread::wakeWorkers();
			QTest::qWait(20);
		}

		// Now drain the way a render does, so the join below (stopWorker switches the
		// flag OFF, and its startAndWaitForJobs() would then drain for real) has
		// nothing left to take - the assertion has to be about what the POOL did, not
		// about what the teardown did afterwards.
		AudioEngineWorkerThread::startAndWaitForJobs();

		const bool joined = stopWorker(*poolWorker);
		if (!joined)
		{
			poolWorker.release();
		}

		QVERIFY2(joined, "the test's own worker thread did not stop");
		expectAllRanOn(jobs, std::this_thread::get_id());
		QCOMPARE(total.load(), 8);
	}

	//! With the switch off the pool path is unchanged: a started worker may take jobs, and
	//! every job still runs exactly once. This is the live-playback contract, and it must
	//! hold with or without the export switch.
	void poolModeStillRunsEveryJobExactlyOnce()
	{
		// Held by pointer, not on the stack: the assertions below come after the join,
		// so nothing this case does can destroy the QThread while its thread runs.
		auto poolWorker = std::make_unique<AudioEngineWorkerThread>(nullptr);
		poolWorker->start();

		std::atomic<int> total{0};
		std::vector<ThreadableJob*> pointers;
		const auto jobs = makeJobs(total, 64, std::chrono::milliseconds{1}, &pointers);

		AudioEngineWorkerThread::fillJobQueue(pointers);
		AudioEngineWorkerThread::startAndWaitForJobs();

		const bool joined = stopWorker(*poolWorker);
		if (!joined)
		{
			poolWorker.release();
		}

		QVERIFY2(joined, "the test's own worker thread did not stop");
		for (const auto& job : jobs)
		{
			QCOMPARE(job->runs, 1);
		}
		QCOMPARE(total.load(), 64);
	}

	//! The same contract at a scale where a counter shared by two threads cannot quietly
	//! lose an increment. The case above paces its jobs 1 ms apart, so the calling thread
	//! and the pool worker overlap only by accident; here 512 jobs with no settle have
	//! both threads draining the same queue at once, which is what a non-atomic counter
	//! cannot survive (measured red 36 of 40 runs with a plain int, and green 40 of 40
	//! with the atomic). The per-job assertions stay: the aggregate is a cross-check of
	//! them, never a replacement.
	void poolModeAccountingIsExactWhenBothThreadsDrain()
	{
		auto poolWorker = std::make_unique<AudioEngineWorkerThread>(nullptr);
		poolWorker->start();

		constexpr int kJobs = 512;
		std::atomic<int> total{0};
		std::vector<ThreadableJob*> pointers;
		const auto jobs = makeJobs(total, kJobs, std::chrono::milliseconds{0}, &pointers);

		AudioEngineWorkerThread::fillJobQueue(pointers);
		AudioEngineWorkerThread::startAndWaitForJobs();

		const bool joined = stopWorker(*poolWorker);
		if (!joined)
		{
			poolWorker.release();
		}

		QVERIFY2(joined, "the test's own worker thread did not stop");
		int observed = 0;
		for (const auto& job : jobs)
		{
			QCOMPARE(job->runs, 1);
			observed += job->runs;
		}
		QCOMPARE(observed, kJobs);
		QCOMPARE(total.load(), kJobs);
	}

	//! A job that says it does not need processing must not be enqueued at all
	//! (ThreadableJob::requiresProcessing() is the pool's and the inline path's shared
	//! filter; a change that bypassed it would run every job every period).
	void jobsThatDoNotRequireProcessingAreNotRun()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);

		std::atomic<int> total{0};
		auto job = std::make_unique<CountingJob>(total);
		job->markDone();

		AudioEngineWorkerThread::resetJobQueue();
		AudioEngineWorkerThread::addJob(job.get());
		AudioEngineWorkerThread::startAndWaitForJobs();

		QCOMPARE(job->runs, 0);
		QCOMPARE(total.load(), 0);
	}

	//! Queue overflow must still process every job before reporting completion.
	void queueOverflowRunsEveryJob()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);

		constexpr int kJobs = static_cast<int>(AudioEngineWorkerThread::JobQueue::JOB_QUEUE_SIZE + 1);
		std::atomic<int> total{0};
		std::vector<ThreadableJob*> pointers;
		const auto jobs = makeJobs(total, kJobs, std::chrono::milliseconds{0}, &pointers);

		AudioEngineWorkerThread::fillJobQueue(pointers);
		AudioEngineWorkerThread::startAndWaitForJobs();

		for (const auto& job : jobs)
		{
			QCOMPARE(job->runs, 1);
		}
		QCOMPARE(total.load(), kJobs);
	}

	//! Queue overflow must drain a CHAIN of dependent jobs iteratively (cluster
	//! new-p15-257). A job queued while the queue is full takes the synchronous fallback;
	//! MixerChannel::processed() queues the receivers it just satisfied from inside the
	//! sender's doProcessing(), so when that fallback runs the excess job on the spot and
	//! the excess job queues another one, every link of the chain nests another process()
	//! call and the audio thread's stack follows the graph. The case is a single-threaded,
	//! deterministic observation of that nesting: no worker, no sleep, no wall clock.
	void queueOverflowDoesNotNestProcessCallsForAJobChain()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);
		// The mixer's own mode: jobs are queued while the queue is drained.
		AudioEngineWorkerThread::resetJobQueue(
			AudioEngineWorkerThread::JobQueue::OperationMode::Dynamic);

		// Fill every slot, so the chain below starts on the overflow path and stays on it:
		// m_writeIndex only grows until the next reset(), and run() never scans past the
		// queue's own size.
		static OverflowFillerJob filler;
		for (std::size_t i = 0; i < AudioEngineWorkerThread::JobQueue::JOB_QUEUE_SIZE; ++i)
		{
			AudioEngineWorkerThread::addJob(&filler);
		}

		constexpr int kLinks = 256;
		int depth = 0;
		int maxDepth = 0;
		std::vector<std::unique_ptr<ChainedOverflowJob>> chain;
		chain.reserve(kLinks);
		for (int i = 0; i < kLinks; ++i)
		{
			chain.push_back(std::make_unique<ChainedOverflowJob>(depth, maxDepth));
		}
		for (int i = 0; i + 1 < kLinks; ++i) { chain[i]->successor = chain[i + 1].get(); }

		AudioEngineWorkerThread::addJob(chain.front().get());

		// Every link runs exactly once: the fallback may not drop the work it cannot queue.
		int observed = 0;
		for (const auto& link : chain)
		{
			QCOMPARE(link->runs, 1);
			observed += link->runs;
		}
		QCOMPARE(observed, kLinks);

		// Leave the queue as the other cases expect it: drain the filler slots this case
		// took (the chain links are already complete) and clear the indices.
		AudioEngineWorkerThread::startAndWaitForJobs();
		AudioEngineWorkerThread::resetJobQueue();

		// The recursion bound is the point of the fallback: a depth that follows the
		// chain's length is the defect, one frame per link of C++ stack.
		QVERIFY2(maxDepth == 1,
			qPrintable(QStringLiteral("the queue-full fallback nested %1 process() calls for a "
				"%2-link chain; it must drain the chain iteratively, in one frame for the whole "
				"chain instead of one nested frame per link").arg(maxDepth).arg(kLinks)));
	}

	//! The fallback must stay iterative when its OWN storage is full (cluster new-p15-257,
	//! round 2). A wide fan-out fills it: one job queues more successors than the whole queue
	//! can hold, so all of them are parked in the fallback. The successor that spilled first
	//! used to be run inside the fan-out job's frame, and any successor IT queued nested one
	//! frame deeper - the same recursion the fallback exists to remove, one burst later. This
	//! case fills the queue and the entire fallback list, attaches a 128-link chain to the
	//! successor that spills first, and asserts every job ran exactly once with doProcessing
	//! never nested more than one deep. Single-threaded, no sleeps, no wall clock.
	void queueOverflowStaysShallowWhenTheFallbackListIsFull()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);
		AudioEngineWorkerThread::resetJobQueue(
			AudioEngineWorkerThread::JobQueue::OperationMode::Dynamic);

		static OverflowFillerJob filler;
		for (std::size_t i = 0; i < AudioEngineWorkerThread::JobQueue::JOB_QUEUE_SIZE; ++i)
		{
			AudioEngineWorkerThread::addJob(&filler);
		}

		// Twice the queue: the fallback's whole list (both banks), so nothing below has room
		// that this fill did not take.
		constexpr int kFanOut =
			static_cast<int>(2 * AudioEngineWorkerThread::JobQueue::JOB_QUEUE_SIZE);
		constexpr int kChainLinks = 128;
		constexpr int kSpilling = static_cast<int>(AudioEngineWorkerThread::JobQueue::JOB_QUEUE_SIZE);

		int depth = 0;
		int maxDepth = 0;
		std::vector<std::unique_ptr<ChainedOverflowJob>> fanOut;
		fanOut.reserve(kFanOut);
		for (int i = 0; i < kFanOut; ++i)
		{
			fanOut.push_back(std::make_unique<ChainedOverflowJob>(depth, maxDepth));
		}
		std::vector<std::unique_ptr<ChainedOverflowJob>> chain;
		chain.reserve(kChainLinks);
		for (int i = 0; i < kChainLinks; ++i)
		{
			chain.push_back(std::make_unique<ChainedOverflowJob>(depth, maxDepth));
		}
		for (int i = 0; i + 1 < kChainLinks; ++i) { chain[i]->successor = chain[i + 1].get(); }

		// The chain hangs off the successor that spills first once the list is full: with the
		// queue filled above, entries 1..kSpilling take the fallback's first bank and this one
		// is the first that had to be run on the spot.
		fanOut[kSpilling]->successor = chain.front().get();

		std::vector<ThreadableJob*> successors;
		successors.reserve(kFanOut);
		for (const auto& job : fanOut) { successors.push_back(job.get()); }
		FanOutOverflowJob source(depth, maxDepth, successors);

		AudioEngineWorkerThread::addJob(&source);

		// Every job runs exactly once: the fallback may not drop what it cannot queue, and the
		// fan-out plus its chain is more work than the queue and the fallback hold together.
		QCOMPARE(source.runs, 1);
		int observed = 0;
		for (const auto& job : fanOut)
		{
			QCOMPARE(job->runs, 1);
			observed += job->runs;
		}
		QCOMPARE(observed, kFanOut);
		for (const auto& link : chain)
		{
			QCOMPARE(link->runs, 1);
			observed += link->runs;
		}
		QCOMPARE(observed, kFanOut + kChainLinks);

		// Leave the queue as the other cases expect it: drain the filler slots this case took
		// (every other job is already complete) and clear the indices.
		AudioEngineWorkerThread::startAndWaitForJobs();
		AudioEngineWorkerThread::resetJobQueue();

		QVERIFY2(maxDepth == 1,
			qPrintable(QStringLiteral("a %1-job fan-out with a %2-link chain nested process() %3 "
				"calls deep; the fallback must run one job at a time even while its list is full")
				.arg(kFanOut).arg(kChainLinks).arg(maxDepth)));
	}

	//! An EXHAUSTED fallback must not let a chain follow the fan-out into the stack (cluster
	//! new-p15-257, round 2). The previous case leaves the fallback room by draining what it
	//! parked; this one does not: the fan-out fills the queue and the whole fallback list and
	//! then queues the chain head from the same frame, so the last push has no slot at all.
	//! The fallback may run pending work to make room, but the depth must stay a constant -
	//! it may not grow with the chain the way it did before (measured: 130 frames for 128
	//! links). Single-threaded, no sleeps, no wall clock.
	void queueOverflowBoundsTheNestingWhenTheFallbackListIsExhausted()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);
		AudioEngineWorkerThread::resetJobQueue(
			AudioEngineWorkerThread::JobQueue::OperationMode::Dynamic);

		static OverflowFillerJob filler;
		for (std::size_t i = 0; i < AudioEngineWorkerThread::JobQueue::JOB_QUEUE_SIZE; ++i)
		{
			AudioEngineWorkerThread::addJob(&filler);
		}

		constexpr int kFanOut =
			static_cast<int>(2 * AudioEngineWorkerThread::JobQueue::JOB_QUEUE_SIZE);
		constexpr int kChainLinks = 128;

		int depth = 0;
		int maxDepth = 0;
		std::vector<std::unique_ptr<ChainedOverflowJob>> fanOut;
		fanOut.reserve(kFanOut);
		for (int i = 0; i < kFanOut; ++i)
		{
			fanOut.push_back(std::make_unique<ChainedOverflowJob>(depth, maxDepth));
		}
		std::vector<std::unique_ptr<ChainedOverflowJob>> chain;
		chain.reserve(kChainLinks);
		for (int i = 0; i < kChainLinks; ++i)
		{
			chain.push_back(std::make_unique<ChainedOverflowJob>(depth, maxDepth));
		}
		for (int i = 0; i + 1 < kChainLinks; ++i) { chain[i]->successor = chain[i + 1].get(); }

		std::vector<ThreadableJob*> successors;
		successors.reserve(kFanOut);
		for (const auto& job : fanOut) { successors.push_back(job.get()); }
		FanOutOverflowJob source(depth, maxDepth, successors);
		// The chain is queued by the frame that just filled the fallback: no parked entry is
		// popped first, so this is the exhausted path.
		source.trailing = chain.front().get();

		AudioEngineWorkerThread::addJob(&source);

		QCOMPARE(source.runs, 1);
		int observed = 0;
		for (const auto& job : fanOut)
		{
			QCOMPARE(job->runs, 1);
			observed += job->runs;
		}
		for (const auto& link : chain)
		{
			QCOMPARE(link->runs, 1);
			observed += link->runs;
		}
		QCOMPARE(observed, kFanOut + kChainLinks);

		AudioEngineWorkerThread::startAndWaitForJobs();
		AudioEngineWorkerThread::resetJobQueue();

		// Two frames at most: the job run to make room, plus the caller's. What may not happen
		// is a depth that follows the chain - that is the stack growth this fallback exists to
		// remove.
		QVERIFY2(maxDepth <= 2,
			qPrintable(QStringLiteral("an exhausted fallback with a %1-job fan-out and a "
				"%2-link chain nested process() %3 calls deep; the depth must not follow the "
				"chain").arg(kFanOut).arg(kChainLinks).arg(maxDepth)));
	}

private:
	std::unique_ptr<AudioEngineWorkerThread> m_poolWorker;
};

QTEST_GUILESS_MAIN(RenderJobQueueTest)
#include "RenderJobQueueTest.moc"
