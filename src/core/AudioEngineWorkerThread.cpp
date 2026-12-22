/*
 * AudioEngineWorkerThread.cpp - implementation of AudioEngineWorkerThread
 *
 * Copyright (c) 2009-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "AudioEngineWorkerThread.h"

#include <QDebug>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <utility>

#include "AudioEngine.h"
#include "AudioBusHandle.h"
#include "CrashReporter.h"
#include "AudioWorkerWake.h"
#include "Hardware.h"
#include "RealtimeMemory.h"
#include "RealtimeScope.h"
#include "ThreadableJob.h"


namespace lmms
{

AudioEngineWorkerThread::JobQueue AudioEngineWorkerThread::globalJobQueue;
std::atomic<std::uint32_t> AudioEngineWorkerThread::s_wakeGeneration{0};
QList<AudioEngineWorkerThread *> AudioEngineWorkerThread::workerThreads;
thread_local AudioEngineWorkerThread::DeferredPlayHandleEdits*
	AudioEngineWorkerThread::s_currentDeferredPlayHandleEdits = nullptr;
AudioEngineWorkerThread::DeferredPlayHandleEdits AudioEngineWorkerThread::s_inlineDeferredPlayHandleEdits;
std::atomic<std::uint64_t> AudioEngineWorkerThread::s_deferredPlayHandleEditOverflows{0};
thread_local int AudioEngineWorkerThread::s_renderSlot = -1;
int AudioEngineWorkerThread::s_inlineRenderSlot = 0;
//! gui-1211: this thread's running total of nanoseconds spent in JobQueue::wait() (startAndWaitForJobs).
static thread_local std::uint64_t s_renderSpinNanos = 0;
static thread_local std::uint64_t s_renderOwnNanos = 0;  //!< likewise for the jobs this thread ran itself

//! Off when the engine starts: live playback keeps the pool (see the header).
static std::atomic<bool> s_deterministicProcessing{false};
std::atomic<AudioEngineWorkerThread::WorkerDrainProbe> AudioEngineWorkerThread::s_workerDrainProbe{nullptr};
std::atomic<int> AudioEngineWorkerThread::s_activeDrains{0};

void AudioEngineWorkerThread::setDeterministicProcessing(bool deterministic)
{
	// Seq_cst on both sides of this handshake is deliberate: the setter writes the
	// switch and then reads the drain count, while a worker increments the count and
	// then re-reads the switch (a Dekker-style pattern). Without a total order the
	// setter's count load could pass its own switch store and both sides could miss
	// each other, so use the sequentially consistent order for those four operations.
	s_deterministicProcessing.store(deterministic, std::memory_order_seq_cst);
	if (!deterministic) { return; }

	// A worker that read the switch as off just before the store may be about to
	// enter globalJobQueue::run(). Do not return until every such worker has left,
	// so the renderer that queues its jobs after this call is the only drainer.
	// Only the export thread calls this with true; the workers never block here.
	while (s_activeDrains.load(std::memory_order_seq_cst) != 0)
	{
		std::this_thread::yield();
	}
}

void AudioEngineWorkerThread::setWorkerDrainProbeForTesting(WorkerDrainProbe probe)
{
	s_workerDrainProbe.store(probe, std::memory_order_release);
}

bool AudioEngineWorkerThread::deterministicProcessing()
{
	return s_deterministicProcessing.load(std::memory_order_acquire);
}

bool AudioEngineWorkerThread::deferPlayHandleEdit(AudioBusHandle* bus, PlayHandle* handle, bool add) noexcept
{
	DeferredPlayHandleEdits* const pending = s_currentDeferredPlayHandleEdits;
	if (pending == nullptr) { return false; }
	if (pending->size == pending->edits.size())
	{
		s_deferredPlayHandleEditOverflows.fetch_add(1, std::memory_order_relaxed);
		return false;
	}
	pending->edits[pending->size++] = DeferredPlayHandleEdit{bus, handle, add};
	return true;
}

std::uint64_t AudioEngineWorkerThread::deferredPlayHandleEditOverflowCount() noexcept
{
	return s_deferredPlayHandleEditOverflows.load(std::memory_order_relaxed);
}

void AudioEngineWorkerThread::drainDeferredPlayHandleEdits() noexcept
{
	AudioBusHandle::RenderStageScope ownsBusLists;
	const auto drain = [](DeferredPlayHandleEdits& pending) {
		for (std::size_t i = 0; i < pending.size; ++i)
		{
			const DeferredPlayHandleEdit& edit = pending.edits[i];
			edit.bus->applyPlayHandleEdit(AudioBusHandle::PlayHandleEdit{edit.handle, edit.add});
		}
		pending.size = 0;
	};

	drain(s_inlineDeferredPlayHandleEdits);
	// A const walk: begin() on the non-const list is a detach(), which may allocate on this (the
	// audio) thread if the list is ever shared.
	for (AudioEngineWorkerThread* worker : std::as_const(workerThreads)) { drain(worker->m_deferredPlayHandleEdits); }
}

// Counted queue-full fallbacks. This test-only symbol retains its historical name.
// addJob() runs on the audio thread, so this records no formatted log output.
std::atomic<std::uint64_t> queueFullRefusals{0};

namespace
{

/*! One job the queue-full fallback has yet to run, and the queue whose completion count
 * it belongs to (addJob() enqueues before it knows the queue is full, so an overflow job
 * is already counted in m_writeIndex and completes the period's bookkeeping only when it
 * has actually run). */
