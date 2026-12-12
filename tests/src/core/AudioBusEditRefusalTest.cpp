/*
 * AudioBusEditRefusalTest.cpp - a realtime add the bus refuses is parked, not freed on the audio thread (cluster new-p17-223)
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

// Cluster new-p17-223: AudioEngine::addPlayHandle asks the handle's bus to take it. When the bus edit queue is full and
// the caller is a realtime thread that is not an audio worker, the bus refuses. The engine must then report false, not
// stage the handle, and not delete it on the audio thread: the handle is parked and the control thread reclaims it.
// An input monitor is the caller's own object and is never disposed by the engine.

#include <QtTest>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <new>
#include <span>
#include <thread>

// The test reads the bus's private edit queue and list. Everything the header needs is included first.
#include "AudioBus.h"
#include "AudioEngine.h"
#include "AudioEngineWorkerThread.h"
#include "AudioDevice.h"
#include "BufferManager.h"
#include "Engine.h"
#include "LatencyCompensation.h"
#include "MpscQueue.h"
#include "PlayHandle.h"
#include "RealtimeScope.h"
#include "Sample.h"
#include "SampleFrame.h"
#include "SamplePlayHandle.h"
#include "Song.h"
#include "Track.h"
#include "AllocationProbe.h"

#define private public
#include "AudioBusHandle.h"
#undef private
#include "SampleTrack.h"

using namespace lmms;

namespace
{

//! A play handle that owns no buffer and has nothing to render: a placeholder the bus can list.
class IdlePlayHandle : public PlayHandle
{
public:
	IdlePlayHandle() : PlayHandle(Type::SamplePlayHandle) {}
	void play(std::span<SampleFrame>) override {}
	bool isFinished() const override { return true; }
	bool isFromTrack(const Track*) const override { return false; }
};

//! A play handle that counts its own destruction, so a test can tell whether and where it was deleted.
class CountedPlayHandle : public PlayHandle
{
public:
	explicit CountedPlayHandle(std::atomic<int>& destroyed, Type type = Type::SamplePlayHandle)
		: PlayHandle(type), m_destroyed(destroyed)
	{
	}
	~CountedPlayHandle() override { m_destroyed.fetch_add(1, std::memory_order_release); }
	void play(std::span<SampleFrame>) override {}
	bool isFinished() const override { return true; }
	bool isFromTrack(const Track*) const override { return false; }

private:
	std::atomic<int>& m_destroyed;
};

//! One refused add: a bus whose edit queue is full, a counted handle, and what the realtime call observed.
//! finish() restores the engine and the bus and leaves the handle either destroyed by the engine or deleted by us.
struct RefusalRun
{
	explicit RefusalRun(PlayHandle::Type type) : handle(new CountedPlayHandle(destroyed, type)) {}
	RefusalRun(const RefusalRun&) = delete;
	RefusalRun& operator=(const RefusalRun&) = delete;
	~RefusalRun() { finish(); }

	//! Control thread: clears the engine's staging, empties the bus, deletes the handle if nobody else did.
	void finish()
	{
		if (handle == nullptr) { return; }
		Engine::audioEngine()->clearNewPlayHandles();
		destroyedAfterReclaim = destroyed.load(std::memory_order_acquire);
		bus.applyPlayHandleEdits();
		bus.m_playHandles.clear();
		if (destroyed.load(std::memory_order_acquire) == 0) { delete handle; }
		handle = nullptr;
	}

	std::atomic<int> destroyed{0};
	AudioBusHandle bus{QStringLiteral("AudioBusEditRefusalTest"), false};
	IdlePlayHandle placeholder;
	CountedPlayHandle* handle;

	std::size_t queued = 0;
	bool accepted = true;
	bool staged = false;
	int destroyedOnRealtime = -1;
	int destroyedAfterReclaim = -1;
	std::uint64_t realtimeFrees = 0;
	std::uint64_t realtimeAllocations = 0;
};

} // namespace

class AudioBusEditRefusalTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();  // the test drives the periods itself
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! THE regression: the bus drops the edit, the engine must not report success, must not stage the handle, and
	//! must not delete it on the audio thread; the control thread reclaims it.
	void realtimeRefusedAddIsNeitherStagedNorFreedOnTheAudioThread()
	{
		RefusalRun run{PlayHandle::Type::SamplePlayHandle};
		attemptOnRealtimeThread(run);
		run.finish();

		verifyRealtimeRefusal(run);
		QVERIFY2(run.realtimeFrees == 0, "the refused add freed memory on the audio thread");
		QVERIFY2(run.realtimeAllocations == 0, "the refused add allocated on the audio thread");
		QVERIFY2(run.destroyedAfterReclaim == 1, "the control thread did not reclaim the parked handle");
	}

	//! The refused handle waits, still in its staging element, on the engine's parked stack until the control
	//! thread's capacity timer reclaims it; a second tick disposes nothing again. The tick is delivered by
	//! invoking the timer's timeout signal directly (a same-thread, synchronous call), not by waiting for it.
	void capacityTimerReclaimsParkedHandle()
	{
		auto* engine = Engine::audioEngine();
		RefusalRun run{PlayHandle::Type::SamplePlayHandle};
		attemptOnRealtimeThread(run);
		const bool parked = refusedStackHolds(engine, run.handle);

		const bool ticked = QMetaObject::invokeMethod(&engine->m_playHandleCapacityTimer, "timeout");
		const int destroyedAfterReclaim = run.destroyed.load(std::memory_order_acquire);
		const bool stackEmptyAfterReclaim = refusedHead(engine) == nullptr;
		QMetaObject::invokeMethod(&engine->m_playHandleCapacityTimer, "timeout");
		const int destroyedAfterSecondReclaim = run.destroyed.load(std::memory_order_acquire);
		run.finish();

		QVERIFY2(ticked, "the capacity timer's timeout signal could not be invoked");
		QVERIFY2(parked, "the refused handle was not parked on the engine's refused stack");
		QVERIFY2(destroyedAfterReclaim == 1, "the capacity timer did not dispose the parked handle");
		QVERIFY2(stackEmptyAfterReclaim, "the refused stack was not emptied by the capacity timer");
		QVERIFY2(destroyedAfterSecondReclaim == 1, "a second timer tick disposed a handle again");
	}

	//! Removing a track's handles is a control-thread entry point that must not leave a parked handle behind.
	void trackRemovalReclaimsParkedHandle()
	{
		auto* engine = Engine::audioEngine();
		RefusalRun run{PlayHandle::Type::SamplePlayHandle};
		attemptOnRealtimeThread(run);

		engine->removePlayHandlesOfTypes(nullptr, PlayHandle::Type::SamplePlayHandle);
		const int destroyedAfterRemoval = run.destroyed.load(std::memory_order_acquire);
		const bool stackEmptyAfterRemoval = refusedHead(engine) == nullptr;
		run.finish();

		QVERIFY2(destroyedAfterRemoval == 1, "removing play handles did not reclaim the parked handle");
		QVERIFY2(stackEmptyAfterRemoval, "the refused stack was not emptied by the removal");
	}

	//! An input monitor is the caller's object: a refused add reports false, stages nothing, and never deletes it.
	void realtimeRefusedInputMonitorStaysWithCaller()
	{
		auto* engine = Engine::audioEngine();
		RefusalRun run{PlayHandle::Type::InputMonitorHandle};
		attemptOnRealtimeThread(run);
		const bool stackEmpty = refusedHead(engine) == nullptr;
		run.finish();

		verifyRealtimeRefusal(run);
		QVERIFY2(stackEmpty, "a refused input monitor was parked on the engine's refused stack");
		QVERIFY2(run.destroyedAfterReclaim == 0, "the engine disposed an input monitor it does not own");
	}

private:
	static LocklessList<PlayHandle*>::Element* refusedHead(AudioEngine* engine)
	{
		return engine->m_refusedPlayHandles.load(std::memory_order_acquire);
	}

	static bool refusedStackHolds(AudioEngine* engine, const PlayHandle* handle)
	{
		for (auto* e = refusedHead(engine); e != nullptr; e = e->next)
		{
			if (e->value == handle) { return true; }
		}
		return false;
	}

	static bool isStaged(AudioEngine* engine, const PlayHandle* handle)
	{
		for (auto* e = engine->m_newPlayHandles.first(); e != nullptr; e = e->next)
		{
			if (e->value == handle) { return true; }
		}
		return false;
	}

	//! Fills the bus's edit queue, then adds the run's handle from a realtime thread that is not an audio worker,
	//! with the allocation probe armed around the call. Records what the call did and whether it staged the handle.
	static void attemptOnRealtimeThread(RefusalRun& run)
	{
		auto* engine = Engine::audioEngine();
		for (std::size_t i = 0; i < PlayHandle::MaxNumber; ++i)
		{
			if (run.bus.m_playHandleEdits.push(AudioBusHandle::PlayHandleEdit{&run.placeholder, true}))
			{
				++run.queued;
			}
		}
		run.handle->setAudioBusHandle(&run.bus);

		std::thread audioThread([&run, engine] {
			const RealtimeScope realtime;
			lmms::test::resetAllocationCount();
			lmms::test::tlCountAllocations = true;
			run.accepted = engine->addPlayHandle(run.handle);
			lmms::test::tlCountAllocations = false;
			run.destroyedOnRealtime = run.destroyed.load(std::memory_order_acquire);
			run.realtimeFrees = lmms::test::tlFreeCount;
			run.realtimeAllocations = lmms::test::tlAllocationCount;
		});
		audioThread.join();

		run.staged = isStaged(engine, run.handle);
	}

	//! The assertions every realtime refusal shares. Call after RefusalRun::finish(), so a failure leaks nothing.
	static void verifyRealtimeRefusal(const RefusalRun& run)
	{
		QVERIFY2(run.queued == PlayHandle::MaxNumber, "the bus edit queue was not full, so the bus did not refuse");
		QVERIFY2(!run.accepted, "addPlayHandle reported a handle whose bus edit was dropped as accepted");
		QVERIFY2(!run.staged, "addPlayHandle staged a handle its bus refused");
		QVERIFY2(run.destroyedOnRealtime == 0, "the refused handle was deleted on the audio thread");
	}
};

QTEST_GUILESS_MAIN(AudioBusEditRefusalTest)
#include "AudioBusEditRefusalTest.moc"
