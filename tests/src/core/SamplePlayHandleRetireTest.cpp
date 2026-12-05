/*
 * SamplePlayHandleRetireTest.cpp - the engine's disposal of a heap-backed sample play handle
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

/*! Cluster new-p15-181. The engine disposes a finished play handle ON THE AUDIO THREAD:
 *  AudioEngine::renderStageEffects (src/core/AudioEngine.cpp:1151) walks its list inside
 *  renderNextPeriod's RealtimeScope (src/core/AudioEngine.cpp:1228) and calls disposePlayHandle()
 *  (src/core/AudioEngine.cpp:453), whose last line is `delete handle` (src/core/AudioEngine.cpp:468)
 *  for every handle that is neither pooled nor a note. Destroying a SamplePlayHandle is not free:
 *  a comped clip's slipped spans own a CompSlipReaders, which CompSlipReaders::create() allocates
 *  (src/core/CompSlip.cpp:44), and a pre-faded or looped clip an optional Sample snapshot
 *  (include/SamplePlayHandle.h:329,339) whose buffer the handle may be the last owner of. Handing
 *  that memory back to the allocator on the audio thread can take the allocator's lock.
 *
 *  The engine's own contract for this is PlayHandle::handOverToOwner() (include/PlayHandle.h:91,
 *  "the handle's owner frees it: the engine then drops its reference without deleting it"), which
 *  disposePlayHandle() asks before it deletes (src/core/AudioEngine.cpp:463).
 *
 *  RED before the fix: handOverToOwner() is the base's false, so the engine's `delete` frees the
 *  readers and the handle on the render path. The test uses no new API on purpose, so the reverted
 *  tree still compiles; and it is self-validating: with the fix in place the first assertion can
 *  only hold if the handle really owned heap-backed state, because an ordinary handle is still
 *  deleted there (the last check).
 */

#include <QtTest>

#include <QTemporaryDir>
#include <QVector>

#include <memory>
#include <new>
#include <vector>

#include "AllocationProbe.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "BufferManager.h"
#include "Engine.h"
#include "MidiPlayback.h"
#include "NotePlayHandle.h"
#include "RealtimeScope.h"
#include "Sample.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TakeLane.h"
#include "TakeLaneTestSupport.h"   // the shared take-lane fixtures
#include "Track.h"

using namespace lmms;

namespace
{

//! A sample handle bigger than one slab slot: SamplePlayHandle::operator new must put it on the heap.
class OversizedSampleHandle final : public SamplePlayHandle
{
public:
	using SamplePlayHandle::SamplePlayHandle;

private:
	char m_ballast[sizeof(SamplePlayHandle)] = {};
};


constexpr std::size_t SlabBound = SamplePlayHandle::MaxStorageChunks * SamplePlayHandle::StorageChunkSlots + 1;

//! Takes every free slab slot with a handle kept in @a held (reserved by the caller). False when the slab never ran dry.
bool fillTheSlab(Sample* sample, std::vector<SamplePlayHandle*>& held)
{
	for (std::size_t i = 0; i < SlabBound; ++i)
	{
		SamplePlayHandle* const handle = new (std::nothrow) SamplePlayHandle(sample, false);
		if (handle == nullptr) { return true; }
		held.push_back(handle);
	}
	return false;
}

void deleteAll(std::vector<SamplePlayHandle*>& held)
{
	for (SamplePlayHandle* handle : held) { delete handle; }
	held.clear();
}

//! What one request to an empty slab measured.
struct ExhaustionReport
{
	bool refused = false;
	std::uint64_t allocations = 0;
	std::uint64_t exhaustions = 0;
	std::uint64_t heapBacked = 0;
	bool heapHandleOffSlab = false;
	bool toppedUp = false;
	bool servedAfterTopUp = false;
};

//! One nothrow request with the probe armed, then a throwing one, then the control thread's top-up and a last request.
ExhaustionReport requestFromAnEmptySlab(Sample* sample)
{
	ExhaustionReport report;
	const std::uint64_t exhaustionsBefore = SamplePlayHandle::storageExhaustions();
	lmms::test::resetAllocationCount();
	lmms::test::tlCountAllocations = true;
	SamplePlayHandle* const refused = new (std::nothrow) SamplePlayHandle(sample, false);
	lmms::test::tlCountAllocations = false;
	report.refused = refused == nullptr;
	report.allocations = lmms::test::tlAllocationCount;
	report.exhaustions = SamplePlayHandle::storageExhaustions() - exhaustionsBefore;
	delete refused;

	const std::uint64_t heapBefore = SamplePlayHandle::heapBackedAllocations();
	SamplePlayHandle* const heap = new SamplePlayHandle(sample, false);
	report.heapBacked = SamplePlayHandle::heapBackedAllocations() - heapBefore;
	report.heapHandleOffSlab = !heap->isSlabBacked();
	delete heap;

	report.toppedUp = SamplePlayHandle::topUpStorageOnControlThread();
	SamplePlayHandle* const served = new (std::nothrow) SamplePlayHandle(sample, false);
	report.servedAfterTopUp = served != nullptr && served->isSlabBacked();
	delete served;
	return report;
}

//! One sample track holding @a count clips (the clips share nothing); nullptr when one could not be made.
Track* addSampleClips(int count)
{
	Track* const track = Track::create(Track::Type::Sample, Engine::getSong());
	for (int i = 0; track != nullptr && i < count; ++i)
	{
		if (track->createClip(TimePos(i)) == nullptr) { return nullptr; }
	}
	return track;
}

//! A sample track with one clip at tick 0 holding @a frames frames of a constant 0.5 signal.
SampleClip* addConstantSignalClip(std::size_t frames)
{
	Track* const track = Track::create(Track::Type::Sample, Engine::getSong());
	auto* const clip = track != nullptr ? dynamic_cast<SampleClip*>(track->createClip(TimePos(0))) : nullptr;
	if (clip == nullptr) { return nullptr; }
	const std::vector<SampleFrame> signal(frames, SampleFrame(0.5f, 0.5f));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(signal.data(), signal.size(), Engine::audioEngine()->baseSampleRate()));
	return clip;
}