struct OverflowJob
{
	//! The owning queue's m_itemsDone. A pointer to the counter, not to the queue: the
	//! fallback needs nothing else, and JobQueue is a public class that a caller may
	//! instantiate on its own.
	std::atomic_size_t* done;
	ThreadableJob* job;
};

/*! The queue-full fallback's work list (BUGS_FOUND cluster new-p15-257).
 *
 * The queue cannot grow on the audio path, so an excess job is processed on the spot.
 * A job queued FROM a job - MixerChannel::processed() queues the receivers whose
 * dependencies it just satisfied, from inside the sender's doProcessing() - then took
 * that same path while the queue was still full, which nested one process() call per
 * link: a chain of dependent channels, or a wide fan-out that keeps the queue full, ran
 * the audio thread out of stack. A thread that is already draining the fallback parks the
 * job here instead, and the drain loop runs it in iteration, so the C++ stack stays one
 * job deep however long the chain or how wide the fan-out is.
 *
 * Preallocated and thread-local: no allocation, no lock and no wait on the audio thread.
 * `OverflowBankCount` banks of `OverflowBankCapacity` entries: a fan-out that fills one
 * bank spills into the next, so parking still succeeds instead of running the job inside
 * the frame of the job that queued it (round 1 ran it, and a chain hung off the first
 * spilling successor nested again - measured 130 frames for a 16384-job fan-out plus a
 * 128-link chain). With every bank full the fallback holds twice the queue it stands in
 * for; only work beyond that - more than 3 x JOB_QUEUE_SIZE jobs live in one period, the
 * queue full AND both banks full - still runs on the spot, because fixed storage cannot
 * hold unbounded work and dropping or blocking would lose audio instead. Trivial fields
 * only, so a thread's copy is zero-initialised storage with no constructor to run. */
constexpr std::size_t OverflowBankCapacity = AudioEngineWorkerThread::JobQueue::JOB_QUEUE_SIZE;
constexpr std::size_t OverflowBankCount = 2;

struct OverflowDrain
{
	OverflowJob pending[OverflowBankCount][OverflowBankCapacity];
	//! Entries taken in each bank, pending[bank][0 ... size[bank] - 1].
	std::size_t size[OverflowBankCount];
	//! The bank parking and taking start from, so a drained bank is reused before another.
	std::size_t bank;
	bool draining;
};

thread_local OverflowDrain tl_overflowDrain;

//! Park \a overflow in the first bank with room. False only when every bank is full.
bool parkOverflowJob( OverflowDrain & drain, const OverflowJob & overflow )
{
	for( std::size_t i = 0; i < OverflowBankCount; ++i )
	{
		const std::size_t bank = ( drain.bank + i ) % OverflowBankCount;
		if( drain.size[bank] < OverflowBankCapacity )
		{
			drain.bank = bank;
			drain.pending[bank][drain.size[bank]++] = overflow;
			return true;
		}
	}
	return false;
}

