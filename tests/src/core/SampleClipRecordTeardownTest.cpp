/*
 * SampleClipRecordTeardownTest.cpp - cluster new-p15-177: destroying an armed clip and the
 *                                     record-handle slots the audio thread claims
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

/*! A clip keeps two record handles ready (m_preparedRecord and m_spareRecord, built by
 *  SampleClip::prepareRecordTake). The audio thread takes them through
 *  SampleClip::claimRecordHandle() while it renders a period, and the render period owns the
 *  engine's change lock for its whole duration. Every path that touches those slots - prepare,
 *  release, claim - does so under that lock, EXCEPT the destructor, which used to delete the two
 *  pointers directly: deleting an armed clip while a period was claiming a handle freed a handle
 *  the period could still take, a use-after-free (and a double delete, because the destructor free
 *  and the claim's hand-over own the same pointer).
 *
 *  Two cases:
 *    * deleting an armed clip still hands BOTH prepared takes to the main-thread reaper - the
 *      teardown neither leaks a handle nor drops a take on the way out;
 *    * the destructor waits for the change lock before it frees anything. The second case decides
 *      on a STATE - AudioEngine::modelChangeWaiters() reports a control thread parked on the
 *      change lock, and SampleRecordHandle::takesReaped() reports the handles whose take was
 *      queued - never on elapsed time; the deadline only turns a missing lock into a failure
 *      instead of a hang.
 *
 *  The engine started in initTestCase() is destroyed in cleanupTestCase(): without that,
 *  the dummy audio thread is still rendering when the process tears its statics down and
 *  races AudioEngineWorkerThread::workerThreads in drainDeferredPlayHandleEdits() - a
 *  segfault after every case has passed (cluster testfix-SampleClipRecordTeardownTest;
 *  same defect as docs/m0-blocker-fixes-2026-10-09/heap-audioports.md). Round 2: that exit
 *  race is timing-dependent, so an ordinary run passes without the cleanup. The third case
 *  below makes the missing teardown deterministic instead: it leaves a LIVE engine behind
 *  for cleanupTestCase() (destroy + re-init), asserts the cleanupTestCase slot exists in the
 *  meta-object, and an atexit guard fails the process if the engine is still alive at exit.
 */

#include <QtTest>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SampleRecordHandle.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

namespace
{

//! Set in initTestCase() so the atexit guard knows teardown is owed. Cleared when the engine
//! is gone (by the lifecycle case or by cleanupTestCase). The guard fires at exit, which is
//! exactly when "still rendering during static teardown" matters.
std::atomic<bool> g_engineTeardownOwed{false};

//! atexit guard: an engine still alive at process exit means cleanupTestCase() did not run
//! (round-1 review: the bare exit segfault is racy and misses the defect on ordinary runs).
//! Fails the process with a message instead of depending on whether the use-after-free
//! happens to fault. Reads only the Engine statics and the atomic - safe this early in exit.
void failIfEngineAliveAtExit()
{
	if (lmms::Engine::audioEngine() != nullptr || lmms::Engine::getSong() != nullptr)
	{
		std::fprintf(stderr,
			"SampleClipRecordTeardownTest: engine still alive at process exit; "
			"cleanupTestCase() must destroy it before statics are torn down\n");
		std::_Exit(3);
	}
}

//! An armed clip with both record-handle slots filled, taken out of its track's clip list so the
//! test alone deletes it (the same removal Track::loadTrack performs when an armed clip is rebuilt),
//! plus the track it belonged to.
lmms::SampleClip* armedClipOutsideItsTrack(lmms::SampleTrack** trackOut)
{
	auto* track = new lmms::SampleTrack(lmms::Engine::getSong());
	auto* clip = dynamic_cast<lmms::SampleClip*>(track->createClip(lmms::TimePos(0)));
	if (clip == nullptr) { delete track; *trackOut = nullptr; return nullptr; }
	// The arm transition: armRecordTake() -> prepareRecordTake() fills m_preparedRecord AND
	// m_spareRecord, so both slots hold a handle.
	clip->setRecord(true);
	track->removeClip(clip);
	*trackOut = track;
	return clip;
}

} // namespace


class SampleClipRecordTeardownTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// The cases below need a real AudioEngine (change lock, play-handle lists). Qt needs a
		// platform plugin for that even though the test is guiless, which tests/CMakeLists.txt
		// arranges with QT_QPA_PLATFORM=offscreen, as for RecordingRealtimeTest.
		lmms::Engine::init(true);
		QVERIFY2(lmms::Engine::audioEngine() != nullptr, "engine failed to initialise");
		// The engine is now owed a teardown: register the atexit guard that fails the
		// process if cleanupTestCase() leaves it alive (see failIfEngineAliveAtExit).
		g_engineTeardownOwed.store(true, std::memory_order_release);
		QVERIFY(std::atexit(&failIfEngineAliveAtExit) == 0);
	}

	//! Join the audio device thread and tear the engine down before the process does:
	//! initTestCase() started a real engine (its dummy device thread renders until
	//! stopProcessing()), so without this the render thread is still iterating the static
	//! worker list while static teardown frees it, and the process segfaults after every
	//! case has passed (docs/m0-blocker-fixes-2026-10-09/heap-audioports.md).
	//! Idempotent on purpose: Engine::destroy() dereferences s_projectJournal first
	//! (src/core/Engine.cpp:119), so a second call would crash; the lifecycle case below
	//! destroys and re-inits, and this guard keeps a double teardown safe (the
	//! DelayControlsTest precedent at tests/src/plugins/DelayControlsTest.cpp:60).
	void cleanupTestCase()
	{
		if (lmms::Engine::getSong() != nullptr)
		{
			lmms::Engine::destroy();
			g_engineTeardownOwed.store(false, std::memory_order_release);
		}
	}

	//! Cluster testfix-SampleClipRecordTeardownTest (round 2): the missing-teardown defect
	//! is detected deterministically, not by hoping the exit-time race faults. This case
	//! (a) proves the cleanupTestCase slot exists in the meta-object, so removing it fails
	//! here; (b) proves the engine is a live, rendering engine (device isRunning), so the
	//! atexit guard has something real to forbid; (c) destroys and re-inits the engine and
	//! leaves a LIVE engine for cleanupTestCase() - if that slot is gone or empty, the
	//! atexit guard fails the process at exit, on every run, without allocator tricks.
	void engineTeardownIsOwnedByCleanupTestCase()
	{
		// (a) The slot must exist: QtTest invokes cleanupTestCase only when it does.
		const int slotIndex = metaObject()->indexOfSlot("cleanupTestCase()");
		QVERIFY2(slotIndex >= 0,
			"cleanupTestCase() slot is missing, so the engine started in initTestCase() "
			"would still be rendering during static teardown");

		// (b) The premise: a real, running engine whose render thread must be joined.
		lmms::AudioEngine* engine = lmms::Engine::audioEngine();
		QVERIFY(engine != nullptr);
		QVERIFY2(engine->audioDev() != nullptr && engine->audioDev()->isRunning(),
			"the device is not running, so there is no render thread to join");

		// (c) Leave a live engine for cleanupTestCase(): destroy, then re-init. After
		// destroy() the statics are null (deleteHelper, include/Engine.h:143-148), so the
		// re-init below is a fresh start, not a double-init.
		lmms::Engine::destroy();
		QVERIFY2(lmms::Engine::audioEngine() == nullptr && lmms::Engine::getSong() == nullptr,
			"destroy() left a live engine behind");
		g_engineTeardownOwed.store(false, std::memory_order_release);
		lmms::Engine::init(true);
		QVERIFY2(lmms::Engine::audioEngine() != nullptr, "re-init failed");
		QVERIFY2(lmms::Engine::audioEngine()->audioDev() != nullptr
			&& lmms::Engine::audioEngine()->audioDev()->isRunning(),
			"the re-initialised device is not running");
		g_engineTeardownOwed.store(true, std::memory_order_release);
		// Deliberately no teardown here: cleanupTestCase() owns it, and the atexit guard
		// fails the process if it does not happen.
	}

	//! The teardown completes the takes the clip was carrying: an unclaimed handle queues its
	//! take when it is deleted, and the main-thread reaper counts it. Nothing is leaked, and no
	//! take is silently dropped.
	void deletingAnArmedClipQueuesBothPreparedTakes()
	{
		lmms::SampleTrack* track = nullptr;
		lmms::SampleClip* clip = armedClipOutsideItsTrack(&track);
		QVERIFY(clip != nullptr);
		QVERIFY2(clip->isRecord(), "the clip did not arm, so it carries no prepared takes");

		// A clean queue: what the reaper counts below is this clip's own two handles.
		lmms::SampleRecordHandle::pumpTakes();
		const qulonglong reapedBefore = lmms::SampleRecordHandle::takesReaped();

		delete clip;
		lmms::SampleRecordHandle::reapRetiredTakes();

		const qulonglong queued = lmms::SampleRecordHandle::takesReaped() - reapedBefore;
		QCOMPARE(queued, qulonglong{2});

		lmms::SampleRecordHandle::pumpTakes();  // forgets the destroyed clip
		delete track;
	}

	//! Cluster new-p15-177: the destructor frees its handles only after the render period that
	//! may claim them has finished. A render period owns the engine's change lock for its whole
	//! duration (AudioEngine::renderNextPeriod), and SampleTrack::play() claims a take under it,
	//! so a destructor that takes the lock cannot free a handle a period is taking.
	void clipDestructionWaitsForTheChangeLockBeforeFreeingHandles()
	{
		lmms::AudioEngine* engine = lmms::Engine::audioEngine();
		QVERIFY(engine != nullptr);
		lmms::SampleTrack* track = nullptr;
		lmms::SampleClip* clip = armedClipOutsideItsTrack(&track);
		QVERIFY(clip != nullptr);
		QVERIFY2(clip->isRecord(), "the clip did not arm, so it carries no prepared takes");

		// A clean queue: a take the reaper counts below was queued by this destruction.
		lmms::SampleRecordHandle::pumpTakes();
		const qulonglong reapedBefore = lmms::SampleRecordHandle::takesReaped();

		std::atomic<bool> deleted{false};
		std::thread deleter;
		int freedWhileThePeriodHeldTheModel = -1;
		bool reachedTheLock = false;
		{
			// What renderNextPeriod() holds while SampleTrack::play() claims a take.
			const auto renderPeriod = engine->requestChangesGuard();
			deleter = std::thread([clip, &deleted] {
				delete clip;
				deleted.store(true, std::memory_order_release);
			});
			// The decision point: the destructor has parked on the change lock (modelChangeWaiters()
			// reports it), so everything it freed before asking for the lock is already done.
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (engine->modelChangeWaiters() == 0 && !deleted.load(std::memory_order_acquire)
				&& std::chrono::steady_clock::now() < deadline)
			{
				// Yield instead of spinning: under load a tight loop can starve the
				// deleter thread that must reach the lock (the sibling tests at
				// tests/src/plugins/PatmanLoadTest.cpp and tests/src/core/RackTest.cpp
				// poll the same seam this way). The decision is still on the state
				// (modelChangeWaiters/deleted), never on elapsed time.
				std::this_thread::yield();
			}
			reachedTheLock = engine->modelChangeWaiters() > 0;
			// The frees that happened while the period still owned the model.
			lmms::SampleRecordHandle::reapRetiredTakes();
			freedWhileThePeriodHeldTheModel = static_cast<int>(
				lmms::SampleRecordHandle::takesReaped() - reapedBefore);
		}
		deleter.join();
		const bool finished = deleted.load(std::memory_order_acquire);

		QVERIFY2(finished, "deleting the clip never finished, although the period released the model");
		QVERIFY2(reachedTheLock, "the clip's destructor never asked for the audio engine's change lock");
		QVERIFY2(freedWhileThePeriodHeldTheModel == 0, qPrintable(QStringLiteral(
			"delete clip freed %1 record handle(s) before it waited for the change lock held by the "
			"render period").arg(freedWhileThePeriodHeldTheModel)));

		// And the teardown still hands both takes over, once the period is over.
		lmms::SampleRecordHandle::reapRetiredTakes();
		QCOMPARE(lmms::SampleRecordHandle::takesReaped() - reapedBefore, qulonglong{2});
		lmms::SampleRecordHandle::pumpTakes();
		delete track;
	}
};


QTEST_MAIN(SampleClipRecordTeardownTest)

#include "SampleClipRecordTeardownTest.moc"