//! What the first period of a song whose clip finds the slab empty measured.
struct StarvedStartReport
{
	bool filled = false;
	bool clipPlaying = true;
	std::uint64_t overflows = 0;
	std::uint64_t allocations = 0;
	bool playingAfterwards = false;
};

//! Plays the song with the slab empty (one period, probe armed), frees the slab, renders one more period.
StarvedStartReport playWithAnEmptySlab(SampleClip* clip, Sample* filler)
{
	StarvedStartReport report;
	std::vector<SamplePlayHandle*> held;
	held.reserve(SlabBound);
	report.filled = fillTheSlab(filler, held);
	AudioEngine* const engine = Engine::audioEngine();
	const std::uint64_t overflowsBefore = engine->sampleVoiceOverflows();
	Song* const song = Engine::getSong();
	song->setPlayPos(0, Song::PlayMode::Song);
	MidiPlayback::instance().stopped();
	song->playSong();
	lmms::test::resetAllocationCount();
	lmms::test::tlCountAllocations = true;
	engine->renderNextPeriod();
	lmms::test::tlCountAllocations = false;
	report.allocations = lmms::test::tlAllocationCount;
	report.clipPlaying = clip->isPlaying();
	report.overflows = engine->sampleVoiceOverflows() - overflowsBefore;
	deleteAll(held);
	engine->renderNextPeriod();
	report.playingAfterwards = clip->isPlaying();
	song->stop();
	return report;
}

} // namespace

class SamplePlayHandleRetireTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();  // the test drives the periods itself
		BufferManager::init(Engine::audioEngine()->framesPerPeriod());
		NotePlayHandleManager::init();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! A comped take clip's slipped span gives its handle a CompSlipReaders (heap). Where the engine
	//! disposes a finished handle - the render path, inside a RealtimeScope - nothing may reach the
	//! allocator; the control-thread service point then frees it.
	void disposingASlippedCompHandleDoesNotFreeOnTheRenderPath()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVector<SampleClip*> clips;
		SampleTrack* const track = taketest::makeTakeTrack(dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		QCOMPARE(static_cast<int>(clips.size()), 1);
		SampleClip* const clip = clips.front();

		// A composite that names this clip's own lane over the clip's whole span, slipped by two ticks:
		// the handle's snapshotComp() then creates its CompSlipReaders (SamplePlayHandle.cpp:382).
		TakeLaneModel& comp = track->takeLanes();
		const int lane = comp.addLane(QStringLiteral("Slipped"));
		QVERIFY(lane >= 0);
		clip->setLaneIndex(lane);
		QVERIFY(comp.selectSegment(clip->startPosition().getTicks(), clip->endPosition().getTicks(), lane, 2));

		auto* handle = new SamplePlayHandle(clip, clip->sampleWindow());

		// The engine's disposal, run exactly where the engine runs it: hand the handle over, else delete
		// it (AudioEngine::disposePlayHandle's own two lines, src/core/AudioEngine.cpp:463-468).
		std::uint64_t freesOnRenderPath = 0;
		{
			const RealtimeScope realtime;
			lmms::test::resetAllocationCount();
			lmms::test::tlCountAllocations = true;
			if (!handle->handOverToOwner()) { delete handle; }
			freesOnRenderPath = lmms::test::tlFreeCount;
			lmms::test::tlCountAllocations = false;
		}
		QVERIFY2(freesOnRenderPath == 0,
			"the engine's disposal handed the handle's heap state back to the allocator on the audio thread");

		// The control-thread service point (src/core/AudioEngine.cpp:1628; the engine's 100 ms timer
		// calls it) frees what the render path retired.
		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		Engine::audioEngine()->serviceAudioBusHandlesOnControlThread();
		const std::uint64_t freesOnControlThread = lmms::test::tlFreeCount;
		lmms::test::tlCountAllocations = false;
		QVERIFY2(freesOnControlThread > 0, "the retired handle was never freed: its state leaked");

		// An ordinary handle owns nothing heap-backed: the engine still deletes it where it always did, so
		// the common path (a clip with no comp slip, no pre-fades and no audio loop) is unchanged.
		SampleFrame frames[4] = {};
		Sample plainSample(frames, 4, Engine::audioEngine()->baseSampleRate());
		SamplePlayHandle* const plain = new (std::nothrow) SamplePlayHandle(&plainSample, false);
		QVERIFY(plain != nullptr);
		bool handedOver = true;
		{
			const RealtimeScope realtime;
			handedOver = plain->handOverToOwner();
		}
		delete plain;
		QVERIFY2(!handedOver,
			"an ordinary handle was retired too: every plain sample handle would now be freed a timer tick later");
	}

	//! Every SampleClip is one more handle that may play at once: creating clips grows the slab ahead of them, on the
	//! creating (control) thread, and deleting them gives the demand back.
	void demandGrowsStorageAheadOfUse()
	{
		Engine::getSong()->clearProject();
		const std::size_t demandBefore = SamplePlayHandle::storageDemand();
		Track* const track = addSampleClips(200);
		const std::size_t demandWith = SamplePlayHandle::storageDemand();
		const std::size_t capacityWith = SamplePlayHandle::storageCapacity();
		Engine::getSong()->clearProject();
		const std::size_t demandAfter = SamplePlayHandle::storageDemand();
		QVERIFY(track != nullptr);
		QCOMPARE(demandWith, demandBefore + 200);
		QVERIFY2(capacityWith >= demandWith + SamplePlayHandle::StorageHeadroomSlots,
			"the slab was not grown ahead of the clips that can start handles");
		QCOMPARE(demandAfter, demandBefore);
	}

	//! The realtime form of new never reaches the heap: with the slab empty it returns nullptr, counts it and asks for
	//! more; the throwing form (non-realtime callers) still gets the heap; the control thread's top-up refills the slab.
	void anExhaustedSlabRefusesWithoutTheHeapUntilTheControlThreadGrowsIt()
	{
		SampleFrame frames[4] = {};
		Sample sample(frames, 4, Engine::audioEngine()->baseSampleRate());
		QVERIFY2(SamplePlayHandle::storageCapacity() < SamplePlayHandle::MaxStorageChunks * SamplePlayHandle::StorageChunkSlots,
			"the slab is already at its maximum: it cannot grow in this test");
		std::vector<SamplePlayHandle*> held;
		held.reserve(SlabBound);
		const bool ranDry = fillTheSlab(&sample, held);
		const ExhaustionReport report = ranDry ? requestFromAnEmptySlab(&sample) : ExhaustionReport{};
		deleteAll(held);
		QVERIFY2(ranDry, "the slab never ran dry");
		QVERIFY2(report.refused, "the nothrow new did not return nullptr from an empty slab");
		QVERIFY2(report.allocations == 0, "the nothrow new reached the allocator");
		QCOMPARE(report.exhaustions, std::uint64_t(1));
		QCOMPARE(report.heapBacked, std::uint64_t(1));
		QVERIFY2(report.heapHandleOffSlab, "the throwing new did not place the handle on the heap");
		QVERIFY2(report.toppedUp, "the control thread's top-up added no storage");
		QVERIFY2(report.servedAfterTopUp, "the nothrow new was not served by the grown slab");
	}

	//! The scheduling path: a clip that finds no slot clears its latch and counts an overflow, without allocating, and
	//! starts on the next pass once a slot is free.
	void aSampleClipThatFindsNoStorageStartsOnALaterPass()
	{
		Engine::getSong()->clearProject();
		SampleClip* const clip = addConstantSignalClip(20000);
		SampleFrame frames[4] = {};
		Sample filler(frames, 4, Engine::audioEngine()->baseSampleRate());
		const StarvedStartReport report = clip != nullptr ? playWithAnEmptySlab(clip, &filler) : StarvedStartReport{};
		Engine::getSong()->clearProject();
		QVERIFY(clip != nullptr);
		QVERIFY2(report.filled, "the slab never ran dry");
		QVERIFY2(!report.clipPlaying, "the clip started although the slab had no slot");
		QVERIFY2(report.overflows >= 1, "the missed start was not counted as an overflow");
		QCOMPARE(report.allocations, std::uint64_t(0));
		QVERIFY2(report.playingAfterwards, "the clip did not start on the pass after a slot was freed");
	}

	//! A handle on the heap (a preview, a slab overflow, a derived class) is retired on the render path, not freed there.
	void aHeapBackedHandleDisposedOnTheRenderPathIsRetiredNotFreed()
	{
		SampleFrame frames[4] = {};
		Sample sample(frames, 4, Engine::audioEngine()->baseSampleRate());
		SamplePlayHandle* const handle = new OversizedSampleHandle(&sample, false);
		const bool offSlab = !handle->isSlabBacked();
		bool handedOver = false;
		std::uint64_t frees = 1;
		{
			const RealtimeScope realtime;
			lmms::test::resetAllocationCount();
			lmms::test::tlCountAllocations = true;
			handedOver = handle->handOverToOwner();
			lmms::test::tlCountAllocations = false;
			frees = lmms::test::tlFreeCount;
		}
		if (!handedOver) { delete handle; }
		const std::size_t reclaimed = SamplePlayHandle::reclaimRetired();
		QVERIFY(offSlab);
		QVERIFY2(handedOver, "a heap-backed handle was not handed over on the render path");
		QCOMPARE(frees, std::uint64_t(0));
		QVERIFY2(reclaimed >= 1, "the retired handle was not freed by the control thread");
	}

	//! A slab-backed handle without heap state is still deleted where it always was: giving its slot back frees nothing.
	void aSlabBackedHandleIsStillDeletedInPlace()
	{
		SampleFrame frames[4] = {};
		Sample sample(frames, 4, Engine::audioEngine()->baseSampleRate());
		SamplePlayHandle* const handle = new (std::nothrow) SamplePlayHandle(&sample, false);
		QVERIFY(handle != nullptr);
		bool handedOver = true;
		std::uint64_t frees = 1;
		{
			const RealtimeScope realtime;
			handedOver = handle->handOverToOwner();
			lmms::test::resetAllocationCount();
			lmms::test::tlCountAllocations = true;
			delete handle;
			lmms::test::tlCountAllocations = false;
			frees = lmms::test::tlFreeCount;
		}
		QVERIFY2(!handedOver, "a slab-backed handle was retired: it would be freed a timer tick late for nothing");
		QCOMPARE(frees, std::uint64_t(0));
	}

	//! A derived class bigger than a slot cannot live in the slab: it goes on the heap, and its delete through the
	//! base pointer (the engine's) frees it there rather than handing a foreign address to the slab.
	void aDerivedClassBiggerThanASlotIsPlacedOnTheHeap()
	{
		SampleFrame frames[4] = {};
		Sample sample(frames, 4, Engine::audioEngine()->baseSampleRate());
		const std::uint64_t before = SamplePlayHandle::heapBackedAllocations();

		PlayHandle* const handle = new OversizedSampleHandle(&sample, false);
		QCOMPARE(SamplePlayHandle::heapBackedAllocations(), before + 1);
		delete handle;
		QCOMPARE(SamplePlayHandle::heapBackedAllocations(), before + 1);

		// The slab is untouched by it: the next ordinary handle is still a slab slot.
		auto* const plain = new SamplePlayHandle(&sample, false);
		QCOMPARE(SamplePlayHandle::heapBackedAllocations(), before + 1);
		delete plain;
	}

	//! The engine deletes a finished handle through a PlayHandle*: that must give the slot back.
	void aHandleDeletedThroughTheBasePointerReturnsItsSlot()
	{
		SampleFrame frames[4] = {};
		Sample sample(frames, 4, Engine::audioEngine()->baseSampleRate());
		const std::uint64_t before = SamplePlayHandle::heapBackedAllocations();

		SamplePlayHandle* const first = new SamplePlayHandle(&sample, false);
		PlayHandle* const asBase = first;
		delete asBase;

		SamplePlayHandle* const second = new SamplePlayHandle(&sample, false);
		QVERIFY2(second == first, "the deleted handle's slot was not handed out again");
		QCOMPARE(SamplePlayHandle::heapBackedAllocations(), before);
		delete second;
	}
};

QTEST_GUILESS_MAIN(SamplePlayHandleRetireTest)
#include "SamplePlayHandleRetireTest.moc"