//! Take the next pending job out of the first non-empty bank, freeing its slot. False when
//! the fallback is empty. Taking before running is what keeps a chain one frame deep: the
//! slot an entry leaves behind is the one its own successor is parked in.
bool takeOverflowJob( OverflowDrain & drain, OverflowJob & job )
{
	for( std::size_t i = 0; i < OverflowBankCount; ++i )
	{
		const std::size_t bank = ( drain.bank + i ) % OverflowBankCount;
		if( drain.size[bank] > 0 )
		{
			drain.bank = bank;
			job = drain.pending[bank][--drain.size[bank]];
			return true;
		}
	}
	return false;
}

//! Run one overflow job the way the fallback always has - inside a RealtimeScope, and
//! counted complete for its queue - but without letting the stack grow with the chain.
void processOverflowJob( const OverflowJob & overflow )
{
	const RealtimeScope realtime;
	overflow.job->process();
	++*overflow.done;
}

//! Drain the queue-full fallback iteratively: run \a job, then every job it queues while
//! the queue is full, until none is left. A nested call only parks the job.
void runOverflowFallback( ThreadableJob * job, std::atomic_size_t & done )
{
	OverflowDrain & drain = tl_overflowDrain;
	const OverflowJob overflow{ &done, job };
	if( drain.draining )
	{
		if( parkOverflowJob( drain, overflow ) )
		{
			return;
		}
		// Every bank is full: make room with pending work instead of running the job inside
		// the frame that queued it. The entry taken here frees its slot before it runs, so
		// whatever IT queues is parked again rather than nested - which is what keeps the
		// depth constant when a fan-out fills the fallback and then queues a chain from the
		// same frame (measured 129 frames before this, 2 with it).
		OverflowJob displaced{ nullptr, nullptr };
		if( takeOverflowJob( drain, displaced ) )
		{
			processOverflowJob( displaced );
			if( parkOverflowJob( drain, overflow ) )
			{
				return;
			}
		}
		// Still no room: run this one here, which is the pre-fix path at a scale the queue
		// and both banks together no longer cover.
		processOverflowJob( overflow );
		return;
	}

	drain.draining = true;
	drain.bank = 0;
	processOverflowJob( overflow );
	OverflowJob next{ nullptr, nullptr };
	while( takeOverflowJob( drain, next ) )
	{
		processOverflowJob( next );
	}
	drain.draining = false;
}

} // namespace

// implementation of internal JobQueue
void AudioEngineWorkerThread::JobQueue::reset( OperationMode _opMode )
{
	m_writeIndex = 0;
	m_itemsDone = 0;
	m_opMode.store( _opMode, std::memory_order_relaxed );
}




void AudioEngineWorkerThread::JobQueue::addJob( ThreadableJob * _job )
{
	if( _job->requiresProcessing() )
	{
		// update job state
		_job->queue();
		// actually queue the job via atomic operations
		auto index = m_writeIndex++;
		if (index < JOB_QUEUE_SIZE) {
			m_items[index] = _job;
		} else {
			// The queue cannot grow on the audio path. Process the excess job here
			// instead of reporting it complete without doing its work - iteratively,
			// because a job processed here may queue another one (BUGS_FOUND cluster
			// new-p15-257; see runOverflowFallback()).
			queueFullRefusals.fetch_add(1, std::memory_order_relaxed);
			runOverflowFallback( _job, m_itemsDone );
		}
	}
}



void AudioEngineWorkerThread::JobQueue::run()
{
	bool processedJob = true;
	while (processedJob && m_itemsDone < m_writeIndex)
	{
		processedJob = false;
		for (auto i = std::size_t{0}; i < m_writeIndex && i < JOB_QUEUE_SIZE; ++i)
		{
			ThreadableJob * job = m_items[i].exchange(nullptr);
			if( job )
			{
				// R7.2: a job is audio-thread work on whichever thread takes it.
				const RealtimeScope realtime;
				job->process();
				processedJob = true;
				++m_itemsDone;
			}
		}
		// always exit loop if we're not in dynamic mode
		processedJob = processedJob && ( m_opMode.load( std::memory_order_relaxed ) == OperationMode::Dynamic );
	}
}




