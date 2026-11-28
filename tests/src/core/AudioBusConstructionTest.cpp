/*
 * AudioBusConstructionTest.cpp - constructing a bus on the audio path (cluster new-p15-253)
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

// Cluster new-p15-253: constructing a bus on the audio path must not allocate or free. These tests
// moved out of AudioBusPlayHandleQueueTest.cpp (cluster new-p17-223) to keep that file under the
// file-length gate.

#include <QtTest>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>

// Everything AudioBusHandle.h needs is included first.
#include "AudioBus.h"
#include "AudioEngine.h"
#include "AudioEngineWorkerThread.h"
#include "AudioDevice.h"
#include "BufferManager.h"
#include "Engine.h"
#include "LatencyCompensation.h"
#include "PlayHandle.h"
#include "RealtimeScope.h"
#include "Sample.h"
#include "SampleFrame.h"
#include "SamplePlayHandle.h"
#include "Track.h"
#include "AllocationProbe.h"
#include "AudioBusHandle.h"

using namespace lmms;

class AudioBusConstructionTest : public QObject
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

	//! Cluster new-p15-253 (Luna r6): constructing a bus on the audio path must not allocate or free.
	void realtimeBusConstructionAllocatesNothing()
	{
		auto* engine = Engine::audioEngine();
		const QString name = QStringLiteral("RealtimeCtorBus");
		alignas(AudioBusHandle) std::byte storage[sizeof(AudioBusHandle)];
		AudioBusHandle* bus = nullptr;
		// Cleans up on every return path once the placement construction has succeeded: the
		// control thread registers a pending bus, then the bus is destroyed in its storage.
		// A failing allocation assertion therefore cannot leave a queued, dangling bus.
		struct PlacedBusGuard
		{
			AudioBusHandle*& placed;
			~PlacedBusGuard()
			{
				if (placed == nullptr) { return; }
				auto* engine = Engine::audioEngine();
				engine->serviceAudioBusHandlesOnControlThread();
				engine->renderNextPeriod();
				engine->serviceAudioBusHandlesOnControlThread();
				placed->~AudioBusHandle();
				placed = nullptr;
			}
		};
		PlacedBusGuard placedGuard{bus};
		std::uint64_t allocations = 0;
		std::uint64_t frees = 0;
		bool threw = false;
		try
		{
			const RealtimeScope realtime;
			lmms::test::resetAllocationCount();
			lmms::test::tlCountAllocations = true;
			bus = new (storage) AudioBusHandle(name, true);
		}
		catch (const std::bad_alloc&) { threw = true; }
		lmms::test::tlCountAllocations = false;
		allocations = lmms::test::tlAllocationCount;
		frees = lmms::test::tlFreeCount;

		if (threw)
		{
			QFAIL("the realtime bus constructor threw std::bad_alloc before the control-thread service ran");
		}

		const auto& handles = engine->audioBusHandles();
		const bool listedBeforeService = std::find(handles.begin(), handles.end(), bus) != handles.end();

		// The constructor leaves the storage empty: the control-thread service sizes it.
		QCOMPARE(allocations, std::uint64_t{0});
		QCOMPARE(frees, std::uint64_t{0});
		QVERIFY(bus->buffer().empty());
		QVERIFY(!listedBeforeService);
		QVERIFY(bus->effects() == nullptr);

		// The control-thread service is the only activation point; the render owner is not asked to promote.
		engine->serviceAudioBusHandlesOnControlThread();
		const bool listed = std::find(handles.begin(), handles.end(), bus) != handles.end();
		const bool periodSized = bus->buffer().size() == static_cast<std::size_t>(engine->framesPerPeriod());
		const bool hasEffects = bus->effects() != nullptr;

		// Destroyed here, so the guard above must not destroy it again.
		AudioBusHandle* destroyed = bus;
		bus = nullptr;
		destroyed->~AudioBusHandle();
		const bool stillListed = std::find(handles.begin(), handles.end(), destroyed) != handles.end();

		QVERIFY(listed);
		QVERIFY(periodSized);
		QVERIFY(hasEffects);
		QVERIFY(!stillListed);
	}

	//! Cluster new-p15-253 (round 11): the standalone bus is created through the real product
	//! call path - SamplePlayHandle's constructor with ownAudioBusHandle - on the audio path,
	//! with the allocation probe armed. The bus name must be static QStringLiteral data, not a
	//! heap QString built per bus: two live standalone buses share the same name bytes. A heap
	//! conversion gives each its own buffer, so the two pointers differ (RED). With
	//! QStringLiteral they are the same static data (GREEN). Qt's implicitly shared strings
	//! allocate through malloc, which the operator-new probe cannot see (docs/KNOWN-LIMITATIONS.md,
	//! "The allocation probe"), so the pointer identity is the observable for the name.
	void realtimeStandaloneBusNameIsStaticAcrossConstructions()
	{
		// A play handle acquires a period-sized buffer; an empty period keeps it out of the
		// probe, so the count below is the two objects only. Restored before the service.
		BufferManager::init(0);
		SampleFrame frames[4] = {};
		Sample* samples[2] = { new Sample(frames, 4, Engine::audioEngine()->baseSampleRate()),
			new Sample(frames, 4, Engine::audioEngine()->baseSampleRate()) };
		SamplePlayHandle* handles[2] = {};
		{
			const RealtimeScope realtime;
			lmms::test::resetAllocationCount();
			lmms::test::tlCountAllocations = true;
			for (int i = 0; i < 2; ++i) { handles[i] = new SamplePlayHandle(samples[i], true); }
		}
		lmms::test::tlCountAllocations = false;
		BufferManager::init(Engine::audioEngine()->framesPerPeriod());
		Engine::audioEngine()->serviceAudioBusHandlesOnControlThread();
		const QChar* firstName = handles[0]->audioBusHandle()->name().constData();
		const QChar* secondName = handles[1]->audioBusHandle()->name().constData();
		QCOMPARE(handles[0]->audioBusHandle()->registrationState(),
			AudioBusHandle::RegistrationState::Registered);
		for (auto* handle : handles) { delete handle; }
		QCOMPARE(lmms::test::tlAllocationCount, std::uint64_t{4});
		QVERIFY2(firstName == secondName,
			"each standalone bus built its own heap QString name; the call site is not QStringLiteral");
	}
};

QTEST_GUILESS_MAIN(AudioBusConstructionTest)
#include "AudioBusConstructionTest.moc"
