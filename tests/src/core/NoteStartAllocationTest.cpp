/*
 * NoteStartAllocationTest.cpp - starting a note allocates nothing on the render thread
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
/*! Cluster gui-1201: a note that starts in a period used to cost the audio thread two heap allocations (the new note
 *  play handle's period-sized buffer, and its BaseDetuning) and, for the first note of the process, the lazily
 *  created session tuning singleton. Each is a potential dropout when a session plays.
 *
 *  The first half plays a real instrument (tripleoscillator) through a one-bar clip of three notes and counts the
 *  allocations of every period, starts and ends included, with the probe of tests/src/core/AllocationProbe.h; none
 *  may allocate, and the notes must have sounded so the zero cannot be vacuous. Nothing here touches the session
 *  tuning before the measured play: the one-time creation must be caught if the engine leaves it to the first note.
 *  The second half pins what moving the buffer inline must not change: a play handle's buffer is one period long
 *  for whatever period length the buffer manager was initialised with. */

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

#include "AllocationProbe.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "BufferManager.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiPlayback.h"
#include "Mixer.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PlayHandle.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "Song.h"

#ifndef ZENE_SOURCE_DIR
#error "ZENE_SOURCE_DIR must name the source root, for the repository's own sample"
#endif

using namespace lmms;

namespace
{

//! What playing the reported session measured: the first allocating period of the play and of the stop (-1: none), how
//! much it allocated, and whether anything sounded.
struct SessionReport
{
	int playing = -1;
	std::uint64_t playingCount = 0;
	int stopped = -1;
	std::uint64_t stoppedCount = 0;
	bool sounded = false;
};

//! The simplest concrete play handle: it records how long a buffer it was handed to play into.
class ProbeHandle : public PlayHandle
{
public:
	ProbeHandle() : PlayHandle(PlayHandle::Type::InstrumentPlayHandle) {}

	void play(std::span<SampleFrame> buffer) override { m_playedFrames = buffer.size(); }
	bool isFinished() const override { return false; }
	bool isFromTrack(const Track*) const override { return false; }

	std::size_t playedFrames() const { return m_playedFrames; }

private:
	std::size_t m_playedFrames = 0;
};

bool isSounding(std::span<const SampleFrame> period)
{
	return std::any_of(period.begin(), period.end(),
		[](const SampleFrame& frame) { return std::abs(frame.left()) > 0.f || std::abs(frame.right()) > 0.f; });
}

} // namespace

class NoteStartAllocationTest : public QObject
{
	Q_OBJECT

private:
	InstrumentTrack* m_track = nullptr;

	//! A fresh project: one tripleoscillator track and a one-bar clip with the keys 60/64/67 at ticks 0/48/96, 24 long.
	void freshTrack()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(m_track != nullptr);
		QVERIFY(m_track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		const int keys[] = {60, 64, 67};
		for (int i = 0; i < 3; ++i) { clip->addNote(Note(TimePos(24), TimePos(i * 48), keys[i]), false); }
	}