void AudioEngineWorkerThread::JobQueue::wait()
{
	while (m_itemsDone < m_writeIndex) { busyWaitHint(); }
}





// implementation of worker threads

AudioEngineWorkerThread::AudioEngineWorkerThread( AudioEngine* audioEngine ) :
	QThread( audioEngine ),
	m_quit( false )
{
	// initialize global static data

	// keep track of all instantiated worker threads - this is used for
	// processing the last worker thread "inline", see comments in
	// AudioEngineWorkerThread::startAndWaitForJobs() for details
	workerThreads << this;

	resetJobQueue();
}




AudioEngineWorkerThread::~AudioEngineWorkerThread()
{
	workerThreads.removeAll( this );
}




void AudioEngineWorkerThread::quit()
{
	m_quit.store( true, std::memory_order_release );
	resetJobQueue();
	// Release a worker parked in run(): the generation moves, so its wait returns.
	wakeWorkers();
}




namespace
{

// The wake used to be a mutex and a condition variable on Apple deployment targets below
// macOS 11 (libc++ marks std::atomic::wait unavailable there), and that mutex was taken on
// the render thread every period, with a lazy `new` of both objects on its first call.
// AudioWorkerWake now posts and waits on the generation word itself on Apple and Linux:
// __ulock_wake / __ulock_wait on Apple (available since macOS 10.12, below the 10.13 floor),
// FUTEX_WAKE / FUTEX_WAIT on Linux. Neither side allocates or locks, and the value - not the
// post - is the signal, so a wake cannot be lost. See include/AudioWorkerWake.h.

} // namespace

void AudioEngineWorkerThread::notifyWorkers()
{
	// A pure post: no mutex, no allocation, and it does not wait for a woken worker.
	workerwake::notify(s_wakeGeneration);
}

void AudioEngineWorkerThread::waitForWake(std::uint32_t seen)
{
	workerwake::wait(s_wakeGeneration, seen);
}

void AudioEngineWorkerThread::wakeWorkers()
{
	s_wakeGeneration.fetch_add(1, std::memory_order_release);
	notifyWorkers();
}

void AudioEngineWorkerThread::startAndWaitForJobs()
{
	const int previousRenderSlot = s_renderSlot;
	if (previousRenderSlot < 0) { s_renderSlot = s_inlineRenderSlot; }
	DeferredPlayHandleEdits* const previousPending = s_currentDeferredPlayHandleEdits;
	s_currentDeferredPlayHandleEdits = &s_inlineDeferredPlayHandleEdits;
	if (deterministicProcessing())
	{
		// Deterministic offline rendering (ProjectRenderer): the calling thread takes
		// every job, so nothing about the result depends on which worker was awake.
		// run() drains in Dynamic mode, so a job that queues another job (the mixer's
		// dependency-driven channels do) is picked up in the same call.
		//
		// Note that this branch is not on its own enough to make that true, and it
		// never was: a worker that is already awake (or that wakes on its own bounded
		// re-check - see run()) drains globalJobQueue without passing through here.
		// The queue itself is what both threads share, so the switch is honoured on
		// both sides: here, and in run().
		globalJobQueue.run();
		globalJobQueue.wait();
		s_currentDeferredPlayHandleEdits = previousPending;
		drainDeferredPlayHandleEdits();
		s_renderSlot = previousRenderSlot;
		return;
	}

	wakeWorkers();
	// The last worker-thread is never started. Instead it's processed "inline"
	// i.e. within the global AudioEngine thread. This way we can reduce latencies
	// that otherwise would be caused by synchronizing with another thread.
	// gui-1211: the monotonic clock (no system call) splits this thread's time into the jobs it runs itself and
	// the spin below, which waits for jobs a worker holds and is CPU time too (renderOwnNanos/renderSpinNanos).
	const auto runStart = std::chrono::steady_clock::now();
	globalJobQueue.run();
	const auto spinStart = std::chrono::steady_clock::now();
	globalJobQueue.wait();
	const auto spinEnd = std::chrono::steady_clock::now();
	s_renderOwnNanos += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(spinStart - runStart).count());
	s_renderSpinNanos += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(spinEnd - spinStart).count());
	s_currentDeferredPlayHandleEdits = previousPending;
	drainDeferredPlayHandleEdits();
	s_renderSlot = previousRenderSlot;
}

