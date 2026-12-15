/*
 * WasmWorkerPoolTest.cpp - CODE-5: the shared worker pool, its wake-ups, and
 *                          the deterministic offline render (feature row 73)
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * WHAT THIS PROVES, and how it avoids proving nothing:
 *
 *  * the pool is SHARED and BOUNDED: three workers are hosted at once and the
 *    process still runs laneCount() lanes, not three threads.
 *  * a queued block is picked up by a WAKE-UP, not a poll tick: with every lane
 *    parked, a submit() makes the pool report a wake-up and the block comes
 *    back through collect() - the counters in the pool, not a sleep, are what
 *    the assertion is made on.
 *  * the offline render is DETERMINISTIC WITHIN A MEASURED TOLERANCE. This
 *    project has a recorded render non-determinism (docs/RENDER-DETERMINISM.md:
 *    period-boundary differences, up to one frame of start jitter, and two
 *    bundled projects that still differ run to run), so a test may not use
 *    byte identity or a fixed threshold. renderOffline() renders the same input
 *    twice on the inline control path to MEASURE this build's run-to-run floor
 *    in the same call, renders it three times through the pool as the subject,
 *    and the assertion is `subject <= floor` in both differing frames and
 *    largest absolute difference.
 *  * the comparator CAN fail: compareRenders() is required to report a
 *    one-sample perturbation, and a floor of zero is required NOT to cover a
 *    real difference. Without those two the verdict "deterministic" would be
 *    the answer of a function that always says yes.
 *
 * The subject module is modules/wasm/gain.wasm (built into WASM_MODULE_DIR):
 * stereo, out[i] = in[i] * host_get_param(0), and the render drives parameter 0
 * with 0.5 - so a correct render is 0.5 * the stimulus and a render that dropped
 * a block or served one twice is visible in the samples.
 */

#include <QtTest>

#include <QFileInfo>
#include <QTemporaryDir>
#include <QTemporaryFile>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "../core/PortableSync.h"

#include "WasmOfflineRender.h"
#include "WasmSandbox.h"
#include "WasmWorker.h"
#include "WasmWorkerPool.h"

#ifndef WASM_MODULE_DIR
#define WASM_MODULE_DIR ""
#endif

namespace lmms::wasm
{

namespace
{
constexpr std::uint32_t TestFrames = 8192;
constexpr std::uint32_t TestBlockFrames = 256;
constexpr float TestSampleRate = 48000.0f;
//! What the render drives host_get_param(0) with (WasmOfflineRender.cpp).
constexpr float RenderParam0 = 0.5f;
constexpr float StimulusGain = 0.25f;

struct AudioEndpointRaceProbe
{
	std::atomic<bool> stopReturned{false};
	std::atomic<std::uint64_t> entries{0};
	std::atomic<std::uint64_t> entriesAfterStop{0};
};

void observeAudioEndpointEntry(void* context)
{
	auto& probe = *static_cast<AudioEndpointRaceProbe*>(context);
	probe.entries.fetch_add(1, std::memory_order_relaxed);
	if (probe.stopReturned.load(std::memory_order_acquire))
	{
		probe.entriesAfterStop.fetch_add(1, std::memory_order_relaxed);
	}
}

//! The stimulus: a rising ramp inside every block, scaled by a per-block level,
//! so no two blocks carry the same samples. A block that was dropped, served
//! twice or overwritten by the one before it is then a displaced sample at every
//! frame of the moved block. A pattern that repeats in every block cannot show
//! that: swapping two of them leaves the samples identical, which is what the old
//! comment here claimed was visible (the sequencing test holds this).
std::vector<float> stimulus(std::uint32_t frames, float scale = StimulusGain)
{
	const std::uint32_t blocks = (frames + TestBlockFrames - 1) / TestBlockFrames;
	std::vector<float> out(frames, 0.0f);
	for (std::uint32_t i = 0; i < frames; ++i)
	{
		const std::uint32_t block = i / TestBlockFrames;
		const std::uint32_t within = i % TestBlockFrames;
		const float step = static_cast<float>(within + 1) / static_cast<float>(TestBlockFrames + 1);
		const float level = static_cast<float>(block + 1) / static_cast<float>(blocks + 1);
		out[i] = scale * step * level;
	}
	return out;
}

//! The WHOLE output sequence, not a stride through it: every frame of \p run must
//! be RenderParam0 * \p input. Empty when it is; otherwise one line naming the
//! first frame that is not, so a block that was dropped, served twice or
//! overwritten by the one before it - a displaced sample - is reported where it
//! happens. A sample that is not within
//! 1e-6 of the input is reported, and that includes a NaN, which no ordered
//! comparison accepts.
QString firstDisplacedFrame(const OfflineRender& run, const std::vector<float>& input,
	std::uint32_t frames)
{
	if (run.output.size() != frames)
	{
		return QStringLiteral("the render is %1 frames long, not %2")
			.arg(static_cast<qulonglong>(run.output.size()))
			.arg(frames);
	}
	for (std::uint32_t frame = 0; frame < frames; ++frame)
	{
		const float expected = RenderParam0 * input[frame];
		// The negation of the comparison the stride loop asserted
		// (`fabs(...) < 1e-6f`), never `fabs(...) >= 1e-6f`: a NaN makes both
		// ordered comparisons false, so `>=` would report a NaN output as a
		// match and weaken the assertion it replaced.
		if (!(std::fabs(run.output[frame] - expected) < 1e-6f))
		{
			return QStringLiteral("frame %1 (block %2, offset %3) is %4, not %5")
				.arg(frame)
				.arg(frame / TestBlockFrames)
				.arg(frame % TestBlockFrames)
				.arg(run.output[frame])
				.arg(expected);
		}
	}
	return QString();
}

bool writeMemoryGrowthModule(QTemporaryFile& file)
{
	std::vector<std::uint8_t> bytes;
	std::string error;
	static constexpr char wat[] = R"WAT((module
	(memory (export "memory") 1)
	(global (export "channels") i32 (i32.const 2))
	(func (export "process") (param $in i32) (param $out i32)
		(param $frames i32) (param $sample_rate f32) (result i32)
		(i32.store (i32.const 8192) (i32.const 1))
		(f32.store (local.get $out) (f32.const 42))
		(drop (memory.grow (i32.const 1)))
		(f32.store (i32.add (local.get $out) (i32.const 4)) (f32.const 7))
		(i32.const 0))))WAT";
	return WasmSandbox::assembleWat(wat, bytes, error) && file.open()
		&& file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()))
			== static_cast<qint64>(bytes.size())
		&& file.flush();
}

