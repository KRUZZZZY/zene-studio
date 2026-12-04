/*
 * WasmWorkerPool.cpp - the process-wide lane pool every WASM worker shares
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
 */

#include "WasmWorkerPool.h"

#include "CrashReporter.h"
#include "WasmWorker.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace lmms::wasm
{

namespace
{

//! Cores this pool may use. One is always started, so a single-core box still
//! makes progress; the cap keeps a big machine from starting one lane per core
//! in a process that also runs the audio engine's own workers.
std::size_t computeLaneCount()
{
	const unsigned int cores = std::thread::hardware_concurrency();
	const std::size_t available = cores > 1 ? static_cast<std::size_t>(cores - 1) : 1;
	return std::min<std::size_t>(std::max<std::size_t>(available, 1), WasmWorkerPool::maxLanes);
}

} // namespace

WasmWorkerPool& WasmWorkerPool::instance()
{
	static WasmWorkerPool pool;
	return pool;
}

std::size_t WasmWorkerPool::laneCount()
{
	// Named once, so `wasm.pool` and the constructor cannot disagree.
	static const std::size_t lanes = computeLaneCount();
	return lanes;
}

WasmWorkerPool::WasmWorkerPool()
{
	const std::size_t lanes = laneCount();
	m_lanes.store(lanes, std::memory_order_relaxed);
	for (std::size_t i = 0; i < lanes; ++i)
	{
		m_threads[i] = std::thread([this, i]
		{
			// Each lane runs guest code that can overflow its stack; sigaltstack()
			// is per-thread, so every lane registers before laneMain() runs.
			crashreporter::installAlternateStackForCurrentThread();
			laneMain(i);
		});
	}
}

WasmWorkerPool::~WasmWorkerPool()
{
	shutdown();
}

void WasmWorkerPool::shutdown()
{
	const bool wasStopped = m_stop.exchange(true, std::memory_order_acq_rel);
	if (wasStopped) { return; }
	// Wake every parked lane so it sees the stop flag rather than waiting for
	// work that will never come. workerwake wakes every waiter on the word.
	m_generation.fetch_add(1, std::memory_order_release);
	lmms::workerwake::notify(m_generation);
	for (std::thread& lane : m_threads)
	{
		if (lane.joinable()) { lane.join(); }
	}
}

bool WasmWorkerPool::addWorker(WasmWorker* worker)
{
	if (worker == nullptr) { return false; }
	const std::size_t count = m_workerCount.load(std::memory_order_relaxed);
	if (count >= maxWorkers) { return false; }
	for (std::size_t i = 0; i < maxWorkers; ++i)
	{
		if (m_workers[i].load(std::memory_order_relaxed) == nullptr)
		{
			m_workers[i].store(worker, std::memory_order_release);
			m_workerCount.store(i + 1, std::memory_order_release);
			// A lane must pick the worker up so it can load its module even
			// before the first block is submitted.
			notifyWork();
			return true;
		}
	}
	return false;
}

void WasmWorkerPool::removeWorker(WasmWorker* worker)
{
	if (worker == nullptr) { return; }
	for (std::size_t i = 0; i < maxWorkers; ++i)
	{
		if (m_workers[i].load(std::memory_order_relaxed) != worker) { continue; }
		m_workers[i].store(nullptr, std::memory_order_seq_cst);
		// Shrink the dense prefix so lanes stop scanning the far slots. Lanes
		// may read a stale count for one pass; that is harmless (a null slot is
		// skipped, and a worker is only reachable through its own claim flag).
		const std::size_t count = m_workerCount.load(std::memory_order_relaxed);
		if (i + 1 == count)
		{
			std::size_t shrunk = i;
			while (shrunk > 0 && m_workers[shrunk - 1].load(std::memory_order_relaxed) == nullptr)
			{
				--shrunk;
			}
			m_workerCount.store(shrunk, std::memory_order_release);
		}
		// A lane increments this slot's reader count before loading its pointer,
		// then holds that read through claimForLane() and drainOnLane(). Once
		// the pointer is unpublished, this is the grace period before its owner
		// may destroy the worker.
		while (m_workerReaders[i].load(std::memory_order_seq_cst) != 0)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return;
	}
}

bool WasmWorkerPool::notifyWork()
{
	m_generation.fetch_add(1, std::memory_order_release);
	if (m_idleLanes.load(std::memory_order_acquire) == 0)
	{
		// Every lane is awake: nothing to wake, and the audio thread took no
		// syscall at all. This is the steady-state case.
		m_wakesSuppressed.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
	// One queued block needs one lane: workerwake::notifyOne preserves the
	// single-waiter wake std::atomic::notify_one had, so the other parked lanes
	// stay asleep instead of scanning the workers again.
	lmms::workerwake::notifyOne(m_generation);
	m_wakeups.fetch_add(1, std::memory_order_relaxed);
	return true;
}

bool WasmWorkerPool::hasPendingWork() const
{
	const std::size_t count = m_workerCount.load(std::memory_order_acquire);
	for (std::size_t i = 0; i < count; ++i)
	{
		WasmWorker* worker = acquireWorker(i);
		if (worker == nullptr) { continue; }
		const bool pending = worker->hasPendingWork();
		releaseWorker(i);
		if (pending) { return true; }
	}
	return false;
}

WasmWorker* WasmWorkerPool::acquireWorker(std::size_t slot) const
{
	if (slot >= maxWorkers) { return nullptr; }
	m_workerReaders[slot].fetch_add(1, std::memory_order_seq_cst);
	WasmWorker* worker = m_workers[slot].load(std::memory_order_seq_cst);
	if (worker == nullptr) { releaseWorker(slot); }
	return worker;
}

void WasmWorkerPool::releaseWorker(std::size_t slot) const
{
	if (slot < maxWorkers)
	{
		m_workerReaders[slot].fetch_sub(1, std::memory_order_seq_cst);
	}
}

bool WasmWorkerPool::drainOnce(std::size_t lane)
{
	bool didWork = false;
	const std::size_t count = m_workerCount.load(std::memory_order_acquire);
	for (std::size_t i = 0; i < count; ++i)
	{
		// Round robin from this lane's own offset, so two lanes tend to take
		// different workers and a busy worker cannot starve the rest. Rotate within
		// the active prefix: any woken lane must be able to reach every worker,
		// even when there are fewer workers than lanes.
		const std::size_t slot = (lane + i) % count;
		WasmWorker* worker = acquireWorker(slot);
		if (worker == nullptr) { continue; }
		if (!worker->claimForLane())
		{
			releaseWorker(slot);
			continue;
		}
		// drainOnLane() runs EVERY block queued for this worker in one pass, so
		// count the blocks it processed, not the pass: `blocks` is the
		// documented number of queued blocks the lanes processed
		// (WasmWorkerPool.h), and a pass that only loads (or fails to load) a
		// module processed none. The worker's own counter is that number, and
		// this lane holds the claim, so no other thread can advance it between
		// the two loads.
		const std::uint64_t processedBefore = worker->processedBlocks();
		const bool workerDidWork = worker->drainOnLane();
		if (workerDidWork) { didWork = true; }
		const std::uint64_t processed = worker->processedBlocks() - processedBefore;
		if (processed != 0) { m_blocks.fetch_add(processed, std::memory_order_relaxed); }
		worker->releaseLane();
		releaseWorker(slot);
	}
	if (didWork) { m_lanePasses.fetch_add(1, std::memory_order_relaxed); }
	return didWork;
}

void WasmWorkerPool::laneMain(std::size_t lane)
{
	while (!m_stop.load(std::memory_order_acquire))
	{
		if (drainOnce(lane)) { continue; }

		// Nothing to do: park until the work generation moves. Reading the
		// generation BEFORE publishing this lane as idle is what makes the
		// hand-off lossless: a notifyWork() that lands after the scan either
		// finds this lane idle (and wakes it) or has already bumped the
		// generation (and the wait below returns immediately).
		const std::uint32_t generation = m_generation.load(std::memory_order_acquire);
		m_idleLanes.fetch_add(1, std::memory_order_release);
		if (!hasPendingWork() && !m_stop.load(std::memory_order_acquire))
		{
			m_parks.fetch_add(1, std::memory_order_relaxed);
			lmms::workerwake::wait(m_generation, generation);
		}
		m_idleLanes.fetch_sub(1, std::memory_order_release);
	}
}

WasmWorkerPool::Stats WasmWorkerPool::stats() const
{
	Stats out;
	out.lanes = m_lanes.load(std::memory_order_relaxed);
	out.workers = m_workerCount.load(std::memory_order_relaxed);
	out.lanePasses = m_lanePasses.load(std::memory_order_relaxed);
	out.blocks = m_blocks.load(std::memory_order_relaxed);
	out.wakeups = m_wakeups.load(std::memory_order_relaxed);
	out.wakesSuppressed = m_wakesSuppressed.load(std::memory_order_relaxed);
	out.parks = m_parks.load(std::memory_order_relaxed);
	return out;
}

} // namespace lmms::wasm