std::uint64_t AudioEngineWorkerThread::renderSpinNanos() noexcept
{
	return s_renderSpinNanos;
}

std::uint64_t AudioEngineWorkerThread::renderOwnNanos() noexcept
{
	return s_renderOwnNanos;
}




void AudioEngineWorkerThread::run()
{
	crashreporter::installAlternateStackForCurrentThread();
	disableDenormals();
	realtimememory::lockCurrentThreadStack();
	// gui-1211: a late period's render thread spins until every worker's job is done, so a worker the host
	// descheduled mid-job stalls the whole period (measured: 10-67 ms spins against a 5.8 ms period, with the
	// render thread's own jobs done in under 100 us). Start() with TimeCriticalPriority only records a request on
	// Linux; one level above the render thread, so the thread that spins on a job can never keep its holder off a core.
	realtimememory::raiseCurrentThreadToRealtime(1);
	s_renderSlot = m_renderSlot;
	DeferredPlayHandleEdits* const previousPending = s_currentDeferredPlayHandleEdits;
	s_currentDeferredPlayHandleEdits = &m_deferredPlayHandleEdits;

	std::uint32_t seen = s_wakeGeneration.load(std::memory_order_acquire);
	while( !m_quit.load( std::memory_order_acquire ) )
	{
		const WorkerDrainProbe probe = s_workerDrainProbe.load(std::memory_order_acquire);
		if( probe != nullptr ) { probe( WorkerDrainProbeStage::BeforeWait ); }
		// Sleep until the generation moves. This used to be a QWaitCondition with a 100 ms
		// bound, and the bound was load-bearing: a worker preempted between reading m_quit and
		// reaching wait() missed the wake meant for it (13 of 64 PdcMixerTest runs under load,
		// one worker of 19 stranded) and outlived its QThread - qFatal at Engine::destroy().
		// A wait on a value cannot miss a wake: if the generation moved after `seen` was read,
		// wait() returns at once. quit() moves it too.
		waitForWake(seen);
		seen = s_wakeGeneration.load(std::memory_order_acquire);
		if( m_quit.load( std::memory_order_acquire ) ) { break; }

		// A wake must not overtake deterministic rendering: with the switch on the CALLING
		// thread takes every job (see startAndWaitForJobs()), and a worker that drained the
		// queue here would run an offline render's jobs on this thread instead - the result
		// would then depend on which worker happened to wake inside the render window, which is
		// exactly the variability the switch exists to remove (docs/RENDER-DETERMINISM.md;
		// measured: RenderJobQueueTest::inlineModeNeverLetsThePoolTakeAJob took a job on a pool
		// thread on both macOS jobs without this check).
		if( !deterministicProcessing() )
		{
			if( probe != nullptr ) { probe( WorkerDrainProbeStage::BeforeQueue ); }
			// Re-check after publishing that this worker may drain: an enable that
			// landed between the read above and here either sees this worker counted
			// (and waits) or is seen by the re-check, so the worker cannot take a job
			// the export queued after its setDeterministicProcessing(true) returned.
			s_activeDrains.fetch_add(1, std::memory_order_seq_cst);
			if( !s_deterministicProcessing.load( std::memory_order_seq_cst ) )
			{
				globalJobQueue.run();
			}
			s_activeDrains.fetch_sub(1, std::memory_order_release);
			if( probe != nullptr ) { probe( WorkerDrainProbeStage::AfterQueue ); }
		}
	}
	s_currentDeferredPlayHandleEdits = previousPending;
	s_renderSlot = -1;
}

} // namespace lmms