//! A module whose growth request fails (memory.grow answers -1: one page plus
//! 65536 is past the 4 GiB limit) and which then stores past its memory, so
//! the call traps. The host must report that as a failed render.
bool writeInvalidGrowthModule(QTemporaryFile& file)
{
	std::vector<std::uint8_t> bytes;
	std::string error;
	static constexpr char wat[] = R"WAT((module
	(memory (export "memory") 1)
	(global (export "channels") i32 (i32.const 1))
	(func (export "process") (param $in i32) (param $out i32)
		(param $frames i32) (param $sample_rate f32) (result i32)
		(if (i32.eq (memory.grow (i32.const 65536)) (i32.const -1))
			(then (f32.store (i32.const 2147483640) (f32.const 1))))
		(i32.const 0))))WAT";
	return WasmSandbox::assembleWat(wat, bytes, error) && file.open()
		&& file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()))
			== static_cast<qint64>(bytes.size())
		&& file.flush();
}

//! What the host sees of linear memory, gated on the module's own progress:
//! the growth module stores 1 at kProcessMarker as soon as process() starts.
//! Before that the host gets a private buffer (the "old mapping"); afterwards
//! it gets what `afterProcess` says. A host that keeps the pointer it took
//! before the call therefore reads the private buffer, not what the module
//! wrote.
constexpr std::size_t ProcessMarkerOffset = 8192;

struct ProcessGatedView
{
	enum class After { Real, Shrunk, Null };

	std::array<std::uint8_t, 4096> staleView{};
	After afterProcess = After::Real;
	std::atomic<int> staleHandouts{0};
	std::atomic<int> postProcessQueries{0};
};

void gateMemoryView(void* context, bool dataQuery, std::uint8_t*& data, std::size_t& size)
{
	auto& view = *static_cast<ProcessGatedView*>(context);
	if (data == nullptr || size <= ProcessMarkerOffset + sizeof(std::int32_t))
	{
		return;
	}
	std::int32_t marker = 0;
	std::memcpy(&marker, data + ProcessMarkerOffset, sizeof(marker));
	if (marker == 0)
	{
		if (dataQuery)
		{
			view.staleHandouts.fetch_add(1, std::memory_order_relaxed);
			data = view.staleView.data();
			size = view.staleView.size();
		}
		return;
	}
	view.postProcessQueries.fetch_add(1, std::memory_order_relaxed);
	if (view.afterProcess == ProcessGatedView::After::Shrunk)
	{
		size = 1;
	}
	else if (view.afterProcess == ProcessGatedView::After::Null && dataQuery)
	{
		data = nullptr;
	}
}

struct ClearMemoryViewHook
{
	~ClearMemoryViewHook() { WasmSandbox::setMemoryViewTestHook(nullptr, nullptr); }
};

//! Queue \p count blocks on \p worker, all of them before any lane looks:
//! WasmWorker::slotCount slots means one drain has that many blocks to run.
bool queueBlocks(WasmWorker& worker, std::uint32_t count)
{
	std::vector<SampleFrame> input(TestBlockFrames, SampleFrame(0.25f, -0.25f));
	for (std::uint32_t block = 0; block < count; ++block)
	{
		// The worker's own default rate: no re-instantiation inside the drain.
		if (!worker.submit(input.data(), TestBlockFrames, 44100.0f)) { return false; }
	}
	return true;
}

bool writeLoggingModule(QTemporaryFile& file)
{
	std::vector<std::uint8_t> bytes;
	std::string error;
	static constexpr char wat[] = R"WAT((module
	(import "env" "host_log" (func $host_log (param i32 i32)))
	(memory (export "memory") 1)
	(data (i32.const 1024) "lane-log")
	(func (export "process") (param $in i32) (param $out i32)
		(param $frames i32) (param $sample_rate f32) (result i32)
		(i32.const 1024)
		(i32.const 8)
		(call $host_log)
		(i32.const 0))))WAT";
	return WasmSandbox::assembleWat(wat, bytes, error) && file.open()
		&& file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()))
			== static_cast<qint64>(bytes.size())
		&& file.flush();
}

struct RelocatedMemoryView
{
	std::array<std::uint8_t, 4096> hostView{};
	bool firstDataQuery = true;
};

//! The first host data query sees a private host view; every later one sees the
//! sandbox's real linear memory. A host that keeps the first pointer therefore
//! reads (and writes) the wrong bytes after the module has run.
void relocateMemoryView(void* context, bool dataQuery, std::uint8_t*& data,
	std::size_t& size)
{
	auto& view = *static_cast<RelocatedMemoryView*>(context);
	if (!dataQuery || !view.firstDataQuery)
	{
		return;
	}
	view.firstDataQuery = false;
	data = view.hostView.data();
	size = view.hostView.size();
}

class MovingMemorySandbox
{
public:
	MovingMemorySandbox() : m_memory(std::make_unique<std::uint8_t[]>(4)) {}

	std::uint8_t* memoryData() { return m_memory.get(); }
	std::size_t memorySize() const { return m_size; }

	CallResult callProcess(std::uint32_t, std::uint32_t, std::uint32_t, float)
	{
		const std::size_t newSize = m_size * 2;
		auto moved = std::make_unique<std::uint8_t[]>(newSize);
		std::copy_n(m_memory.get(), m_size, moved.get());
		m_previous = std::move(m_memory);
		m_memory = std::move(moved);
		m_size = newSize;
		CallResult result;
		result.status = CallResult::Status::Ok;
		return result;
	}

private:
	std::unique_ptr<std::uint8_t[]> m_memory;
	std::unique_ptr<std::uint8_t[]> m_previous;
	std::size_t m_size = 4;
};
} // namespace

class WasmWorkerPoolTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void testEveryLaneCanReachTheOnlyRegisteredWorker();
	void testPoolCountsEveryQueuedBlockOfOneDrain();
	void testPoolCountsNoBlockForALoadOnlyPass();
	void testPoolIsSharedAndBounded();
	void testAQueuedBlockIsPickedUpByAWakeUp();
	void testStopWaitsForAudioEndpointsToQuiesce();
	void testStopFreesSlotsTheLaneLeftInFlight();
	void testEntryRacesWithStopWithoutPostStopEndpointUse();
	void testRemovalWaitsForLoadedWorkerReaders();
	void testConcurrentHostLogSnapshotsAreBoundedAndConsistent();
	void testTakeLogSurvivesStopThroughTheLaneSnapshot();
	void testMemoryRefreshReacquiresMovedPointer();
	void testWasmWorkerRefreshesMemoryAfterGrowth();
	void testWasmWorkerReacquiresRelocatedHostView();
	void testOfflineRenderRefreshesMemoryAfterGrowth();
	void testOfflineRenderReadsTheRefreshedViewNotTheOneTakenBeforeProcess();
	void testOfflineRenderFailsWhenTheViewIsInvalidAfterProcess_data();
	void testOfflineRenderFailsWhenTheViewIsInvalidAfterProcess();
	void testOfflineRenderReportsAFailedGrowthTrapAsAFailedRender();
	void testOfflineRenderIsDeterministicWithinTheMeasuredFloor();
	void testComparatorDetectsADifference();
	void testADifferentStimulusRendersDifferently();
	void testTheFullSequenceCheckReportsASequencingFault();
	void testTheFullSequenceCheckReportsNaNSamples();