	//! A sample track whose clip, at tick 0, holds the repository's kick drum, decoded here and now, before any probe is
	//! armed. Returns the frames the clip's sample holds; 0 when it did not load.
	static std::size_t addKickSampleClip()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		auto* clip = track != nullptr ? dynamic_cast<SampleClip*>(track->createClip(TimePos(0))) : nullptr;
		if (clip == nullptr) { return 0; }
		clip->setSampleFile(QStringLiteral(ZENE_SOURCE_DIR "/data/samples/drums/bassdrum01.ogg"));
		return clip->sample().sampleSize();
	}

	//! A ReverbSC on the master mixer channel; nullptr when the plugin did not instantiate.
	static Effect* addMasterReverb()
	{
		EffectChain& master = Engine::mixer()->mixerChannel(0)->m_fxChain;
		Effect* reverb = Effect::instantiate(QStringLiteral("reverbsc"), &master, nullptr);
		if (reverb == nullptr) { return nullptr; }
		if (!reverb->isOkay())
		{
			delete reverb;
			return nullptr;
		}
		master.appendEffect(reverb);
		return reverb;
	}

	//! Takes the master channel's effects (the reverb) off and deletes them, and empties the project.
	static void clearTheSession()
	{
		Engine::mixer()->mixerChannel(0)->m_fxChain.clear();
		Engine::getSong()->clearProject();
	}

	//! Plays the project from the start through the notes, stops it, and renders 8 more periods, probe armed throughout.
	static SessionReport playAndMeasure()
	{
		SessionReport report;
		Song* song = Engine::getSong();
		song->setPlayPos(0, Song::PlayMode::Song);
		MidiPlayback::instance().stopped();
		song->playSong();
		report.playing = firstAllocatingPeriod(periodsToCoverTheNotes(), &report.playingCount, &report.sounded);
		song->stop();
		report.stopped = firstAllocatingPeriod(8, &report.stoppedCount, &report.sounded);
		return report;
	}

	//! Enough periods to pass the end of the last note (tick 120) with a margin.
	static int periodsToCoverTheNotes()
	{
		const float framesPerPeriod = static_cast<float>(Engine::audioEngine()->framesPerPeriod());
		return static_cast<int>(130.f * Engine::framesPerTick() / framesPerPeriod) + 16;
	}

	//! One period rendered with the probe armed; its allocation count, and whether it was audible.
	static std::uint64_t renderCounting(bool* sounded)
	{
		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		const std::span<const SampleFrame> period = Engine::audioEngine()->renderNextPeriod();
		lmms::test::tlCountAllocations = false;
		const std::uint64_t count = lmms::test::tlAllocationCount;
		if (isSounding(period)) { *sounded = true; }
		return count;
	}

	//! The index of the first of @a periods periods that allocated, or -1; @a count is what it allocated.
	static int firstAllocatingPeriod(int periods, std::uint64_t* count, bool* sounded)
	{
		for (int period = 0; period < periods; ++period)
		{
			*count = renderCounting(sounded);
			if (*count != 0) { return period; }
		}
		return -1;
	}

	//! One sample track with @a count clips, all at tick 0. The kick is decoded once, into the first clip; every other
	//! clip shares that clip's buffer. Returns the track (nullptr when it or a clip could not be made).
	static Track* addOverlappingKickClips(int count)
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		if (track == nullptr) { return nullptr; }
		auto* first = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		if (first == nullptr) { return nullptr; }
		first->setSampleFile(QStringLiteral(ZENE_SOURCE_DIR "/data/samples/drums/bassdrum01.ogg"));
		for (int i = 1; i < count; ++i)
		{
			auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
			if (clip == nullptr) { return nullptr; }
			clip->setSampleBuffer(first->sample().buffer());
		}
		return track;
	}

	//! How many of @a track's clips the scheduler has latched as playing.
	static int countPlayingClips(Track* track)
	{
		int playing = 0;
		for (const Clip* clip : track->getClips())
		{
			const auto* sampleClip = dynamic_cast<const SampleClip*>(clip);
			if (sampleClip != nullptr && sampleClip->isPlaying()) { ++playing; }
		}
		return playing;
	}

	//! The frames the first clip of @a track holds.
	static std::size_t firstClipFrames(Track* track)
	{
		const auto* clip = dynamic_cast<const SampleClip*>(track->getClip(0));
		return clip != nullptr ? clip->sample().sampleSize() : 0;
	}

	//! Periods that cover the kick twice over (its rate may differ from the engine's) with a margin for the disposal.
	static int periodsToCoverTheKick(std::size_t kickFrames)
	{
		const std::size_t framesPerPeriod = Engine::audioEngine()->framesPerPeriod();
		return static_cast<int>(2 * kickFrames / framesPerPeriod) + 16;
	}

	//! What rendering the overlapping clips measured: the first allocating and the first freeing period (-1: none) with
	//! their counts, whether anything sounded, and how many clips had started after the first period.
	struct OverlapReport
	{
		int started = 0;
		int allocating = -1;
		std::uint64_t allocations = 0;
		int freeing = -1;
		std::uint64_t frees = 0;
		bool sounded = false;
	};

	//! Renders @a periods periods, probe armed around each, from period index @a first; the first period to allocate and
	//! the first to free are recorded in @a report.
	static void renderOverlapPeriods(int first, int periods, OverlapReport* report)
	{
		for (int i = 0; i < periods; ++i)
		{
			const std::uint64_t allocations = renderCounting(&report->sounded);
			const std::uint64_t frees = lmms::test::tlFreeCount;
			if (allocations != 0 && report->allocating < 0)
			{
				report->allocating = first + i;
				report->allocations = allocations;
			}
			if (frees != 0 && report->freeing < 0)
			{
				report->freeing = first + i;
				report->frees = frees;
			}
		}
	}

	//! Plays the project, counts the started clips after the first period, renders on through the kick's end, stops, and
	//! renders 8 more periods.
	static OverlapReport playOverlappingClips(Track* track)
	{
		OverlapReport report;
		const int periods = periodsToCoverTheKick(firstClipFrames(track));
		Song* song = Engine::getSong();
		song->setPlayPos(0, Song::PlayMode::Song);
		MidiPlayback::instance().stopped();
		song->playSong();
		renderOverlapPeriods(0, 1, &report);
		report.started = countPlayingClips(track);
		renderOverlapPeriods(1, periods - 1, &report);
		song->stop();
		renderOverlapPeriods(periods, 8, &report);
		return report;
	}

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);  // a real instrument, so notes start
#endif
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		BufferManager::init(Engine::audioEngine()->framesPerPeriod());
		NotePlayHandleManager::init();
	}

	void cleanupTestCase()
	{
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	//! Playing the clip from the start, no period allocates: not the ones the notes start in, not the ones they end
	//! in, not the ones after the stop.
	void aPlayedClipAllocatesNothingOnTheRenderThread()
	{
		freshTrack();
		Song* song = Engine::getSong();
		song->setPlayPos(0, Song::PlayMode::Song);
		MidiPlayback::instance().stopped();
		song->playSong();
		bool sounded = false;
		std::uint64_t count = 0;
		const int playing = firstAllocatingPeriod(periodsToCoverTheNotes(), &count, &sounded);
		QVERIFY2(playing < 0, qPrintable(QStringLiteral("period %1 of the play allocated %2 times").arg(playing).arg(count)));
		song->stop();
		const int stopped = firstAllocatingPeriod(8, &count, &sounded);
		QVERIFY2(stopped < 0, qPrintable(QStringLiteral("period %1 after the stop allocated %2 times").arg(stopped).arg(count)));
		QVERIFY2(sounded, "the clip never sounded: the zero allocations above prove nothing");
	}

	//! The session a GUI sweep reported as dropping out (a tripleoscillator clip, a sample clip and a master ReverbSC, as in
	//! cluster gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6): no period of its play allocates.
	void theReportedSessionAllocatesNothingOnTheRenderThread()
	{
		freshTrack();
		const std::size_t sampleFrames = addKickSampleClip();
		Effect* reverb = addMasterReverb();
		const bool loaded = sampleFrames > 0 && reverb != nullptr;
		SessionReport report;
		if (loaded) { report = playAndMeasure(); }
		clearTheSession();  // before any verdict, so a failure leaves the next slot a clean project
		QVERIFY2(sampleFrames > 0, "the kick sample did not load: the session is not the reported one");
		QVERIFY2(reverb != nullptr, "the reverbsc effect did not instantiate: the session is not the reported one");
		QVERIFY2(report.playing < 0, qPrintable(QStringLiteral("period %1 of the play allocated %2 times")
			.arg(report.playing).arg(report.playingCount)));
		QVERIFY2(report.stopped < 0, qPrintable(QStringLiteral("period %1 after the stop allocated %2 times")
			.arg(report.stopped).arg(report.stoppedCount)));
		QVERIFY2(report.sounded, "the session never sounded: the zero allocations above prove nothing");
	}

	//! Cluster gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6 (round 3: more live sample handles than one
	//! slab chunk): 300 overlapping clips of one sample track start together, play, end and are disposed of with no
	//! allocation and no free on the render thread.
	void manyOverlappingSampleClipsStartAndEndWithoutTouchingTheHeap()
	{
		// More than the 256 slots of a single fixed slab, so a fixed-size store must spill.
		constexpr int OverlappingClips = 300;
		Engine::getSong()->clearProject();
		Track* track = addOverlappingKickClips(OverlappingClips);
		const bool built = track != nullptr && track->numOfClips() == OverlappingClips && firstClipFrames(track) > 0;
		OverlapReport report;
		if (built) { report = playOverlappingClips(track); }
		clearTheSession();  // before any verdict, so a failure leaves the next slot a clean project
		QVERIFY2(built, "the 300 kick clips were not built: the session is not the reported one");
		QVERIFY2(report.started == OverlappingClips, qPrintable(QStringLiteral("%1 of %2 overlapping clips started in the first period")
			.arg(report.started).arg(OverlappingClips)));
		QVERIFY2(report.allocating < 0, qPrintable(QStringLiteral("period %1 allocated %2 times")
			.arg(report.allocating).arg(report.allocations)));
		QVERIFY2(report.freeing < 0, qPrintable(QStringLiteral("period %1 freed %2 times")
			.arg(report.freeing).arg(report.frees)));
		QVERIFY2(report.sounded, "the clips never sounded: the zero allocations above prove nothing");
	}

	//! A play handle's buffer is exactly one period long, for any period length the buffer manager was set to.
	void aPlayHandleBufferIsOnePeriodLong()
	{
		const f_cnt_t enginePeriod = Engine::audioEngine()->framesPerPeriod();
		// 0, a short period, the engine's, and one longer than any engine period (the heap fallback).
		const f_cnt_t longPeriod = static_cast<f_cnt_t>(2 * DEFAULT_BUFFER_SIZE);
		for (const f_cnt_t frames : {f_cnt_t{0}, f_cnt_t{48}, enginePeriod, longPeriod})
		{
			BufferManager::init(frames);
			ProbeHandle handle;
			QCOMPARE(handle.buffer().size(), std::size_t{0});  // released until it is processed
			handle.doProcessing();
			QCOMPARE(handle.playedFrames(), static_cast<std::size_t>(frames));
			QCOMPARE(handle.buffer().size(), static_cast<std::size_t>(frames));
		}
		BufferManager::init(enginePeriod);
	}
};

QTEST_GUILESS_MAIN(NoteStartAllocationTest)
#include "NoteStartAllocationTest.moc"
