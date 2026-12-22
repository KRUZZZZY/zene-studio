/*
 * TakeLaneCompPlaybackTest.cpp - R3.1: the composite PLAYS, and a lane can be auditioned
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

/*! Take lanes were comped into a composite that NOTHING played (include/TakeLane.h said so:
 *  "no playback path consumes the composite yet"). Now each take's play handle snapshots the
 *  spans the composite selects for its lane and sounds only there. Two takes of one passage -
 *  a constant 0.5 on lane 0, 0.25 on lane 1 - sit on top of each other; the composite takes
 *  lane 0 for the first half and lane 1 for the second, and each take is rendered through the
 *  real handle:
 *    * lane 0 sounds in the first half and is SILENT in the second, lane 1 the reverse, and
 *      the two sum to one continuous performance;
 *    * each switch is a short ramp, not a step (no click);
 *    * auditioning lane 1 plays it WHOLE and silences lane 0, and stopping the audition
 *      plays the comp again;
 *    * a track with no composite renders exactly as it did (no gate at all).
 */

#include <QtTest>
#include <QDomDocument>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "../core/AllocationProbe.h"
#include "ArrangementEdits.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiPort.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "SampleWindow.h"
#include "RealtimeScope.h"
#include "Song.h"
#include "TakeLane.h"
#include "TimePos.h"

using namespace lmms;

namespace
{

SampleClip* makeTake(SampleTrack& track, int rate, float level, int lane, int seconds = 2)
{
	auto* clip = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
	Q_ASSERT(clip != nullptr);
	std::vector<SampleFrame> data(static_cast<std::size_t>(seconds * rate), SampleFrame(level, level));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	clip->setLaneIndex(lane);
	return clip;
}

//! A take whose first second is 0.5 and second second is 0.25: where a span reads from shows in its level.
SampleClip* makeStepTake(SampleTrack& track, int rate)
{
	auto* clip = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
	Q_ASSERT(clip != nullptr);
	std::vector<SampleFrame> data(static_cast<std::size_t>(2 * rate), SampleFrame(0.5f, 0.5f));
	std::fill(data.begin() + rate, data.end(), SampleFrame(0.25f, 0.25f));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	return clip;
}

//! A long take in three level bands (0.5 / 0.25 / 0.75 by source thirds): where a slipped span
//! reads from shows in its level, and a slip of a third of the take moves a first-band span into
//! the second band.
SampleClip* makeBandedTake(SampleTrack& track, int rate, int seconds = 20)
{
	auto* clip = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
	Q_ASSERT(clip != nullptr);
	std::vector<SampleFrame> data(static_cast<std::size_t>(seconds * rate));
	const std::size_t third = data.size() / 3;
	for (std::size_t i = 0; i < data.size(); ++i)
	{
		const float level = i < third ? 0.5f : (i < 2 * third ? 0.25f : 0.75f);
		data[i] = SampleFrame(level, level);
	}
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	return clip;
}

std::vector<SampleFrame> render(SampleClip* clip)
{
	SamplePlayHandle handle(clip, clip->sampleWindow());
	const auto total = static_cast<int>(handle.totalFrames());
	std::vector<SampleFrame> out;
	std::vector<SampleFrame> buffer(512);
	for (int guard = 0; static_cast<int>(handle.framesDone()) < total && guard < total / 512 + 16; ++guard)
	{
		std::fill(buffer.begin(), buffer.end(), SampleFrame(0.0f, 0.0f));
		handle.play(std::span<SampleFrame>(buffer));
		out.insert(out.end(), buffer.begin(), buffer.end());
	}
	out.resize(static_cast<std::size_t>(total));
	return out;
}

double meanLevel(const std::vector<SampleFrame>& data, std::size_t from, std::size_t to)
{
	double sum = 0.0;
	for (std::size_t i = from; i < to; ++i) { sum += std::fabs(data[i][0]); }
	return to > from ? sum / static_cast<double>(to - from) : 0.0;
}

//! The keys of @a track's note play handles alive now.
QList<int> noteKeys(const InstrumentTrack* track)
{
	QList<int> keys;
	for (PlayHandle* handle : Engine::audioEngine()->playHandles())
	{
		auto* note = dynamic_cast<NotePlayHandle*>(handle);
		if (note != nullptr && note->instrumentTrack() == track) { keys << note->key(); }
	}
	std::sort(keys.begin(), keys.end());
	return keys;
}
//! Play the arrangement from @a tick; the keys the track has sounding then.
QList<int> playFrom(InstrumentTrack* track, int tick)
{
	Song* song = Engine::getSong();
	song->setPlayPos(tick, Song::PlayMode::Song);
	song->playSong();
	for (int period = 0; period < 3; ++period) { Engine::audioEngine()->renderNextPeriod(); }
	const QList<int> keys = noteKeys(track);
	song->stop();
	for (int period = 0; period < 64 && !noteKeys(track).isEmpty(); ++period) { Engine::audioEngine()->renderNextPeriod(); }
	return keys;
}

//! Cluster new-p12-220: a composite as wide as the authoring paths allow - @a laneCount lanes over
//! @a segmentCount one-tick segments that cycle the lanes before the last one, whose ONLY segment is the
//! final one. Nothing merges (neighbouring segments take different lanes), so the composite keeps every
//! segment, and the last lane is the ordered scan's worst case: it is named by the final segment only.
void buildWideComposite(TakeLaneModel& comp, int laneCount, int segmentCount)
{
	for (int lane = 0; lane < laneCount; ++lane) { QVERIFY(comp.addLane() >= 0); }
	for (int i = 0; i < segmentCount; ++i)
	{
		const int lane = i + 1 < segmentCount ? i % (laneCount - 1) : laneCount - 1;
		QVERIFY2(comp.selectSegment(i, i + 1, lane),
			qPrintable(QStringLiteral("the composite refused span %1 on lane %2").arg(i).arg(lane)));
	}
}

//! The answer the render path used to compute: walk the composite and stop at the first segment naming
//! @a laneIndex. The reference this cluster's index has to agree with.
bool orderedScanNamesLane(const TakeLaneModel& comp, int laneIndex)
{
	for (const TakeLaneSegment& seg : comp.segments())
	{
		if (seg.laneIndex == laneIndex) { return true; }
	}
	return false;
}

//! Every lane index the model can be asked about (including ones it never handed out) answers exactly
//! as the ordered scan does.
void verifyLookupMatchesScan(const TakeLaneModel& comp, int laneCount)
{
	for (int lane = -1; lane <= laneCount + 1; ++lane)
	{
		int probes = 0;
		const bool named = comp.laneInComposite(lane, &probes);
		QVERIFY2(named == orderedScanNamesLane(comp, lane),
			qPrintable(QStringLiteral("laneInComposite(%1) answers %2, the composite names it %3")
				.arg(lane).arg(named).arg(!named)));
		QVERIFY(probes >= 0);
	}
}
} // namespace

class TakeLaneCompPlaybackTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		m_rate = Engine::audioEngine()->outputSampleRate();
		Engine::audioEngine()->audioDev()->stopProcessing();
		NotePlayHandleManager::init();
	}

	void cleanupTestCase() { Engine::destroy(); }

	void theCompositePlaysEachLaneOnlyWhereItIsSelected()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* first = makeTake(track, m_rate, 0.5f, 0);
		SampleClip* second = makeTake(track, m_rate, 0.25f, 1);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane(QStringLiteral("take 1"));
		comp.addLane(QStringLiteral("take 2"));
		const int half = first->length().getTicks() / 2;
		QVERIFY(comp.selectSegment(0, half, 0));
		QVERIFY(comp.selectSegment(half, first->length().getTicks(), 1));

		const std::vector<SampleFrame> a = render(first);
		const std::vector<SampleFrame> b = render(second);
		QCOMPARE(a.size(), b.size());
		const std::size_t mid = static_cast<std::size_t>(std::llround(half * Engine::framesPerTick(m_rate)));
		const std::size_t guard = 256; // clear of the ramps
		QVERIFY(mid > guard && mid + guard < a.size());
		std::printf("COMP_EVIDENCE lane0 first/second half %.4f / %.4f, lane1 %.4f / %.4f\n",
			meanLevel(a, guard, mid - guard), meanLevel(a, mid + guard, a.size() - guard),
			meanLevel(b, guard, mid - guard), meanLevel(b, mid + guard, a.size() - guard));
		QVERIFY(std::fabs(meanLevel(a, guard, mid - guard) - 0.5) < 1e-6);
		QCOMPARE(meanLevel(a, mid + guard, a.size() - guard), 0.0);
		QCOMPARE(meanLevel(b, guard, mid - guard), 0.0);
		QVERIFY(std::fabs(meanLevel(b, mid + guard, a.size() - guard) - 0.25) < 1e-6);

		// The switch is a ramp: no frame jumps by the full difference in one step.
		float largestStep = 0.0f;
		for (std::size_t i = mid - guard; i < mid + guard; ++i)
		{
			const float here = a[i][0] + b[i][0];
			const float next = a[i + 1][0] + b[i + 1][0];
			largestStep = std::max(largestStep, std::fabs(next - here));
		}
		QVERIFY2(largestStep < 0.05f, qPrintable(QStringLiteral("the lane switch steps by %1").arg(largestStep)));
	}

	void auditioningALanePlaysItWholeAndSilencesTheOthers()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* first = makeTake(track, m_rate, 0.5f, 0);
		SampleClip* second = makeTake(track, m_rate, 0.25f, 1);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane(); comp.addLane();
		QVERIFY(comp.selectSegment(0, first->length().getTicks(), 0));

		comp.setAuditionLane(1);
		const std::vector<SampleFrame> a = render(first);
		const std::vector<SampleFrame> b = render(second);
		QCOMPARE(meanLevel(a, 0, a.size()), 0.0);
		QVERIFY(meanLevel(b, 256, b.size() - 256) > 0.2499);

		comp.setAuditionLane(-1);
		QVERIFY2(meanLevel(render(first), 256, a.size() - 256) > 0.4999, "stopping the audition did not bring the comp back");
	}

	//! Cluster new-p15-196: a take-lane edit cannot run while a render period owns the model.
	//! AudioEngine::renderNextPeriod() holds the change lock for the whole period, and
	//! SampleTrack::play() iterates takeLanes().segments() under it (namedByComposite), so an edit
	//! that did not take that lock could reallocate the segment vector under the audio thread.
	//! The writer is a second thread; modelChangeWaiters() is the seam that reports it reached
	//! requestChangeInModel(), so no sleep or timing decides the outcome (the deadline only turns a
	//! missing lock into a failure instead of a hang).
	void compositeEditsWaitForTheEngineChangeLock()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		TakeLaneModel& comp = track->takeLanes();
		QVERIFY(comp.addLane() >= 0);
		AudioEngine* engine = Engine::audioEngine();
		QVERIFY(engine != nullptr);

		std::atomic<bool> edited{false};
		bool reachedLock = false;
		bool stillBlocked = false;
		bool unchangedUnderLock = false;
		std::thread writer;
		{
			// What renderNextPeriod() holds while SampleTrack::play() walks the composite.
			const auto renderPeriod = engine->requestChangesGuard();
			writer = std::thread([&comp, &edited] {
				comp.selectSegment(0, 96, 0);
				edited.store(true, std::memory_order_release);
			});
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (engine->modelChangeWaiters() == 0 && !edited.load(std::memory_order_acquire)
				&& std::chrono::steady_clock::now() < deadline)
			{
			}
			reachedLock = engine->modelChangeWaiters() == 1;
			stillBlocked = !edited.load(std::memory_order_acquire);
			unchangedUnderLock = comp.segments().empty();
		}
		writer.join();
		QVERIFY2(reachedLock, "a take-lane edit never asked for the audio engine's change lock");
		QVERIFY2(stillBlocked, "a take-lane edit completed while a render period owned the model");
		QVERIFY2(unchangedUnderLock, "the composite changed while a render period owned the model");
		QVERIFY(edited.load(std::memory_order_acquire));
		QCOMPARE(static_cast<int>(comp.segments().size()), 1);
		delete track;
	}

	//! No composite, no gate: the same clip renders byte-for-byte alike on a track with no
	//! lanes and on one whose lanes exist but select nothing (and nothing is auditioned).
	void aTrackWithNoCompositeRendersUnchanged()
	{
		SampleTrack plainTrack(Engine::getSong());
		const std::vector<SampleFrame> plain = render(makeTake(plainTrack, m_rate, 0.5f, 0));
		SampleTrack lanedTrack(Engine::getSong());
		SampleClip* laned = makeTake(lanedTrack, m_rate, 0.5f, 0);
		lanedTrack.takeLanes().addLane();
		const std::vector<SampleFrame> withLanes = render(laned);
		QCOMPARE(withLanes.size(), plain.size());
		for (std::size_t i = 0; i < plain.size(); ++i)
		{
			QVERIFY(withLanes[i][0] == plain[i][0] && withLanes[i][1] == plain[i][1]);
		}
		QVERIFY(std::fabs(meanLevel(plain, 256, plain.size() / 2) - 0.5) < 1e-6);
	}

	//! Cluster new-p14-278, the finding's own case: a MUTED take whose lane the composite names
	//! SOMEWHERE is admitted to the pass by SampleTrack::play (src/tracks/SampleTrack.cpp:281,
	//! namedByComposite :116-123), and the report claimed such a take then sounds over its WHOLE
	//! window, including the span the comp gives to another lane. It does not: the handle the
	//! schedule builds (:304) gates itself to the composite's spans for its own lane
	//! (SamplePlayHandle::snapshotComp src/core/SamplePlayHandle.cpp:350-403, applyComp :406-430,
	//! run by play() at :655-658), so the take is silent wherever the comp does not select it.
	//! And a muted take whose lane NO segment names is not scheduled at all: the admission is not
	//! "any lane mentioned".
	void aMutedTakeSoundsOnlyWhereTheCompositeSelectsItsLane()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeTake(track, m_rate, 0.5f, 1);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane(); comp.addLane();
		const int length = take->length().getTicks();
		const int third = length / 3;
		QVERIFY(third > 0);
		// A gapless comp: the base lane everywhere, the take's OWN lane only in the middle third.
		QVERIFY(comp.selectSegment(0, length, 0));
		QVERIFY(comp.selectSegment(third, 2 * third, 1));
		QCOMPARE(comp.segments().size(), std::size_t{3});
		take->setMuted(true);
		QVERIFY(take->isMuted());

		// The schedule DOES admit the muted take: the composite names its lane somewhere. This is the
		// pass predicate the report points at (SampleTrack::play, src/tracks/SampleTrack.cpp:305-318).
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		QVERIFY2(track.play(TimePos(0), frames, 0, -1),
			"a muted take the composite selects must be scheduled");
		track.updateClips();

		// What that handle renders: the same construction the schedule makes
		// (SampleTrack.cpp:270-275), so the gate is measured over the clip's WHOLE window.
		std::vector<SampleFrame> out;
		std::vector<SampleFrame> buffer(512);
		{
			SamplePlayHandle handle(take, take->sampleWindow());
			const auto total = static_cast<int>(handle.totalFrames());
			for (int guard = 0; static_cast<int>(handle.framesDone()) < total && guard < total / 512 + 16; ++guard)
			{
				std::fill(buffer.begin(), buffer.end(), SampleFrame(0.0f, 0.0f));
				handle.play(std::span<SampleFrame>(buffer));
				out.insert(out.end(), buffer.begin(), buffer.end());
			}
			out.resize(static_cast<std::size_t>(total));
		}

		const auto at = [this](int ticks) { return static_cast<std::size_t>(std::llround(ticks * Engine::framesPerTick(m_rate))); };
		const std::size_t guard = 512;  // clear of the 64-frame comp ramp at each run's edges
		QVERIFY(at(third) > guard && at(2 * third) > at(third) + 2 * guard && at(2 * third) + guard < out.size());
		const double comped = meanLevel(out, at(third) + guard, at(2 * third) - guard);
		const double before = meanLevel(out, guard, at(third) - guard);
		const double after = meanLevel(out, at(2 * third) + guard, out.size() - guard);
		std::printf("MUTED_COMP_EVIDENCE comped[third,2third)=%.4f before=%.4f after=%.4f\n", comped, before, after);
		QVERIFY2(std::fabs(comped - 0.5) < 1e-4, "the take must sound where the comp selects its lane");
		QVERIFY2(before == 0.0, qPrintable(QStringLiteral("the muted take plays outside its comped span: %1").arg(before)));
		QVERIFY2(after == 0.0, qPrintable(QStringLiteral("the muted take plays past its comped span: %1").arg(after)));

		// The other half of the admission rule: no segment names the take's lane, so it is not scheduled.
		SampleTrack unnamedTrack(Engine::getSong());
		SampleClip* unnamed = makeTake(unnamedTrack, m_rate, 0.5f, 1);
		TakeLaneModel& baseOnly = unnamedTrack.takeLanes();
		baseOnly.addLane(); baseOnly.addLane();
		QVERIFY(baseOnly.selectSegment(0, unnamed->length().getTicks(), 0));
		unnamed->setMuted(true);
		QVERIFY2(!unnamedTrack.play(TimePos(0), frames, 0, -1),
			"a muted take no segment names must not be scheduled");
		for (PlayHandle* handle : Engine::audioEngine()->playHandles())
		{
			auto* sampleHandle = dynamic_cast<SamplePlayHandle*>(handle);
			QVERIFY2(sampleHandle == nullptr || !sampleHandle->isFromTrack(&unnamedTrack),
				"a muted take no segment names got a play handle");
		}
	}

	//! The finding's second half: with a composite active the pass predicate admits EVERY clip of a
	//! take group (activeTakeForPlayback, src/tracks/SampleTrack.cpp:126-130), selected or not. Such
	//! a group member is scheduled - and renders SILENCE, not its own window, because its lane has no
	//! span in the composite (SamplePlayHandle::snapshotComp leaves m_compSpanCount at 0 for it).
	void aGroupMemberTheCompositeDoesNotSelectRendersSilence()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* selected = makeTake(track, m_rate, 0.5f, 0);
		SampleClip* unselected = makeTake(track, m_rate, 0.25f, 1);
		const int groupId = selected->id();
		selected->setTakeGroupId(groupId);
		unselected->setTakeGroupId(groupId);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane(); comp.addLane();
		QVERIFY(comp.recordTake(groupId, 0, track.getClips()));
		QVERIFY(comp.recordTake(groupId, 1, track.getClips()));
		QVERIFY(comp.selectSegment(0, selected->length().getTicks(), 0));
		QCOMPARE(comp.segments().size(), std::size_t{1});

		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		QVERIFY(track.play(TimePos(0), frames, 0, -1));
		// Both passes of the group were scheduled: the comp, not the group choice, decides here.
		QVERIFY2(selected->isPlaying() && unselected->isPlaying(),
			"the composite must admit every member of the group");
		track.updateClips();

		const std::vector<SampleFrame> chosen = render(selected);
		const std::vector<SampleFrame> unchosen = render(unselected);
		QCOMPARE(chosen.size(), unchosen.size());
		std::printf("GROUP_COMP_EVIDENCE selected=%.4f unselected=%.4f\n",
			meanLevel(chosen, 256, chosen.size() - 256), meanLevel(unchosen, 0, unchosen.size()));
		QVERIFY(std::fabs(meanLevel(chosen, 256, chosen.size() - 256) - 0.5) < 1e-6);
		QCOMPARE(meanLevel(unchosen, 0, unchosen.size()), 0.0);
	}

	//! A clip assigned to group zero obeys the active-take gate; ordinary clips remain ungated.
	void aZeroIdTakeGroupIsDistinctFromAnOrdinaryClip()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* zeroGroup = makeTake(track, m_rate, 0.5f, 0);
		zeroGroup->setTakeGroupId(0);
		zeroGroup->publishActiveTakeLane(1);
		SampleClip* ordinary = makeTake(track, m_rate, 0.5f, 0);
		ordinary->publishActiveTakeLane(1);
		SamplePlayHandle zeroGroupHandle(zeroGroup, zeroGroup->sampleWindow());
		SamplePlayHandle ordinaryHandle(ordinary, ordinary->sampleWindow());
		std::array<SampleFrame, 512> buffer{};

		const auto renderLevel = [&buffer](SamplePlayHandle& handle) {
			std::fill(buffer.begin(), buffer.end(), SampleFrame(0.0f, 0.0f));
			test::resetAllocationCount();
			test::tlCountAllocations = true;
			{
				const RealtimeScope realtime;
				handle.play(std::span<SampleFrame>(buffer));
			}
			test::tlCountAllocations = false;
			double sum = 0.0;
			for (const SampleFrame& frame : buffer) { sum += std::fabs(frame[0]); }
			return std::pair{test::tlAllocationCount, sum / static_cast<double>(buffer.size())};
		};

		const auto [takeAllocations, takeLevel] = renderLevel(zeroGroupHandle);
		QCOMPARE(takeAllocations, std::uint64_t{0});
		QCOMPARE(takeLevel, 0.0);
		const auto [ordinaryAllocations, ordinaryLevel] = renderLevel(ordinaryHandle);
		QCOMPARE(ordinaryAllocations, std::uint64_t{0});
		QVERIFY(std::fabs(ordinaryLevel - 0.5) < 1e-6);
	}

	//! Existing play handles follow the atomic active-take mirror without allocation or a lock.
	void activeTakeRenderGateIsLockFreeAndAllocationFree()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* first = makeTake(track, m_rate, 0.5f, 0);
		SampleClip* second = makeTake(track, m_rate, 0.25f, 1);
		TakeLaneModel& model = track.takeLanes();
		model.addLane();
		model.addLane();
		const int groupId = first->id();
		first->setTakeGroupId(groupId);
		second->setTakeGroupId(groupId);
		QVERIFY(model.recordTake(groupId, 0, track.getClips()));
		QVERIFY(model.recordTake(groupId, 1, track.getClips()));
		SamplePlayHandle firstHandle(first, first->sampleWindow());
		SamplePlayHandle secondHandle(second, second->sampleWindow());
		std::array<SampleFrame, 512> buffer{};

		const auto playRealtime = [&buffer](SamplePlayHandle& handle) {
			std::fill(buffer.begin(), buffer.end(), SampleFrame(0.0f, 0.0f));
			test::resetAllocationCount();
			test::tlCountAllocations = true;
			{
				const RealtimeScope realtime;
				handle.play(std::span<SampleFrame>(buffer));
			}
			test::tlCountAllocations = false;
			return test::tlAllocationCount;
		};
		const auto renderedLevel = [&buffer] {
		double sum = 0.0;
		for (const SampleFrame& frame : buffer) { sum += std::fabs(frame[0]); }
		return sum / static_cast<double>(buffer.size());
		};
		QCOMPARE(playRealtime(firstHandle), std::uint64_t{0});
		QCOMPARE(renderedLevel(), 0.0);

		QVERIFY(model.selectTake(groupId, 0, track.getClips()));
		QCOMPARE(playRealtime(firstHandle), std::uint64_t{0});	// this handle predates the choice
		QVERIFY(renderedLevel() > 0.49);
		QCOMPARE(playRealtime(secondHandle), std::uint64_t{0});
		QCOMPARE(renderedLevel(), 0.0);
	}

	//! 0.5.0 E2: a slipped segment READS the take slipped. One take, its first half at 0.5 and its second at 0.25,
	//! comped in quarters Q: [0, Q) at its own place, then [Q, 4Q) slipped by 2Q - one segment, one slip. So
	//! [Q, 2Q) reads the take's [3Q, 4Q) (0.25 - unslipped it would be 0.5), and [2Q, 4Q) reads past the take's end
	//! (silence - unslipped it would be 0.25).
	void aSlippedSegmentReadsTheTakeSlipped()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeStepTake(track, m_rate);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane();
		const int quarter = take->length().getTicks() / 4;
		QVERIFY(comp.selectSegment(0, 4 * quarter, 0));
		QVERIFY(comp.selectSegment(quarter, 4 * quarter, 0, 2 * quarter));
		QCOMPARE(comp.segments().size(), std::size_t{2});

		const std::vector<SampleFrame> out = render(take);
		const auto at = [this](int ticks) { return static_cast<std::size_t>(std::llround(ticks * Engine::framesPerTick(m_rate))); };
		const std::size_t guard = 512;  // clear of the comp ramps and the resampler's edges
		QVERIFY(at(4 * quarter) <= out.size());
		std::printf("SLIP_EVIDENCE [0,Q) %.4f  [Q,2Q) %.4f  [2Q+,4Q) %.4f\n", meanLevel(out, guard, at(quarter) - guard),
			meanLevel(out, at(quarter) + guard, at(2 * quarter) - guard), meanLevel(out, at(3 * quarter) - at(quarter) / 2, at(4 * quarter) - guard));
		QVERIFY(std::fabs(meanLevel(out, guard, at(quarter) - guard) - 0.5) < 1e-4);
		QVERIFY(std::fabs(meanLevel(out, at(quarter) + guard, at(2 * quarter) - guard) - 0.25) < 1e-4);
		QVERIFY(meanLevel(out, at(3 * quarter) - at(quarter) / 2, at(4 * quarter) - guard) < 1e-4);

		// The same comp with no slip reads the take at its own place: the slip is the whole difference.
		QVERIFY(comp.selectSegment(quarter, 4 * quarter, 0, 0));
		const std::vector<SampleFrame> plain = render(take);
		QVERIFY(std::fabs(meanLevel(plain, at(quarter) + guard, at(2 * quarter) - guard) - 0.5) < 1e-4);
	}

	//! Cluster new-p8-297-port: CompSlipReaders kept at most 32 slipped spans, so a comp with more
	//! slipped spans rendered the later ones at their own place. 40 slipped spans (every other part,
	//! slipped by half the take into its 0.25 half) separated by unslipped parts (0.5): the 32nd,
	//! 33rd and 40th slipped spans must all read slipped (0.25), the unslipped part beside them 0.5.
	void everySlippedSpanReadsSlippedPastTheFirstThirtyTwo()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeStepTake(track, m_rate);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane();
		const int length = take->length().getTicks();
		const int part = length / 160;
		const int quarter = length / 4;
		QVERIFY(part > 0 && quarter > 0);
		for (int i = 0; i < 80; ++i)
		{
			const int slip = i % 2 == 0 ? 2 * quarter : 0;
			QVERIFY(comp.selectSegment(i * part, (i + 1) * part, 0, slip));
		}
		QCOMPARE(comp.segments().size(), std::size_t{80});

		const std::vector<SampleFrame> out = render(take);
		const auto at = [this](int ticks) { return static_cast<std::size_t>(std::llround(ticks * Engine::framesPerTick(m_rate))); };
		const std::size_t guard = 96;  // clear of the resampler's edges at the part boundaries
		QVERIFY(at(part) > 2 * guard + 16);
		const auto levelIn = [&](int k)
		{ return meanLevel(out, at(k * part) + guard, at((k + 1) * part) - guard); };
		std::printf("SLIPPED_SPAN_EVIDENCE span32(part62)=%.4f span33(part64)=%.4f span40(part78)=%.4f unslipped(part65)=%.4f\n",
			levelIn(62), levelIn(64), levelIn(78), levelIn(65));
		QVERIFY2(std::fabs(levelIn(62) - 0.25) < 1e-4, "the 32nd slipped span must read slipped");
		QVERIFY2(std::fabs(levelIn(64) - 0.25) < 1e-4,
			"the 33rd slipped span played unslipped: spans after the first 32 were ignored");
		QVERIFY2(std::fabs(levelIn(78) - 0.25) < 1e-4,
			"the 40th slipped span played unslipped: spans after the first 32 were ignored");
		QVERIFY2(std::fabs(levelIn(65) - 0.5) < 1e-4, "the unslipped part beside them must read at its own place");
	}

	//! Cluster new-p8-297-port round 3: the slipped spans live in a fixed 256-span window that
	//! refills as playback passes it, so a loaded over-budget composite (513 parts, 257 slipped
	//! spans on lane 0, kept by loadSettings) must still read its 257th slipped span slipped -
	//! and refilling must not allocate or free on the render path. Slipped parts read a third of
	//! the take later (band 0.25 instead of their own band 0.5); the unslipped part between the
	//! 256th and 257th slipped spans reads 0.5.
	void the257thSlippedSpanOfALoadedCompositeReadsSlipped()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeBandedTake(track, m_rate);
		TakeLaneModel& comp = track.takeLanes();
		const int length = take->length().getTicks();
		const int part = std::max(1, length / 2048);
		const int slip = length / 3;
		QVERIFY(part > 0 && slip > 0 && 513 * part <= length);
		QVERIFY(512 * part < length / 3 && 512 * part + slip >= length / 3 && 512 * part + slip < 2 * length / 3);

		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("takelanes"));
		doc.appendChild(element);
		QDomElement lane = doc.createElement(QStringLiteral("z:lane"));
		lane.setAttribute(QStringLiteral("index"), 0);
		element.appendChild(lane);
		for (int i = 0; i < 513; ++i)
		{
			QDomElement segment = doc.createElement(QStringLiteral("z:segment"));
			segment.setAttribute(QStringLiteral("begin"), i * part);
			segment.setAttribute(QStringLiteral("end"), (i + 1) * part);
			segment.setAttribute(QStringLiteral("lane"), 0);
			if (i % 2 == 0) { segment.setAttribute(QStringLiteral("slip"), slip); }
			element.appendChild(segment);
		}
		comp.loadSettings(element);
		QCOMPARE(comp.segments().size(), std::size_t{513});

		SamplePlayHandle handle(take, take->sampleWindow());
		const auto total = static_cast<int>(handle.totalFrames());
		std::vector<SampleFrame> out;
		out.reserve(static_cast<std::size_t>(total) + 512);
		std::vector<SampleFrame> buffer(512);
		const auto at = [this](int ticks) { return static_cast<std::size_t>(std::llround(ticks * Engine::framesPerTick(m_rate))); };
		const auto playUpTo = [&](f_cnt_t limit) {
			while (handle.framesDone() < limit && handle.framesDone() < static_cast<f_cnt_t>(total))
			{
				std::fill(buffer.begin(), buffer.end(), SampleFrame(0.0f, 0.0f));
				handle.play(std::span<SampleFrame>(buffer));
				out.insert(out.end(), buffer.begin(), buffer.end());
			}
		};
		// Warm every reader past the resampler's first periods, then measure the periods that
		// cross the window refill (the chunk crossing the 256th slipped span's end).
		playUpTo(static_cast<f_cnt_t>(at(510 * part)));
		test::resetAllocationCount();
		test::tlCountAllocations = true;
		{
			const RealtimeScope realtime;
			playUpTo(total);
		}
		test::tlCountAllocations = false;
		const std::uint64_t allocations = test::tlAllocationCount;
		const std::uint64_t frees = test::tlFreeCount;
		out.resize(static_cast<std::size_t>(total));

		const std::size_t guard = at(part) / 4;  // clear of the part edges, inside the constant bands
		QVERIFY(at(part) > 2 * guard + 16);
		const auto levelIn = [&](int k)
		{ return meanLevel(out, at(k * part) + guard, at((k + 1) * part) - guard); };
		std::printf("LOADED_SLIP_EVIDENCE span256(part510)=%.4f span257(part512)=%.4f unslipped(part511)=%.4f allocations=%llu frees=%llu\n",
			levelIn(510), levelIn(512), levelIn(511),
			static_cast<unsigned long long>(allocations), static_cast<unsigned long long>(frees));
		QVERIFY2(std::fabs(levelIn(510) - 0.25) < 1e-4, "the 256th slipped span must read slipped");
		QVERIFY2(std::fabs(levelIn(512) - 0.25) < 1e-4,
			"the 257th slipped span of a loaded composite did not read slipped (window refill dropped it)");
		QVERIFY2(std::fabs(levelIn(511) - 0.5) < 1e-4, "the unslipped part beside them must read at its own place");
		QCOMPARE(allocations, std::uint64_t{0});
		QCOMPARE(frees, std::uint64_t{0});
	}

	//! Cluster new-p8-297-port round 3: scheduling a comped clip whose composite has no slipped
	//! spans must not allocate or free on the audio thread. Handle construction runs
	//! CompSlipReaders::create() (SampleTrack::play -> SamplePlayHandle -> snapshotComp), which
	//! settles the composite without allocating and only allocates the readers object when a
	//! qualifying slipped span exists. The control allocation proves the probe can see one.
	void schedulingACompositeWithNoSlippedSpansDoesNotAllocate()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeTake(track, m_rate, 0.5f, 0);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane();
		QVERIFY(comp.selectSegment(0, take->length().getTicks(), 0, 0));  // nonempty composite, no slip

		test::resetAllocationCount();
		test::tlCountAllocations = true;
		void* controlBlock = ::operator new(64);
		const std::uint64_t controlAllocations = test::tlAllocationCount;
		test::tlCountAllocations = false;
		::operator delete(controlBlock);
		QVERIFY(controlBlock != nullptr);
		QVERIFY(controlAllocations > 0);

		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		bool scheduled = false;
		test::resetAllocationCount();
		test::tlCountAllocations = true;
		{
			const RealtimeScope realtime;
			scheduled = track.play(TimePos(0), frames, 0, -1);
		}
		test::tlCountAllocations = false;
		QVERIFY(scheduled);
		QCOMPARE(test::tlAllocationCount, std::uint64_t{0});
		QCOMPARE(test::tlFreeCount, std::uint64_t{0});
		track.updateClips();
	}

	//! Luna cluster 3511: the composite may select more spans of one lane than
	//! SamplePlayHandle::MaxCompSpans could store, and the surplus was dropped SILENTLY -
	//! the tail of a heavily comped take just went missing. 40 lane-0 selections
	//! alternating with lane 1: the first and the LAST of lane 0's spans must both sound.
	void everySelectedSpanSoundsEvenPastTheOldThirtySecondCap()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeTake(track, m_rate, 0.5f, 0);
		makeTake(track, m_rate, 0.25f, 1);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane(); comp.addLane();
		const int part = take->length().getTicks() / 160;
		QVERIFY(part > 0);
		for (int i = 0; i < 80; ++i)
		{
			QVERIFY(comp.selectSegment((2 * i) * part, (2 * i + 1) * part, i % 2));
		}
		// 40 disjoint lane-0 spans, none of them contiguous with the next: the model keeps them apart.
		QCOMPARE(comp.segments().size(), std::size_t{80});

		const std::vector<SampleFrame> out = render(take);
		const auto at = [this](int ticks) { return static_cast<std::size_t>(std::llround(ticks * Engine::framesPerTick(m_rate))); };
		const std::size_t guard = 96;  // clear of the 64-frame comp ramp at both span edges
		QVERIFY(at(part) > 2 * guard + 16);
		//! The level in the middle of the part numbered k, past both of its ramps.
		const auto levelIn = [&](int k)
		{ return meanLevel(out, at(k * part) + guard, at((k + 1) * part) - guard); };
		std::printf("SPAN_EVIDENCE out=%zu span32(=%d)=%.4f span39(=%d)=%.4f lane1(=%d)=%.4f\n",
			out.size(), 4 * 31, levelIn(4 * 31), 4 * 39, levelIn(4 * 39), 4 * 39 + 1, levelIn(4 * 39 + 1));
		// The 32nd span is the last one the old cap could store, the 40th is the one it dropped.
		QVERIFY2(std::fabs(levelIn(4 * 31) - 0.5) < 1e-4, "the 32nd selected span must sound");
		QVERIFY2(std::fabs(levelIn(4 * 39) - 0.5) < 1e-4,
			"the 40th selected span was dropped: the cap silently ignored it");
		// The lane-1 part beside it stays silent: the fix adds no leakage.
		QCOMPARE(levelIn(4 * 39 + 1), 0.0);
	}

	//! Comp authoring must refuse a lane span the fixed render snapshot cannot hold.
	void refusesSelectionsBeyondThePlaybackSpanBudget()
	{
		SampleTrack track(Engine::getSong());
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane(); comp.addLane();
		for (int i = 0; i < 256; ++i)
		{
			QVERIFY(comp.selectSegment(2 * i, 2 * i + 1, 0));
		}

		QVERIFY2(!comp.canSelect(512, 513, 0), "the 257th span cannot be rendered by a play handle");
		QVERIFY(!comp.selectSegment(512, 513, 0));
		QCOMPARE(comp.segments().size(), std::size_t{256});
	}

	//! Rebuild and lane removal are authoring paths too: a result over the budget is refused and the composite is kept.
	void refusesRebuildAndLaneRemovalBeyondThePlaybackSpanBudget()
	{
		SampleTrack rebuilt(Engine::getSong());
		TakeLaneModel& rebuildComp = rebuilt.takeLanes();
		rebuildComp.addLane();
		rebuildComp.addLane();
		for (int i = 0; i < 256; ++i)
		{
			QVERIFY(rebuildComp.selectSegment(2 * i + 1, 2 * i + 2, 1));
		}
		// Gap-filling a [0, 513) span puts 257 base-lane spans around the 256 alternate spans.
		QCOMPARE(rebuildComp.rebuild(0, 513), -1);
		QCOMPARE(rebuildComp.segments().size(), std::size_t{256});

		SampleTrack removed(Engine::getSong());
		TakeLaneModel& removeComp = removed.takeLanes();
		removeComp.addLane();
		removeComp.addLane();
		QVERIFY(removeComp.selectSegment(0, 1, 0));
		for (int i = 0; i < 256; ++i)
		{
			QVERIFY(removeComp.selectSegment(2 * i + 2, 2 * i + 3, 1));
		}
		// Folding the alternate lane into the base leaves 257 separate base spans.
		QVERIFY(!removeComp.removeLane(1));
		QVERIFY(removeComp.hasLane(1));
		QCOMPARE(removeComp.segments().size(), std::size_t{257});
	}

	//! Cluster new-p14-332: the project loader keeps a composite with more than MaxCompositeSpansPerLane spans
	//! on one lane (legacy projects must load unchanged), but the play handle snapshots at most that many
	//! per lane, so the 257th selected span of a loaded project was silent. 513 alternating parts loaded
	//! through loadSettings: the first, the 256th and the 257th lane-0 span must all sound.
	void everySpanOfALoadedOverBudgetCompositeSounds()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeTake(track, m_rate, 0.5f, 0, 20);
		makeTake(track, m_rate, 0.25f, 1, 20);
		TakeLaneModel& comp = track.takeLanes();
		const int part = 2;  // ticks: about 900 frames, well clear of 2 * guard + 16
		QVERIFY(take->length().getTicks() >= 513 * part);

		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("takelanes"));
		doc.appendChild(element);
		for (int index = 0; index < 2; ++index)
		{
			QDomElement lane = doc.createElement(QStringLiteral("z:lane"));
			lane.setAttribute(QStringLiteral("index"), index);
			element.appendChild(lane);
		}
		for (int i = 0; i < 513; ++i)
		{
			QDomElement segment = doc.createElement(QStringLiteral("z:segment"));
			segment.setAttribute(QStringLiteral("begin"), i * part);
			segment.setAttribute(QStringLiteral("end"), (i + 1) * part);
			segment.setAttribute(QStringLiteral("lane"), i % 2);
			element.appendChild(segment);
		}
		comp.loadSettings(element);
		// The loader keeps every span on purpose: that is the contract.
		QCOMPARE(comp.segments().size(), std::size_t{513});

		const std::vector<SampleFrame> out = render(take);
		const auto at = [this](int ticks) { return static_cast<std::size_t>(std::llround(ticks * Engine::framesPerTick(m_rate))); };
		const std::size_t guard = 96;  // clear of the 64-frame comp ramp at both span edges
		QVERIFY(at(part) > 2 * guard + 16);
		QVERIFY(at(513 * part) <= out.size());
		//! The level in the middle of the part numbered k, past both of its ramps.
		const auto levelIn = [&](int k)
		{ return meanLevel(out, at(k * part) + guard, at((k + 1) * part) - guard); };
		std::printf("LOADED_SPAN_EVIDENCE span0=%.4f span510(256th)=%.4f span512(257th)=%.4f lane1(511)=%.4f\n",
			levelIn(0), levelIn(510), levelIn(512), levelIn(511));
		QVERIFY2(std::fabs(levelIn(0) - 0.5) < 1e-4, "the first lane-0 span of a loaded composite must sound");
		QVERIFY2(std::fabs(levelIn(510) - 0.5) < 1e-4, "the 256th lane-0 span of a loaded composite must sound");
		QVERIFY2(std::fabs(levelIn(512) - 0.5) < 1e-4,
			"the 257th lane-0 span of a loaded composite was dropped by the play handle");
		// The lane-1 part beside it stays silent for the lane-0 take.
		QCOMPARE(levelIn(511), 0.0);
	}

	//! Cluster new-p8-211: rebuild() fills the span it is given with the base lane. A filled
	//! gap that touches an existing base-lane segment is the SAME lane at the same slip, so
	//! the two must be one span and one read; left as two, the play handle ramps out and back
	//! in at their shared tick and the take audibly dips though its lane never changed.
	void rebuildMergesFilledGapsIntoTheBaseLaneSoItDoesNotDip()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeTake(track, m_rate, 0.5f, 0);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane();
		comp.addLane();
		const int length = take->length().getTicks();
		const int quarter = length / 4;
		QVERIFY(quarter > 0);
		// The base lane is selected up to Q; the alternate lane occupies [2Q, 3Q). Rebuilding
		// over the whole clip fills [Q, 2Q) with the base lane, touching the base selection.
		QVERIFY(comp.selectSegment(0, quarter, 0));
		QVERIFY(comp.selectSegment(2 * quarter, 3 * quarter, 1));
		const int rebuilt = comp.rebuild(0, length);

		const std::vector<SampleFrame> out = render(take);
		const auto at = [this](int ticks) { return static_cast<std::size_t>(std::llround(ticks * Engine::framesPerTick(m_rate))); };
		const std::size_t guard = 128;  // clear of the 64-frame comp ramp at both span edges
		QVERIFY(at(quarter) > guard && at(2 * quarter) > at(quarter) + 2 * guard && at(2 * quarter) + guard < out.size());
		const double around = meanLevel(out, at(quarter) - guard, at(quarter) + guard);
		std::printf("REBUILD_DIP_EVIDENCE at Q(=%d) %.4f\n", quarter, around);
		QVERIFY2(std::fabs(around - 0.5) < 1e-4,
			qPrintable(QStringLiteral("the base lane dips at the filled gap's shared edge: %1").arg(around)));

		// The model's own invariant says so: [0, Q) and [Q, 2Q) are one base-lane span.
		QCOMPARE(rebuilt, 3);
		QCOMPARE(comp.segments().size(), std::size_t{3});
		QCOMPARE(comp.segments().front().beginTick, 0);
		QCOMPARE(comp.segments().front().endTick, 2 * quarter);
	}

	//! Cluster new-p8-211 round 3: two adjacent same-lane segments with DIFFERENT slips are a
	//! seam in the take's read, not a lane switch. The gate must not ramp across their shared
	//! boundary: the slip still changes what is read there, but the take itself is continuous.
	void adjacentSameLaneDifferentSlipSegmentsDoNotDip()
	{
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeStepTake(track, m_rate);
		TakeLaneModel& comp = track.takeLanes();
		comp.addLane();
		const int quarter = take->length().getTicks() / 4;
		QVERIFY(quarter > 0);
		// [0,2Q) reads the take 2Q ahead: the second (0.25) half. [2Q,4Q) reads it at its own
		// place: the same 0.25 immediately after the boundary, so the audio level is continuous.
		QVERIFY(comp.selectSegment(0, 2 * quarter, 0, 2 * quarter));
		QVERIFY(comp.selectSegment(2 * quarter, 4 * quarter, 0, 0));
		// Different slips are a seam in the read, not one span: the model keeps them apart.
		QCOMPARE(comp.segments().size(), std::size_t{2});

		const std::vector<SampleFrame> out = render(take);
		const auto at = [this](int ticks) { return static_cast<std::size_t>(std::llround(ticks * Engine::framesPerTick(m_rate))); };
		const std::size_t guard = 256;
		QVERIFY(at(quarter) > guard && at(2 * quarter) > at(quarter) + 2 * guard && at(2 * quarter) + 128 < out.size());
		const double slipped = meanLevel(out, guard, at(quarter) - guard);
		const double atSeam = meanLevel(out, at(2 * quarter) - 128, at(2 * quarter) + 128);
		std::printf("SLIP_SEAM_EVIDENCE slipped[0,Q)=%.4f seam(=%d)=%.4f\n", slipped, 2 * quarter, atSeam);
		QVERIFY2(std::fabs(slipped - 0.25) < 1e-4, "the slipped segment must still read the take slipped");
		QVERIFY2(std::fabs(atSeam - 0.25) < 1e-4,
			qPrintable(QStringLiteral("the same-lane slip seam dips: %1").arg(atSeam)));
	}

	//! R3.3: a MIDI take is comped by note - the gate InstrumentTrack::play asks per note.
	void midiNotesPlayWhereTheirLaneIsSelected()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* first = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		auto* second = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(first != nullptr && second != nullptr);
		second->setLaneIndex(1);
		QVERIFY2(track->compPlays(first, 120) && track->compPlays(second, 120),
			"with no composite every note must play");
		TakeLaneModel& comp = track->takeLanes();
		comp.addLane(); comp.addLane();
		QVERIFY(comp.selectSegment(0, 96, 0));
		QVERIFY(comp.selectSegment(96, 192, 1));
		QVERIFY(track->compPlays(first, 50));
		QVERIFY(!track->compPlays(first, 120));
		QVERIFY(!track->compPlays(second, 50));
		QVERIFY(track->compPlays(second, 120));
		comp.setAuditionLane(1);
		QVERIFY(!track->compPlays(first, 50));
		QVERIFY(track->compPlays(second, 50));
		comp.setAuditionLane(-1);
		delete track;
	}

	//! Cluster new-p16-89: the arrangement's clip collection must not grow on the audio thread.
	void clipCollectionDoesNotAllocateOnTheAudioThread()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		QVERIFY(track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setAutoResize(false); clip->changeLength(TimePos(384));
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		test::resetAllocationCount();
		test::tlCountAllocations = true;
		{
			const RealtimeScope realtime;
			track->play(TimePos(0), frames, 0, -1);
		}
		test::tlCountAllocations = false;
		QCOMPARE(test::tlAllocationCount, std::uint64_t{0});
		delete track;
	}

	//! Cluster 4172: a controller lane of a take the composite does not select never reaches the instrument.
	void controllerLanesFollowTheComposite()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		QVERIFY(track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setAutoResize(false); clip->changeLength(TimePos(384));
		clip->setLaneIndex(1);
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{0, 64}});
		TakeLaneModel& comp = track->takeLanes();
		comp.addLane(); comp.addLane();
		QVERIFY(comp.selectSegment(0, 384, 0));
		MidiPort* port = track->midiPort();
		port->setOutputChannel(6);
		port->setMode(MidiPort::Mode::Output);
		const quint64 written = port->outputEventsWritten();
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		QVERIFY(!track->play(TimePos(0), frames, 0, -1));
		QCOMPARE(port->outputEventsWritten(), written);
		// Auditioning the take's own lane must still play its controllers (the gate is the comp, not the feature).
		comp.setAuditionLane(1);
		track->play(TimePos(1), frames, 0, -1);
		QCOMPARE(port->outputEventsWritten(), written + 1);
		comp.setAuditionLane(-1);
		delete track;
	}

	//! Cluster new-p10-181: the composite switching A -> B -> A must put A's held value back on the
	//! instrument: A's own "already sent" cache must not hide it after B moved the controller.
	void controllerValueIsRestoredWhenTheCompReturnsToALane()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		QVERIFY(track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr);
		auto* clipA = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		auto* clipB = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clipA != nullptr && clipB != nullptr);
		for (MidiClip* clip : {clipA, clipB}) { clip->setAutoResize(false); clip->changeLength(TimePos(384)); }
		clipA->setLaneIndex(0);
		clipB->setLaneIndex(1);
		clipA->setControllerPoints(ControllerKind::ControlChange, 7, {{0, 64}});
		clipB->setControllerPoints(ControllerKind::ControlChange, 7, {{0, 100}});
		TakeLaneModel& comp = track->takeLanes();
		comp.addLane(); comp.addLane();
		QVERIFY(comp.selectSegment(0, 96, 0));
		QVERIFY(comp.selectSegment(96, 192, 1));
		QVERIFY(comp.selectSegment(192, 384, 0));
		MidiPort* port = track->midiPort();
		port->setOutputChannel(6);
		port->setMode(MidiPort::Mode::Output);
		const quint64 written = port->outputEventsWritten();
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		track->play(TimePos(0), frames, 0, -1);    // A selected: A's 64 goes out
		QCOMPARE(port->outputEventsWritten(), written + 1);
		track->play(TimePos(96), frames, 0, -1);   // B selected: B's 100 goes out
		QCOMPARE(port->outputEventsWritten(), written + 2);
		track->play(TimePos(192), frames, 0, -1);  // A selected again: 64 must go out again
		QCOMPARE(port->outputEventsWritten(), written + 3);
		delete track;
	}

	//! Cluster 5080: the comp lookup follows the loop pass playing, not the note's first-pass position.
	void loopedClipCompReadsThePassPlaying()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		QVERIFY(track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setAutoResize(false); clip->changeLength(TimePos(384));
		QVERIFY(clip->addNote(Note(TimePos(24), TimePos(48), 60), false) != nullptr);
		TakeLaneModel& comp = track->takeLanes();
		comp.addLane(); comp.addLane();
		QVERIFY(comp.selectSegment(0, 192, 0));
		QVERIFY(comp.selectSegment(192, 384, 1));
		ClipEdits edits = clip->clipEdits();
		edits.loopTicks = 96;
		clip->setClipEdits(edits);
		QCOMPARE(playFrom(track, 144), (QList<int>{60}));  // second pass: song tick 144 is still lane 0
		QVERIFY2(playFrom(track, 240).isEmpty(),  // third pass: 240 is lane 1, so the lane-0 note must not play
			"the comp was read at the note's first-pass position (48) instead of the pass playing (240)");
		delete track;
	}

	//! Cluster new-p10-353: auditioning a lane with NO comp segments is a comp too - that
	//! lane's takes sound whole, gated by applyComp over ONE run that spans the whole clip
	//! (snapshotComp, src/core/SamplePlayHandle.cpp:355-372). A pass that begins in the MIDDLE
	//! of the clip therefore begins inside that run and must play at unity: the 64-frame ramp
	//! belongs to the run's edges, the clip's own start and end.
	//! It faded in instead. snapshotClipEdits' early return (:265) asked only "no segments?"
	//! and left m_envelopeStart 0, so applyComp (:408) measured the pass from the clip's first
	//! frame and ramped its first CompRampFrames frames in as though playback had begun at the
	//! clip's edge. The schedule's own predicate counts the audition as a comp
	//! (src/tracks/SampleTrack.cpp:275), and so do snapshotComp, prefades::comped
	//! (src/core/ClipPreFades.cpp:51) and audioloop::comped (src/core/ClipAudioLoop.cpp:48).
	//! Measured against the same pass with no comp at all: the audition gate is unity inside
	//! the run, so the two renders are bit-identical. The clip-start pass keeps its ramp.
	void auditionPassStartingMidClipDoesNotFadeIn()
	{
		// The early return has to be reachable for this to be the finding's case: the automatic
		// fade off (ED-177, its default 0 ms). A non-zero fade would mask the defect, not fix it.
		QCOMPARE(arrangement::autoFadeMs(), 0);
		SampleTrack track(Engine::getSong());
		SampleClip* take = makeTake(track, m_rate, 0.5f, 0);
		TakeLaneModel& comp = track.takeLanes();
		QVERIFY(comp.addLane() >= 0);
		QCOMPARE(static_cast<int>(comp.segments().size()), 0);  // audition only - nothing is comped
		const SampleWindow own = take->sampleWindow();
		const SampleWindow mid{static_cast<f_cnt_t>(own.sourceIn + own.length() / 2), own.sourceOut};
		QVERIFY(mid.length() > 512);

		const auto firstPeriod = [](SampleClip* clip, const SampleWindow& window) {
			SamplePlayHandle handle(clip, window);
			std::array<SampleFrame, 512> period{};
			handle.play(std::span<SampleFrame>(period));
			return period;
		};

		comp.setAuditionLane(-1);
		const std::array<SampleFrame, 512> ungatedMid = firstPeriod(take, mid);
		const std::array<SampleFrame, 512> ungatedStart = firstPeriod(take, own);
		comp.setAuditionLane(0);
		const std::array<SampleFrame, 512> auditionedMid = firstPeriod(take, mid);
		const std::array<SampleFrame, 512> auditionedStart = firstPeriod(take, own);

		std::printf("AUDITION_MIDCLIP_EVIDENCE mid: ungated[0]=%.6f auditioned[0]=%.6f auditioned[63]=%.6f "
			"auditioned[64]=%.6f start: ungated[0]=%.6f auditioned[0]=%.6f auditioned[64]=%.6f\n",
			ungatedMid[0][0], auditionedMid[0][0], auditionedMid[63][0], auditionedMid[64][0],
			ungatedStart[0][0], auditionedStart[0][0], auditionedStart[64][0]);
		QVERIFY2(ungatedMid[0][0] > 0.49f, "the reference pass is silent - the take did not render");
		// The finding: a pass that began inside the auditioned lane's run is gated at unity.
		for (std::size_t i = 0; i < auditionedMid.size(); ++i)
		{
			QVERIFY2(auditionedMid[i][0] == ungatedMid[i][0] && auditionedMid[i][1] == ungatedMid[i][1],
				qPrintable(QStringLiteral("the audition gate altered frame %1 of a pass that began mid-clip: %2 vs %3")
					.arg(i).arg(auditionedMid[i][0]).arg(ungatedMid[i][0])));
		}
		// And the ramp stays where the run begins: the fix must not drop the gate at the clip's edge.
		QVERIFY2(auditionedStart[0][0] < 0.05f,
			qPrintable(QStringLiteral("the audition no longer ramps at the clip's start: %1").arg(auditionedStart[0][0])));
		QCOMPARE(auditionedStart[64][0], ungatedStart[64][0]);

		// The sibling path: a comp with an explicit segment over the whole clip already took the
		// offset before this fix (its segments made `comped` true), so its mid-clip pass is at
		// unity too. The audition now agrees with it; the segmented path itself is unchanged.
		comp.setAuditionLane(-1);
		QVERIFY(comp.selectSegment(0, take->length().getTicks(), 0));
		QCOMPARE(static_cast<int>(comp.segments().size()), 1);
		const std::array<SampleFrame, 512> segmentedMid = firstPeriod(take, mid);
		QVERIFY2(segmentedMid[0][0] > 0.49f,
			qPrintable(QStringLiteral("a segmented comp fades in at a mid-clip start: %1").arg(segmentedMid[0][0])));
	}

	//! Cluster new-p12-220: the render callback's "is this take's lane comped" question must cost a
	//! bounded number of steps. SampleTrack::play() used to answer it by walking every segment of the
	//! composite, and the segment count has no fixed bound (a project load keeps every valid segment),
	//! so the callback's work grew with the comp. TakeLaneModel::laneInComposite() answers it from the
	//! published per-lane index: a binary search over the lanes the composite names, whatever the
	//! segment count. No timing decides anything - the seam counts the lookup's steps.
	void compositeLaneLookupStaysBounded()
	{
		SampleTrack track(Engine::getSong());
		TakeLaneModel& comp = track.takeLanes();
		buildWideComposite(comp, 32, 2048);
		QCOMPARE(comp.segments().size(), std::size_t{2048});

		// ceil(log2(32 distinct lanes)) = 5 steps; the walk took up to one step per segment.
		constexpr int bound = 6;
		int probes = 0;
		QVERIFY2(comp.laneInComposite(31, &probes),
			"the last lane of a wide composite is not reported as comped");
		std::printf("COMP_LOOKUP_EVIDENCE segments=%zu last-lane probes=%d bound=%d\n",
			comp.segments().size(), probes, bound);
		QVERIFY2(probes <= bound, qPrintable(QStringLiteral(
			"naming the last lane cost %1 lookup steps over %2 segments, bound %3")
			.arg(probes).arg(comp.segments().size()).arg(bound)));

		// A lane index the track never handed out is answered, not walked to the end for.
		QVERIFY(!comp.laneInComposite(32, &probes));
		QVERIFY2(probes <= bound, qPrintable(QStringLiteral(
			"an absent lane cost %1 lookup steps, bound %2").arg(probes).arg(bound)));
	}

	//! The same bound on the path the finding names: SampleTrack::play() asks the model once per MUTED
	//! clip it schedules (namedByComposite), and the counter stays under the lane bound with a
	//! 2048-segment composite - while the take is still admitted, so the answer did not change.
	void playbackAnswersTheCompositeInBoundedSteps()
	{
		SampleTrack track(Engine::getSong());
		TakeLaneModel& comp = track.takeLanes();
		buildWideComposite(comp, 32, 2048);
		SampleClip* take = makeTake(track, m_rate, 0.5f, 31);
		take->setMuted(true);
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		SampleTrack::resetCompositeLaneLookupProbes();
		QVERIFY2(track.play(TimePos(0), frames, 0, -1),
			"a muted take the composite names must still be scheduled");
		const auto probes = SampleTrack::compositeLaneLookupProbes();
		std::printf("COMP_LOOKUP_PATH_EVIDENCE segments=%zu scheduled-clip probes=%llu\n",
			comp.segments().size(), static_cast<unsigned long long>(probes));
		QVERIFY2(probes <= 6, qPrintable(QStringLiteral(
			"scheduling one clip cost %1 lookup steps over %2 segments, bound 6")
			.arg(probes).arg(comp.segments().size())));
		track.updateClips();
	}

	//! The published index has to follow every write to the composite - a stale index would admit or
	//! silence the wrong take, which is worse than the walk. Each edit is checked against the scan.
	void theCompositeLaneIndexFollowsPaintAndRemoval()
	{
		SampleTrack track(Engine::getSong());
		TakeLaneModel& comp = track.takeLanes();
		for (int lane = 0; lane < 3; ++lane) { QVERIFY(comp.addLane() >= 0); }
		QVERIFY(comp.selectSegment(0, 100, 0));
		QVERIFY(comp.selectSegment(100, 200, 1));
		verifyLookupMatchesScan(comp, 3);
		QVERIFY(!comp.laneInComposite(2));

		// Painting lane 2 over lane 1's range stops the composite naming lane 1 anywhere.
		QVERIFY(comp.selectSegment(100, 200, 2));
		verifyLookupMatchesScan(comp, 3);
		QVERIFY(comp.laneInComposite(2));
		QVERIFY2(!comp.laneInComposite(1), "a painted-over lane is still reported as comped");

		// A removed lane's spans fall back to the base lane, and the index forgets the lane.
		QVERIFY(comp.removeLane(2));
		verifyLookupMatchesScan(comp, 3);
		QVERIFY2(!comp.laneInComposite(2), "a removed lane is still reported as comped");
	}

	//! The remaining writers of the composite - rebuild(), a save/load round trip and clear() - leave
	//! the index agreeing with the composite they wrote.
	void theCompositeLaneIndexFollowsRebuildLoadAndClear()
	{
		SampleTrack track(Engine::getSong());
		TakeLaneModel& comp = track.takeLanes();
		for (int lane = 0; lane < 3; ++lane) { QVERIFY(comp.addLane() >= 0); }
		QVERIFY(comp.selectSegment(150, 250, 2));
		QVERIFY(comp.rebuild(0, 300) >= 0);
		verifyLookupMatchesScan(comp, 3);

		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("takelanes"));
		doc.appendChild(element);
		comp.saveSettings(doc, element);
		TakeLaneModel reloaded;
		reloaded.loadSettings(element);
		verifyLookupMatchesScan(reloaded, 3);
		QVERIFY(reloaded.laneInComposite(2));

		reloaded.clear();
		verifyLookupMatchesScan(reloaded, 3);
		QVERIFY2(!reloaded.laneInComposite(2), "clear() left a lane in the published index");
	}

private:
	int m_rate = 44100;
};

QTEST_GUILESS_MAIN(TakeLaneCompPlaybackTest)
#include "TakeLaneCompPlaybackTest.moc"