private:
	std::string m_module;
};

void WasmWorkerPoolTest::initTestCase()
{
	const QString path = QStringLiteral(WASM_MODULE_DIR) + QStringLiteral("/gain.wasm");
	if (!QFileInfo::exists(path))
	{
		QSKIP("no assembled module: build the wasm-modules target (modules/wasm/gain.wat)");
	}
	m_module = path.toStdString();
}

// A wake-one post can select any parked lane. Even with just slot zero occupied,
// each lane must be able to load that module; rotating through unused capacity
// instead of the active prefix can leave the only capable lane asleep forever.
void WasmWorkerPoolTest::testEveryLaneCanReachTheOnlyRegisteredWorker()
{
	WasmWorkerPool pool;
	pool.shutdown(); // Drive individual lanes deterministically, without racing pool threads.
	for (std::size_t lane = 0; lane < WasmWorkerPool::maxLanes; ++lane)
	{
		WasmWorker worker;
		worker.m_modulePath = m_module;
		worker.m_state.store(WasmWorker::State::Loading);
		pool.m_workers[0].store(&worker);
		pool.m_workerCount.store(1);
		const bool drained = pool.drainOnce(lane);
		pool.m_workers[0].store(nullptr);
		pool.m_workerCount.store(0);
		QVERIFY2(drained, qPrintable(QStringLiteral("lane %1 missed the only worker").arg(lane)));
		QVERIFY2(worker.isReady(), worker.m_lastError.c_str());
	}
}

// The pool's `blocks` counter is the documented "number of queued blocks the
// lanes processed" (WasmWorkerPool.h), but one lane pass runs EVERY block
// queued for that worker (WasmWorker::drainOnLane). Counting the pass instead
// of the blocks undercounts a full drain to one.
void WasmWorkerPoolTest::testPoolCountsEveryQueuedBlockOfOneDrain()
{
	WasmWorkerPool pool;
	pool.shutdown(); // Drive one lane by hand: no pool threads, no timing.
	WasmWorker worker;
	worker.m_modulePath = m_module;
	worker.m_state.store(WasmWorker::State::Loading);
	// start() opens the audio endpoints; a hand-registered worker needs it too,
	// because submit() takes an endpoint pin.
	worker.openAudioEndpoints();
	pool.m_workers[0].store(&worker);
	pool.m_workerCount.store(1);

	// Loading the module is work, and it is not a queued block (the load-only
	// case is testPoolCountsNoBlockForALoadOnlyPass).
	QVERIFY(pool.drainOnce(0));
	QVERIFY2(queueBlocks(worker, static_cast<std::uint32_t>(WasmWorker::slotCount)),
		"the worker refused a block");
	const WasmWorkerPool::Stats before = pool.stats();
	QVERIFY(pool.drainOnce(0));
	const WasmWorkerPool::Stats after = pool.stats();
	QCOMPARE(worker.processedBlocks(), static_cast<std::uint64_t>(WasmWorker::slotCount));
	// One pass; every block it ran is counted.
	QCOMPARE(after.lanePasses - before.lanePasses, std::uint64_t{1});
	QCOMPARE(after.blocks - before.blocks, static_cast<std::uint64_t>(WasmWorker::slotCount));

	pool.m_workers[0].store(nullptr);
	pool.m_workerCount.store(0);
}

void WasmWorkerPoolTest::testPoolCountsNoBlockForALoadOnlyPass()
{
	WasmWorkerPool pool;
	pool.shutdown();
	QTemporaryDir missingModule;
	QVERIFY(missingModule.isValid());
	WasmWorker worker;
	worker.m_modulePath = QDir(missingModule.path()).filePath(QStringLiteral("missing.wasm")).toStdString();
	worker.m_state.store(WasmWorker::State::Loading);
	pool.m_workers[0].store(&worker);
	pool.m_workerCount.store(1);

	// The load ran and failed: that is a pass with work, and no queued block.
	QVERIFY(pool.drainOnce(0));
	QCOMPARE(static_cast<int>(worker.state()), static_cast<int>(WasmWorker::State::Failed));
	QCOMPARE(pool.stats().blocks, std::uint64_t{0});
	// Nothing left to do: no pass, and still no block.
	QVERIFY(!pool.drainOnce(0));
	QCOMPARE(pool.stats().blocks, std::uint64_t{0});

	pool.m_workers[0].store(nullptr);
	pool.m_workerCount.store(0);
}

void WasmWorkerPoolTest::testPoolIsSharedAndBounded()
{
	const std::size_t lanes = WasmWorkerPool::laneCount();
	QVERIFY2(lanes >= 1, "the pool must run at least one lane");
	QVERIFY2(lanes <= WasmWorkerPool::maxLanes, "the pool must stay within its lane bound");

	// Three modules hosted at once, one pool: this is the property that costs
	// the process one set of threads instead of one thread per module.
	std::vector<std::unique_ptr<WasmWorker>> workers;
	for (int i = 0; i < 3; ++i)
	{
		auto worker = std::make_unique<WasmWorker>();
		std::string error;
		QVERIFY2(worker->start(m_module, error), error.c_str());
		QVERIFY(worker->isReady());
		workers.push_back(std::move(worker));
	}
	const WasmWorkerPool::Stats stats = WasmWorkerPool::instance().stats();
	QCOMPARE(stats.workers, std::size_t{3});
	QVERIFY2(stats.lanes <= WasmWorkerPool::maxLanes,
		qPrintable(QStringLiteral("lanes %1 (max %2)").arg(stats.lanes).arg(WasmWorkerPool::maxLanes)));
	qInfo("MEASURED %llu hosted workers on %llu shared lane(s) (pool bound %zu)",
		static_cast<unsigned long long>(stats.workers),
		static_cast<unsigned long long>(stats.lanes), WasmWorkerPool::maxLanes);

	for (auto& worker : workers) { worker->stop(); }
	QCOMPARE(WasmWorkerPool::instance().stats().workers, std::size_t{0});
}

void WasmWorkerPoolTest::testAQueuedBlockIsPickedUpByAWakeUp()
{
	WasmWorker worker;
	std::string error;
	QVERIFY2(worker.start(m_module, error), error.c_str());
	QVERIFY(worker.isReady());
	// the same convention every render uses: parameter 0 is the gain
	worker.setParam(0, RenderParam0);

	std::vector<SampleFrame> input(TestBlockFrames);
	std::vector<SampleFrame> output(TestBlockFrames);
	for (std::uint32_t i = 0; i < TestBlockFrames; ++i)
	{
		input[i][0] = 0.25f;
		input[i][1] = 0.25f;
		output[i][0] = -1.0f;
		output[i][1] = -1.0f;
	}

	// Let every lane go to sleep first: the point of the next submit() is that
	// it WAKES one rather than waiting for a timer.
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	const WasmWorkerPool::Stats before = WasmWorkerPool::instance().stats();

	QVERIFY2(worker.submit(input.data(), TestBlockFrames, TestSampleRate),
		"the worker refused the first block");
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(output.data(), TestBlockFrames));

	const WasmWorkerPool::Stats after = WasmWorkerPool::instance().stats();
	QVERIFY2(after.wakeups > before.wakeups,
		qPrintable(QStringLiteral("a parked lane was not woken (wakeups %1 -> %2, suppressed %3)")
					   .arg(before.wakeups)
					   .arg(after.wakeups)
					   .arg(after.wakesSuppressed)));
	QVERIFY2(after.parks > before.parks || after.parks > 0,
		"no lane ever parked, so the wake-up path was not the one exercised");
	QVERIFY(after.blocks > before.blocks);
	qInfo("MEASURED wake-ups %llu (suppressed %llu), parks %llu, blocks %llu",
		static_cast<unsigned long long>(after.wakeups),
		static_cast<unsigned long long>(after.wakesSuppressed),
		static_cast<unsigned long long>(after.parks),
		static_cast<unsigned long long>(after.blocks));

	for (std::uint32_t i = 0; i < TestBlockFrames; ++i)
	{
		QVERIFY2(std::fabs(output[i][0] - 0.25f * RenderParam0) < 1e-6f,
			qPrintable(QStringLiteral("frame %1 is %2, not %3")
						   .arg(i)
						   .arg(output[i][0])
						   .arg(0.25f * RenderParam0)));
	}
	worker.stop();
}

void WasmWorkerPoolTest::testStopWaitsForAudioEndpointsToQuiesce()
{
	WasmWorker worker;
	std::string error;
	QVERIFY2(worker.start(m_module, error), error.c_str());
	QVERIFY(worker.beginAudioEndpoint());

	testsupport::BinarySemaphore stopped{0};
	std::thread stopper([&] {
		worker.stop();
		stopped.release();
	});
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	while (!worker.audioEndpointsClosed()
		&& std::chrono::steady_clock::now() < deadline)
	{
		std::this_thread::yield();
	}
	const bool stopClosedEndpoints = worker.audioEndpointsClosed();
	const bool completedWhilePinned = stopped.try_acquire_for(std::chrono::milliseconds(250));
	worker.endAudioEndpoint();
	const bool completed = completedWhilePinned
		|| stopped.try_acquire_for(std::chrono::seconds(5));
	stopper.join();

	QVERIFY2(stopClosedEndpoints, "stop did not close the audio endpoints");
	QVERIFY2(completed, "stop did not finish after the audio endpoint was released");
	QVERIFY2(!completedWhilePinned,
		"stop took over the SPSC queues while an audio endpoint was still pinned");
}

void WasmWorkerPoolTest::testStopFreesSlotsTheLaneLeftInFlight()
{
	WasmWorker worker;
	std::string error;
	QVERIFY2(worker.start(m_module, error), error.c_str());

	// drainOnLane() gives up pushing a result when m_stop is observed, leaving
	// the slot Done but in neither queue. stop() must still free it, or a
	// restart starts with fewer usable slots and eventually drops every block.
	QVERIFY(worker.m_slots[2].state.load(std::memory_order_acquire) == WasmWorker::SlotState::Free);
	worker.m_slots[2].frames = 2;
	worker.m_slots[2].state.store(WasmWorker::SlotState::Done, std::memory_order_release);

	worker.stop();

	for (const WasmWorker::Slot& slot : worker.m_slots)
	{
		QVERIFY2(slot.state.load(std::memory_order_acquire) == WasmWorker::SlotState::Free,
			"stop left a slot in flight, so a restart inherits it");
		QCOMPARE(slot.frames, std::uint32_t{0});
	}
}

void WasmWorkerPoolTest::testEntryRacesWithStopWithoutPostStopEndpointUse()
{
	constexpr int StopRaces = 100000;
	WasmWorker worker;
	AudioEndpointRaceProbe probe;
	worker.setAudioEndpointEntryTestHook(&observeAudioEndpointEntry, &probe);
	testsupport::Barrier phase(3);

	std::thread endpoint([&] {
		for (int race = 0; race < StopRaces; ++race)
		{
			phase.arrive_and_wait();
			worker.submit(nullptr, 0, TestSampleRate);
			worker.collect(nullptr, 0);
			phase.arrive_and_wait();
		}
	});
	std::thread stopper([&] {
		for (int race = 0; race < StopRaces; ++race)
		{
			phase.arrive_and_wait();
			worker.stop();
			probe.stopReturned.store(true, std::memory_order_release);
			phase.arrive_and_wait();
		}
	});

	for (int race = 0; race < StopRaces; ++race)
	{
		worker.openAudioEndpoints();
		probe.stopReturned.store(false, std::memory_order_relaxed);
		phase.arrive_and_wait();
		phase.arrive_and_wait();
	}
	endpoint.join();
	stopper.join();
	worker.setAudioEndpointEntryTestHook(nullptr, nullptr);

	const std::uint64_t lateEntries = probe.entriesAfterStop.load(std::memory_order_relaxed);
	const std::uint64_t entered = probe.entries.load(std::memory_order_relaxed);
	const std::uint64_t attempts = 2 * static_cast<std::uint64_t>(StopRaces);
	const double failureRate = 100.0 * static_cast<double>(lateEntries)
		/ static_cast<double>(attempts);
	qInfo("MEASURED %llu entry attempts, %llu accepted pins, %llu after stop returned "
		"across %d stop races (%.6f%% late-entry rate)",
		static_cast<unsigned long long>(attempts),
		static_cast<unsigned long long>(entered),
		static_cast<unsigned long long>(lateEntries), StopRaces, failureRate);
	QCOMPARE(lateEntries, std::uint64_t{0});
}

void WasmWorkerPoolTest::testRemovalWaitsForLoadedWorkerReaders()
{
	WasmWorker worker;
	WasmWorkerPool& pool = WasmWorkerPool::instance();
	QVERIFY(pool.addWorker(&worker));
	std::size_t slot = WasmWorkerPool::maxWorkers;
	for (std::size_t i = 0; i < WasmWorkerPool::maxWorkers; ++i)
	{
		if (pool.m_workers[i].load(std::memory_order_seq_cst) == &worker)
		{
			slot = i;
			break;
		}
	}
	QVERIFY(slot < WasmWorkerPool::maxWorkers);
	QCOMPARE(pool.acquireWorker(slot), &worker);

	testsupport::BinarySemaphore removed{0};
	std::thread remover([&] {
		pool.removeWorker(&worker);
		removed.release();
	});
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	while (pool.m_workers[slot].load(std::memory_order_seq_cst) != nullptr
		&& std::chrono::steady_clock::now() < deadline)
	{
		std::this_thread::yield();
	}
	const bool pointerUnpublished = pool.m_workers[slot].load(std::memory_order_seq_cst) == nullptr;
	const bool removedWhileReaderHeld = removed.try_acquire_for(std::chrono::milliseconds(250));
	pool.releaseWorker(slot);
	const bool removalCompleted = removedWhileReaderHeld
		|| removed.try_acquire_for(std::chrono::seconds(5));
	remover.join();

	QVERIFY2(pointerUnpublished, "removeWorker did not unpublish the worker");
	QVERIFY2(removalCompleted, "removeWorker did not finish after the lane reader released");
	QVERIFY2(!removedWhileReaderHeld,
		"removeWorker returned while a lane still held its raw worker pointer");
	QCOMPARE(pool.stats().workers, std::uint64_t{0});
}

void WasmWorkerPoolTest::testWasmWorkerRefreshesMemoryAfterGrowth()
{
	QTemporaryFile module;
	QVERIFY(writeMemoryGrowthModule(module));
	WasmWorker worker;
	std::string error;
	QVERIFY2(worker.start(module.fileName().toStdString(), error), error.c_str());

	const std::array<SampleFrame, 2> input{SampleFrame(0.0f, 0.0f), SampleFrame(0.0f, 0.0f)};
	std::array<SampleFrame, 2> output{};
	QVERIFY(worker.submit(input.data(), static_cast<std::uint32_t>(input.size()), TestSampleRate));
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(output.data(), static_cast<std::uint32_t>(output.size())));
	QCOMPARE(output[0][0], 42.0f);
	QCOMPARE(output[1][0], 7.0f);
	QCOMPARE(output[0][1], 42.0f);
	QCOMPARE(output[1][1], 7.0f);
	worker.stop();
}

void WasmWorkerPoolTest::testWasmWorkerReacquiresRelocatedHostView()
{
	QTemporaryFile module;
	QVERIFY(writeMemoryGrowthModule(module));
	WasmWorker worker;
	std::string error;
	QVERIFY2(worker.start(module.fileName().toStdString(), error), error.c_str());

	RelocatedMemoryView view;
	WasmSandbox::setMemoryViewTestHook(&relocateMemoryView, &view);
	struct ClearHook
	{
		~ClearHook() { WasmSandbox::setMemoryViewTestHook(nullptr, nullptr); }
	} clearHook;

	// The first data query returns a private host view; the module still writes
	// its real linear memory. A host that reuses the first pointer reads zeros,
	// while reacquiring the memory after process() reads 42 and 7.
	const std::array<SampleFrame, 2> input{SampleFrame(0.0f, 0.0f), SampleFrame(0.0f, 0.0f)};
	std::array<SampleFrame, 2> output{};
	QVERIFY(worker.submit(input.data(), static_cast<std::uint32_t>(input.size()), TestSampleRate));
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(output.data(), static_cast<std::uint32_t>(output.size())));
	QCOMPARE(output[0][0], 42.0f);
	QCOMPARE(output[1][0], 7.0f);
	QCOMPARE(output[0][1], 42.0f);
	QCOMPARE(output[1][1], 7.0f);
	worker.stop();
}

void WasmWorkerPoolTest::testConcurrentHostLogSnapshotsAreBoundedAndConsistent()
{
	constexpr std::size_t LogBytes = 4095;
	constexpr std::uint32_t Blocks = 2500;
	const std::string wat =
		"(module\n"
		" (import \"env\" \"host_log\" (func $host_log (param i32 i32)))\n"
		" (memory (export \"memory\") 1)\n"
		" (global $toggle (mut i32) (i32.const 0))\n"
		" (data (i32.const 1024) \"" + std::string(LogBytes, 'A') + "\")\n"
		" (data (i32.const 8192) \"" + std::string(LogBytes, 'B') + "\")\n"
		" (func (export \"process\") (param i32 i32 i32 f32) (result i32)\n"
		"  global.get $toggle\n"
		"  if (result i32)\n"
		"   i32.const 8192\n"
		"  else\n"
		"   i32.const 1024\n"
		"  end\n"
		"  i32.const 4095\n"
		"  call $host_log\n"
		"  global.get $toggle\n"
		"  i32.eqz\n"
		"  global.set $toggle\n"
		"  i32.const 0))";
	std::vector<std::uint8_t> bytes;
	std::string error;
	QVERIFY2(WasmSandbox::assembleWat(wat, bytes, error), error.c_str());

	QTemporaryFile module;
	QVERIFY(module.open());
	QCOMPARE(module.write(reinterpret_cast<const char*>(bytes.data()),
		static_cast<qint64>(bytes.size())), static_cast<qint64>(bytes.size()));
	QVERIFY(module.flush());

	WasmWorker worker;
	QVERIFY2(worker.start(module.fileName().toStdString(), error), error.c_str());
	std::vector<SampleFrame> input(32, SampleFrame(0.25f, -0.25f));
	std::vector<SampleFrame> output(input.size());
	// The first block can reinstantiate the sandbox at its selected rate. Do
	// that before the concurrent reader starts so this slot measures log-buffer
	// synchronization while the same module instance is actively logging.
	QVERIFY(worker.submit(input.data(), static_cast<std::uint32_t>(input.size()), TestSampleRate));
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(output.data(), static_cast<std::uint32_t>(output.size())));
	std::atomic<bool> readerReady{false};
	std::atomic<bool> writerDone{false};
	std::atomic<std::uint64_t> snapshots{0};
	std::atomic<std::uint64_t> invalidSnapshots{0};
	const auto observe = [&](const std::string& log) {
		if (log.empty()) { return; }
		snapshots.fetch_add(1, std::memory_order_relaxed);
		if (log.size() != LogBytes || (log.front() != 'A' && log.front() != 'B') ||
			!std::all_of(log.begin(), log.end(), [&](char character) { return character == log.front(); }))
		{
			invalidSnapshots.fetch_add(1, std::memory_order_relaxed);
		}
	};
	std::thread reader([&] {
		readerReady.store(true, std::memory_order_release);
		while (!writerDone.load(std::memory_order_acquire))
		{
			observe(worker.takeLog());
			std::this_thread::yield();
		}
	});
	while (!readerReady.load(std::memory_order_acquire)) { std::this_thread::yield(); }

	bool allBlocksProcessed = true;
	for (std::uint32_t block = 0; block < Blocks; ++block)
	{
		if (!worker.submit(input.data(), static_cast<std::uint32_t>(input.size()), TestSampleRate) ||
			!worker.waitForIdle(5000) ||
			!worker.collect(output.data(), static_cast<std::uint32_t>(output.size())))
		{
			allBlocksProcessed = false;
			break;
		}
	}
	writerDone.store(true, std::memory_order_release);
	reader.join();
	observe(worker.takeLog());

	QVERIFY2(allBlocksProcessed, "the worker stalled while host_log snapshots were being read");
	QCOMPARE(worker.processedBlocks(), static_cast<std::uint64_t>(Blocks + 1));
	QVERIFY(snapshots.load(std::memory_order_relaxed) > 0);
	QCOMPARE(invalidSnapshots.load(std::memory_order_relaxed), std::uint64_t{0});
	QVERIFY(worker.isReady());
	qInfo("WASM log stress: %llu bounded snapshots, %llu worker blocks, %llu invalid snapshots",
		static_cast<unsigned long long>(snapshots.load(std::memory_order_relaxed)),
		static_cast<unsigned long long>(worker.processedBlocks()),
		static_cast<unsigned long long>(invalidSnapshots.load(std::memory_order_relaxed)));
	worker.stop();
}

void WasmWorkerPoolTest::testTakeLogSurvivesStopThroughTheLaneSnapshot()
{
	QTemporaryFile module;
	QVERIFY(writeLoggingModule(module));
	WasmWorker worker;
	std::string error;
	QVERIFY2(worker.start(module.fileName().toStdString(), error), error.c_str());

	const std::array<SampleFrame, 2> input{SampleFrame(0.25f, -0.25f), SampleFrame(0.5f, -0.5f)};
	std::array<SampleFrame, 2> output{};
	QVERIFY(worker.submit(input.data(), static_cast<std::uint32_t>(input.size()), TestSampleRate));
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(output.data(), static_cast<std::uint32_t>(output.size())));

	// The lane moves host_log() output into the worker-owned snapshot, so the
	// control thread can still read the last message after stop() has destroyed
	// the sandbox. takeLog() must not dereference m_sandbox at all.
	worker.stop();
	QCOMPARE(worker.takeLog(), std::string("lane-log"));
	QCOMPARE(worker.takeLog(), std::string());
}

void WasmWorkerPoolTest::testMemoryRefreshReacquiresMovedPointer()
{
	MovingMemorySandbox sandbox;
	std::uint8_t* memory = sandbox.memoryData();
	const std::uint8_t* before = memory;
	QVERIFY(detail::callProcessAndRefreshMemory(sandbox, 0, 0, 1, TestSampleRate,
		memory, 8).ok());
	QVERIFY(sandbox.memoryData() != before);
	QVERIFY(memory == sandbox.memoryData());
}

void WasmWorkerPoolTest::testOfflineRenderRefreshesMemoryAfterGrowth()
{
	QTemporaryFile module;
	QVERIFY(writeMemoryGrowthModule(module));
	const OfflineRenderOutcome outcome = renderOffline(module.fileName().toStdString(), 2, 2, 2,
		TestSampleRate, std::vector<float>(4, 0.0f));
	QVERIFY2(outcome.ok, outcome.error.c_str());
	QCOMPARE(outcome.control[0].output[0], 42.0f);
	QCOMPARE(outcome.control[0].output[1], 7.0f);
	QCOMPARE(outcome.runs[0].output[0], 42.0f);
	QCOMPARE(outcome.runs[0].output[1], 7.0f);
}

void WasmWorkerPoolTest::testOfflineRenderReadsTheRefreshedViewNotTheOneTakenBeforeProcess()
{
	QTemporaryFile module;
	QVERIFY(writeMemoryGrowthModule(module));

	// Until the module starts running, the host's view of memory is a private
	// buffer; after it, the real memory. The pointer taken for the stimulus is
	// therefore stale by the time process() has returned, in the control render
	// and in the pooled one. Reading the output plane through it gives zeros.
	ProcessGatedView view;
	WasmSandbox::setMemoryViewTestHook(&gateMemoryView, &view);
	ClearMemoryViewHook clearHook;

	const OfflineRenderOutcome outcome = renderOffline(module.fileName().toStdString(), 2, 2, 2,
		TestSampleRate, std::vector<float>(4, 0.0f));
	QVERIFY2(outcome.ok, outcome.error.c_str());
	// Control pair + two pooled runs each took a stale pre-call view, so the
	// hook really was in the path of every render.
	QVERIFY2(view.staleHandouts.load() >= 4, "the stale view was not handed out");
	QVERIFY2(view.postProcessQueries.load() >= 4, "the post-process view was not queried");
	for (const OfflineRender& render : outcome.control)
	{
		QCOMPARE(render.output.size(), std::size_t(2));
		QCOMPARE(render.output[0], 42.0f);
		QCOMPARE(render.output[1], 7.0f);
	}
	for (const OfflineRender& render : outcome.runs)
	{
		QCOMPARE(render.output.size(), std::size_t(2));
		QCOMPARE(render.output[0], 42.0f);
		QCOMPARE(render.output[1], 7.0f);
	}
}

void WasmWorkerPoolTest::testOfflineRenderFailsWhenTheViewIsInvalidAfterProcess_data()
{
	QTest::addColumn<int>("after");
	QTest::newRow("memory view shrinks below one block") << static_cast<int>(ProcessGatedView::After::Shrunk);
	QTest::newRow("memory view is gone") << static_cast<int>(ProcessGatedView::After::Null);
}

void WasmWorkerPoolTest::testOfflineRenderFailsWhenTheViewIsInvalidAfterProcess()
{
	QFETCH(int, after);
	QTemporaryFile module;
	QVERIFY(writeMemoryGrowthModule(module));

	ProcessGatedView view;
	view.afterProcess = static_cast<ProcessGatedView::After>(after);
	WasmSandbox::setMemoryViewTestHook(&gateMemoryView, &view);
	ClearMemoryViewHook clearHook;

	// process() itself returns ok, so only the refresh check can notice that
	// the output plane is no longer inside the view. The render must fail with
	// a message, not read through the view and call the result deterministic.
	const OfflineRenderOutcome outcome = renderOffline(module.fileName().toStdString(), 2, 2, 2,
		TestSampleRate, std::vector<float>(4, 0.0f));
	QVERIFY2(!outcome.ok, "a render whose output view was invalid reported success");
	QVERIFY2(outcome.error.find("no longer holds the requested block") != std::string::npos,
		outcome.error.c_str());
	QVERIFY2(outcome.error.find("control render failed") != std::string::npos,
		outcome.error.c_str());
	QVERIFY(!outcome.deterministic);
	QVERIFY(outcome.runs.empty());
	QVERIFY2(view.postProcessQueries.load() >= 1, "the post-process view was never queried");

	// The same condition on the pooled path: the worker quarantines the module
	// (Corrupted) instead of copying a block out of an invalid view, so the
	// block does not come back as a render of the module's output.
	WasmWorker worker;
	std::string error;
	QVERIFY2(worker.start(module.fileName().toStdString(), error), error.c_str());
	const std::array<SampleFrame, 2> input{SampleFrame(0.0f, 0.0f), SampleFrame(0.0f, 0.0f)};
	std::array<SampleFrame, 2> output{};
	QVERIFY(worker.submit(input.data(), static_cast<std::uint32_t>(input.size()), TestSampleRate));
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(output.data(), static_cast<std::uint32_t>(output.size())));
	QCOMPARE(output[0][0], 0.0f); // dry passthrough of the silent input, not 42
	QCOMPARE(output[1][0], 0.0f);
	worker.stop();
}

void WasmWorkerPoolTest::testOfflineRenderReportsAFailedGrowthTrapAsAFailedRender()
{
	QTemporaryFile module;
	QVERIFY(writeInvalidGrowthModule(module));
	const std::string path = module.fileName().toStdString();

	// The sandbox's own result: a trap, not an ok call with a stale view.
	{
		WasmSandbox sandbox;
		std::string error;
		QVERIFY2(sandbox.loadModuleFile(path, error), error.c_str());
		const std::size_t before = sandbox.memorySize();
		const CallResult call = sandbox.callProcess(0, 4, 1, TestSampleRate);
		QVERIFY(call.status == CallResult::Status::Trap);
		QVERIFY(!call.ok());
		QCOMPARE(sandbox.memorySize(), before); // the growth was refused, memory is unchanged
	}

	const OfflineRenderOutcome outcome = renderOffline(path, 2, 2, 2, TestSampleRate,
		std::vector<float>(4, 0.0f));
	QVERIFY2(!outcome.ok, "a render of a module that trapped after a refused growth succeeded");
	QVERIFY2(outcome.error.find("control render failed") != std::string::npos, outcome.error.c_str());
	QVERIFY(!outcome.deterministic);
	QVERIFY(outcome.runs.empty());
	QCOMPARE(outcome.control.size(), std::size_t(1));
	QVERIFY(!outcome.control[0].ok);
	QCOMPARE(outcome.control[0].trappedBlocks, std::uint64_t(1));
	QVERIFY(outcome.control[0].output.size() == 2);
}

void WasmWorkerPoolTest::testOfflineRenderIsDeterministicWithinTheMeasuredFloor()
{
	const std::vector<float> input = stimulus(TestFrames);
	const OfflineRenderOutcome outcome =
		renderOffline(m_module, TestFrames, TestBlockFrames, 3, TestSampleRate, input);
	QVERIFY2(outcome.ok, outcome.error.c_str());
	QCOMPARE(outcome.runs.size(), std::size_t{3});
	QCOMPARE(outcome.control.size(), std::size_t{2});
	QCOMPARE(outcome.tolerance.controlPairs, std::uint64_t{1});
	QVERIFY2(!outcome.tolerance.source.empty(), "the floor must say where it came from");

	const std::uint32_t expectedBlocks = TestFrames / TestBlockFrames;
	for (const OfflineRender& run : outcome.runs)
	{
		QVERIFY2(run.ok, run.error.c_str());
		QCOMPARE(run.path, std::string("pool"));
		QCOMPARE(run.droppedBlocks, std::uint64_t{0});
		QCOMPARE(run.trappedBlocks, std::uint64_t{0});
		QCOMPARE(run.blocks, static_cast<std::uint64_t>(expectedBlocks));
		QCOMPARE(run.output.size(), static_cast<std::size_t>(TestFrames));
	}
	for (const OfflineRender& run : outcome.control)
	{
		QVERIFY2(run.ok, run.error.c_str());
		QCOMPARE(run.path, std::string("inline"));
		QCOMPARE(run.blocks, static_cast<std::uint64_t>(expectedBlocks));
	}

	// The render itself is right: out = 0.5 * in, EVERY frame, not a stride
	// through the buffer. With a stimulus that is distinct block to block, a
	// dropped, doubled or overwritten block is a displaced sample, and the whole
	// sequence is what makes that measurable - a stride can step over a moved
	// block. This is also what stops a "deterministic" verdict from being earned
	// by silence.
	for (const OfflineRender& run : outcome.runs)
	{
		const QString mismatch = firstDisplacedFrame(run, input, TestFrames);
		QVERIFY2(mismatch.isEmpty(), qPrintable(mismatch));
	}
	for (const OfflineRender& run : outcome.control)
	{
		const QString mismatch = firstDisplacedFrame(run, input, TestFrames);
		QVERIFY2(mismatch.isEmpty(), qPrintable(mismatch));
	}

	// The verdict, with both sides measured in this call.
	qInfo("MEASURED floor (same build, run to run, inline control pair): %llu of %llu frames "
		  "differ, max |d| %g; subject (through the pool): %llu of %llu frames differ, max |d| %g",
		static_cast<unsigned long long>(outcome.tolerance.floor.differingFrames),
		static_cast<unsigned long long>(outcome.tolerance.floor.frames),
		outcome.tolerance.floor.maxAbsDifference,
		static_cast<unsigned long long>(outcome.subject.differingFrames),
		static_cast<unsigned long long>(outcome.subject.frames),
		outcome.subject.maxAbsDifference);
	QVERIFY2(outcome.deterministic,
		qPrintable(QStringLiteral("the pooled render is outside the measured floor: subject %1 "
								  "frames differ / max |d| %2, floor %3 / %4")
					   .arg(outcome.subject.differingFrames)
					   .arg(outcome.subject.maxAbsDifference)
					   .arg(outcome.tolerance.floor.differingFrames)
					   .arg(outcome.tolerance.floor.maxAbsDifference)));

	// The pooled path against the single-threaded one, within the same floor.
	QVERIFY2(outcome.tolerance.floor.covers(outcome.subjectAgainstControl),
		qPrintable(QStringLiteral("the pooled render differs from the inline one by more than the "
								  "floor: %1 frames / max |d| %2")
					   .arg(outcome.subjectAgainstControl.differingFrames)
					   .arg(outcome.subjectAgainstControl.maxAbsDifference)));

	// The comparator was tested on a real perturbation inside the render call.
	QVERIFY2(outcome.comparatorDetectsADifference,
		"the comparator did not report the one-sample perturbation it was given");
	QVERIFY(outcome.comparatorPerturbation > 0.0);
}

void WasmWorkerPoolTest::testComparatorDetectsADifference()
{
	const std::vector<float> a{0.0f, 0.5f, -0.25f, 0.75f};
	QVERIFY(compareRenders(a, a).equal());
	QCOMPARE(compareRenders(a, a).maxAbsDifference, 0.0);

	std::vector<float> b = a;
	b[1] = 0.5f + 1e-7f;
	const RenderDifference oneSample = compareRenders(a, b);
	QVERIFY2(!oneSample.equal(),
		"a one-sample perturbation must be a difference: the comparator is exact, not tolerant");
	QCOMPARE(oneSample.differingFrames, std::uint64_t{1});
	QCOMPARE(oneSample.worstFrame, std::int64_t{1});
	QVERIFY(oneSample.maxAbsDifference > 0.0);

	// A floor of zero covers nothing: this is why `deterministic` cannot be
	// vacuous when the control pair is bit-identical.
	const RenderDifference zeroFloor = compareRenders(a, a);
	QVERIFY(!zeroFloor.covers(oneSample));
	QVERIFY(compareRenders(a, b).covers(compareRenders(a, b)));

	// A length difference counts as a difference, too.
	std::vector<float> shorter{a.begin(), a.end() - 1};
	QVERIFY(!compareRenders(a, shorter).equal());
}

void WasmWorkerPoolTest::testADifferentStimulusRendersDifferently()
{
	// The render is not a constant: a different stimulus gives different
	// samples, so a verdict of "the same" is a measurement of the two renders.
	const std::vector<float> quiet = stimulus(TestFrames, 0.25f);
	const std::vector<float> loud = stimulus(TestFrames, 0.75f);
	const OfflineRenderOutcome first =
		renderOffline(m_module, TestFrames, TestBlockFrames, 2, TestSampleRate, quiet);
	const OfflineRenderOutcome second =
		renderOffline(m_module, TestFrames, TestBlockFrames, 2, TestSampleRate, loud);
	QVERIFY2(first.ok, first.error.c_str());
	QVERIFY2(second.ok, second.error.c_str());

	const RenderDifference difference =
		compareRenders(first.runs[0].output, second.runs[0].output);
	QVERIFY2(!difference.equal(), "two different stimuli rendered identically");
	QVERIFY(difference.differingFrames > 0);
	qInfo("MEASURED 0.25-scale vs 0.75-scale stimulus: %llu frames differ, max |d| %g",
		static_cast<unsigned long long>(difference.differingFrames), difference.maxAbsDifference);

	// ... and each of them is still reproducible within its own floor.
	QVERIFY(first.deterministic);
	QVERIFY(second.deterministic);
}

// The sequencing fault an offline render can express: a block overwritten by the
// one before it (a block served twice, or a module that did not advance). The
// render itself keeps one block in flight - WasmOfflineRender.h:152-156, "a block
// is always collected before the next is submitted, so a module's own state
// advances in block order and no block can be reordered or dropped" - so what is
// held here is the ORACLE and the stimulus, and it holds only while the stimulus
// is distinct block to block: with a repeated ramp this overwrite is invisible,
// because block 2 then carries exactly the samples it is expected to carry.
void WasmWorkerPoolTest::testTheFullSequenceCheckReportsASequencingFault()
{
	const std::vector<float> input = stimulus(TestFrames);
	OfflineRender run;
	run.output.resize(input.size());
	std::transform(input.begin(), input.end(), run.output.begin(),
		[](float sample) { return RenderParam0 * sample; });
	QVERIFY2(firstDisplacedFrame(run, input, TestFrames).isEmpty(),
		"a correct render was reported as displaced");

	// Block 2 (frames 256-511) overwritten with block 1 (frames 0-255).
	std::copy_n(run.output.begin(), TestBlockFrames, run.output.begin() + TestBlockFrames);
	const QString reported = firstDisplacedFrame(run, input, TestFrames);
	QVERIFY2(reported.contains(QStringLiteral("frame 256")),
		qPrintable(QStringLiteral("the overwritten block was reported as %1, not at frame 256")
					   .arg(reported.isEmpty() ? QStringLiteral("a match") : reported)));
}

// The full-sequence check must reject exactly what the stride loop's assertion
// rejected. That assertion was `fabs(out - expected) < 1e-6f`, and a NaN makes
// every ordered comparison false: a predicate written as `fabs(...) >= 1e-6f`
// is false for NaN too, so a NaN output would be reported as a match. The check
// has to be the negation of the old less-than test, and this holds it there.
void WasmWorkerPoolTest::testTheFullSequenceCheckReportsNaNSamples()
{
	const std::vector<float> input(static_cast<std::size_t>(TestFrames), 0.0f);
	OfflineRender run;
	run.output.assign(static_cast<std::size_t>(TestFrames), 0.0f);
	QVERIFY2(firstDisplacedFrame(run, input, TestFrames).isEmpty(),
		"a silent render of a silent input was reported as displaced");

	const std::uint32_t broken = 3 * TestBlockFrames + 7;
	run.output[broken] = std::nanf("");
	const QString reported = firstDisplacedFrame(run, input, TestFrames);
	QVERIFY2(!reported.isEmpty(), "a NaN output sample was accepted as matching its input");
	QVERIFY2(reported.contains(QStringLiteral("frame 775")),
		qPrintable(QStringLiteral("the NaN was not reported at frame 775: %1").arg(reported)));
}

} // namespace lmms::wasm

QTEST_GUILESS_MAIN(lmms::wasm::WasmWorkerPoolTest)

#include "WasmWorkerPoolTest.moc"
