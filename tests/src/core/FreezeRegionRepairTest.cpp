/*
 * FreezeRegionRepairTest.cpp - Q050-008: freeze.region audio and recovery
 *
 * Three behaviours of a frozen region that were broken:
 *   1. a source clip crossing the region's edge sounded twice inside it, and the source was silent
 *      outside it as well;
 *   2. the take started at a frame derived from the constant tempo, not from the tempo map the
 *      render used to cut it;
 *   3. a take whose file had moved left the track silent with no way out.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include <QtTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "ArrangementEdits.h"
#include "AudioEngine.h"
#include "AudioEngineWorkerThread.h"
#include "AudioDevice.h"
#include "BounceInPlace.h"
#include "Clip.h"
#include "ControlProjectAssets.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TakeLaneTestSupport.h"
#include "TempoMap.h"
#include "Timeline.h"
#include "Track.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

double rms(std::span<const SampleFrame> period)
{
	double sum = 0.0;
	for (const SampleFrame& frame : period) { sum += frame[0] * frame[0] + frame[1] * frame[1]; }
	return period.empty() ? 0.0 : std::sqrt(sum / (2.0 * static_cast<double>(period.size())));
}

//! One sample track holding a single 440 Hz clip that starts at tick 0 (about 224 ticks long).
SampleTrack* trackWithOneClip(const QString& dir)
{
	Song* const song = Engine::getSong();
	song->clearProject();
	song->getTimeline(Song::PlayMode::Song).setLoopEnabled(false);
	QVector<SampleClip*> clips;
	auto* track = taketest::makeTakeTrack(dir, 1, &clips);
	return track;
}

std::vector<Track::FrozenTake::MutedClip> asMuted(const std::vector<std::pair<tick_t, tick_t>>& pieces)
{
	std::vector<Track::FrozenTake::MutedClip> muted;
	for (const auto& piece : pieces) { muted.push_back({piece.first, piece.second}); }
	return muted;
}

Track* trackById(int id)
{
	for (Track* candidate : Engine::getSong()->tracks())
	{
		if (candidate->id() == id) { return candidate; }
	}
	return nullptr;
}

bool noClipMuted(const Track* track)
{
	return std::none_of(track->getClips().begin(), track->getClips().end(),
		[](const Clip* clip) { return clip->isMuted(); });
}

//! Plays the song from tick 0 to @a stopTick and returns the loudest period lying within [@a from, @a to].
double loudestBetween(tick_t from, tick_t to, tick_t stopTick)
{
	Song* const song = Engine::getSong();
	song->getTimeline(Song::PlayMode::Song).setLoopEnabled(false);
	song->setPlayPos(0, Song::PlayMode::Song);
	song->playSong();
	double loudest = 0.0;
	for (int period = 0; period < 1200 && song->getPlayPos().getTicks() < stopTick; ++period)
	{
		const tick_t begin = song->getPlayPos().getTicks();
		const double level = rms(Engine::audioEngine()->renderNextPeriod());
		if (begin >= from && song->getPlayPos().getTicks() <= to) { loudest = std::max(loudest, level); }
	}
	song->stop();
	return loudest;
}

TempoMapPublisher* s_probePublisher = nullptr;

//! The pin probe: publishes an unchanged map, so the live slot flips between a reader's pin and its re-check.
void publishOnce()
{
	s_probePublisher->edit([](TempoMap&) { return true; });
}

} // namespace

class FreezeRegionRepairTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		AudioEngineWorkerThread::setDeterministicProcessing(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		AudioEngineWorkerThread::setDeterministicProcessing(false);
		Engine::destroy();
	}

	//! A1: a clip crossing both edges is silent only inside the region (the take is silence, so any
	//! signal in the window is the source sounding twice) and plays on either side of it.
	void overlappingClipIsSilentOnlyInsideTheRegion()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		QVERIFY(track != nullptr);
		const tick_t clipEnd = track->getClips().front()->endPosition().getTicks();
		constexpr tick_t regionStart = 60;
		constexpr tick_t regionEnd = 120;
		QVERIFY2(clipEnd > regionEnd + 40, "the fixture clip must run well past the region");

		const QString silence = taketest::writeToneWav(scratch.filePath(QStringLiteral("silence.wav")), 0.0);
		std::vector<std::pair<tick_t, tick_t>> cut;
		const auto inside = arrangement::isolateRegion(track, regionStart, regionEnd, &cut);
		QCOMPARE(cut.size(), std::size_t{2});  // one cut per edge
		QCOMPARE(inside.size(), std::size_t{1});
		QString why;
		QVERIFY2(track->freezeTo(silence, regionStart, regionEnd, asMuted(inside), &why, true), qPrintable(why));
		QCOMPARE(track->getClips().size(), 3);

		Song* const song = Engine::getSong();
		song->setPlayPos(0, Song::PlayMode::Song);
		song->playSong();
		double before = 0.0;
		double within = 0.0;
		double after = 0.0;
		for (int period = 0; period < 1200 && song->getPlayPos().getTicks() < clipEnd - 4; ++period)
		{
			const tick_t from = song->getPlayPos().getTicks();
			const double level = rms(Engine::audioEngine()->renderNextPeriod());
			const tick_t to = song->getPlayPos().getTicks();
			if (to < regionStart - 4) { before = std::max(before, level); }
			else if (from >= regionStart + 6 && to <= regionEnd - 6) { within = std::max(within, level); }
			else if (from >= regionEnd + 6) { after = std::max(after, level); }
		}
		song->stop();
		QVERIFY2(before > 0.01, "the source must play before the region");
		QVERIFY2(within < 1e-4, qPrintable(QStringLiteral("the source sounded inside the region: %1").arg(within)));
		QVERIFY2(after > 0.01, "the source must resume after the region");
	}

	//! A1b: the region flag survives a save/load, and a whole-track take keeps replacing the source everywhere.
	void regionFlagRoundTripsAndWholeTrackTakeIsUnchanged()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("t.wav")), 330.0);
		QString why;
		QVERIFY2(track->freezeTo(wav, 10, 50, {}, &why, true), qPrintable(why));
		QVERIFY(track->frozenTakeSilencesSource(20));
		QVERIFY(!track->frozenTakeSilencesSource(5));
		QVERIFY(!track->frozenTakeSilencesSource(50));
		Track* reloaded = taketest::reloadTrack(track);
		QVERIFY(reloaded != nullptr);
		QVERIFY(reloaded->frozenTake().region);
		QVERIFY(!reloaded->frozenTakeSilencesSource(5));
		track->unfreeze();
		QVERIFY2(track->freezeTo(wav, 0, 50, {}, &why, false), qPrintable(why));
		QVERIFY(track->frozenTakeSilencesSource(5));
		QVERIFY(track->frozenTakeSilencesSource(500));
	}

	//! BUG 14: a region take must end past its start. An inverted or empty window has no end boundary in
	//! frozenTakeSilencesSource(), so the source would stay silent from the start onward. Such a take is
	//! refused when it is made (freezeTo) and when a project carries it (loadFrozenTake).
	void reversedRegionTakeIsRefusedWhenCreatedAndLoaded()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		QVERIFY(track != nullptr);
		const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("reversed.wav")), 330.0);

		// Made: an inverted and an empty window are refused, and the track keeps its own clips.
		QString why;
		QVERIFY(!track->freezeTo(wav, 200, 100, {}, &why, true));
		QVERIFY(!why.isEmpty());
		QVERIFY(!track->freezeTo(wav, 50, 50, {}, &why, true));
		QVERIFY(!track->isFrozen());
		// A whole-track take has no region window, so it is still accepted.
		QVERIFY2(track->freezeTo(wav, 0, 0, {}, &why, false), qPrintable(why));
		track->unfreeze();

		// Loaded: a project whose region take is inverted does not install the take.
		QVERIFY2(track->freezeTo(wav, 10, 50, {}, &why, true), qPrintable(why));
		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("track"));
		QDomElement element = track->saveState(doc, parent);
		element.setAttribute(QStringLiteral("frozenStart"), QStringLiteral("200"));
		element.setAttribute(QStringLiteral("frozenEnd"), QStringLiteral("100"));
		Track* loaded = Track::create(element, Engine::getSong());
		QVERIFY(loaded != nullptr);
		QVERIFY2(!loaded->isFrozen(), "a region take that ends before it starts must not load");
		QVERIFY2(!loaded->frozenTakeSilencesSource(250), "the source must not be silenced from the start onward");
	}

	//! BUG 11 (cluster 5412): a preset carries no frozen state (saveTrack returns before it), so loading one
	//! must leave a frozen take, and the clips it muted, exactly as they were. Before the fix loadTrack()
	//! cleared the take but nothing unmuted the clips, so the track went silent.
	void loadingAPresetKeepsTheFrozenTakeAndItsMutedClips()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		QVERIFY(track != nullptr);
		const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("take.wav")), 330.0);

		QDomDocument presetDoc;
		QDomElement preset = presetDoc.createElement(QStringLiteral("instrumenttrack"));
		track->savePreset(presetDoc, preset);  // taken while the track is not frozen

		std::vector<std::pair<tick_t, tick_t>> cut;
		const auto inside = arrangement::isolateRegion(track, 60, 120, &cut);
		QCOMPARE(inside.size(), std::size_t{1});
		QString why;
		QVERIFY2(track->freezeTo(wav, 60, 120, asMuted(inside), &why, true), qPrintable(why));
		QVERIFY(track->isFrozen());
		QVERIFY(!noClipMuted(track));

		track->loadPreset(preset);

		QVERIFY2(track->isFrozen(), "loading a preset must not discard the frozen take");
		QCOMPARE(track->frozenTake().startTicks, tick_t{60});
		QCOMPARE(track->frozenTake().endTicks, tick_t{120});
		QVERIFY2(!noClipMuted(track), "the clips the freeze muted must stay muted under the take");
		track->unfreeze();
		QVERIFY2(noClipMuted(track), "unfreeze must still release the clips");
	}

	//! A2: with a tempo map in force, the take's playback frames at the region's START and END equal the
	//! frames the render actually cuts for those ticks (BounceInPlace::prepareRenderTracks' window) and the
	//! timeline frames the tempo map gives; the one-rate arithmetic would be off by thousands of frames.
	void takeFramesMatchTheRenderedRegionAtBothEnds()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("t.wav")), 330.0);
		constexpr tick_t regionStart = 24;
		constexpr tick_t regionEnd = 120;
		QString why;
		// the take ends where the rendered range ends
		QVERIFY2(track->freezeTo(wav, regionStart, regionEnd, {}, &why, true), qPrintable(why));

		Song* const song = Engine::getSong();
		QVERIFY(song->tempoMap().edit([](TempoMap& map) {
			map.setActive(true);
			TempoMapEvent event;
			event.tick = 48;
			event.hasTempo = true;
			event.tempo = 70;
			return map.addEvent(event);
		}));
		const int rate = 44100;
		const int globalTempo = static_cast<int>(song->getTempo());
		const TempoMap map = song->tempoMap().map();

		// The render side: the window the bounce cuts out of the session's render.
		BounceInPlace::PreparedRender prepared;
		QString prepareError;
		QVERIFY2(BounceInPlace::prepareRenderTracks({track}, scratch.filePath(QStringLiteral("out.wav")),
			BounceInPlace::Range{regionStart, regionEnd}, rate, &prepared, &prepareError), qPrintable(prepareError));
		const qint64 renderStart = prepared.startFrame;
		const qint64 renderLength = prepared.wantedFrames;
		BounceInPlace::discardPreparedRender(&prepared);
		QCOMPARE(renderStart, static_cast<qint64>(std::llround(map.framesAtTick(regionStart, rate, globalTempo))));
		const double oneRate = (regionEnd - regionStart) * static_cast<double>(Engine::framesPerTick(rate));
		QVERIFY2(std::abs(renderLength - oneRate) > 1000.0, "the fixture tempo map must change the length");

		// The playback side: where in the take the voice starts at the region's start and at its end.
		AudioEngine* const audio = Engine::audioEngine();
		// The frames this pass renders: from the frame the render cut for this tick to the take's
		// declared end (cluster 5418 - a take whose file runs past its end no longer plays to the
		// file's end), so the length pins both where the pass starts and where it stops.
		const auto playbackFrames = [&](tick_t position) -> qint64 {
			if (!track->play(TimePos(position), audio->framesPerPeriod(), 0, -1)) { return -1; }
			audio->renderNextPeriod();  // the queued voice joins the engine's handle list
			qint64 frames = -1;
			for (PlayHandle* handle : audio->playHandles())
			{
				auto* voice = handle->type() == PlayHandle::Type::SamplePlayHandle
					? static_cast<SamplePlayHandle*>(handle) : nullptr;
				if (voice != nullptr && voice->isFromTrack(track) && voice->isFrozenTakePoolVoice())
				{
					frames = static_cast<qint64>(voice->totalFrames());
				}
			}
			audio->removePlayHandlesOfTypes(track, PlayHandle::Type::SamplePlayHandle);
			QTest::qWait(130);
			QMetaObject::invokeMethod(song, "playbackPositionJumped", Qt::DirectConnection);
			return frames;
		};
		// The render's own frame offset for that tick (timeline frame minus the frame the render cut
		// the region at), which a pass that starts there does not render again.
		const auto renderOffset = [&](tick_t tick) {
			return static_cast<qint64>(std::llround(map.framesAtTick(tick, rate, globalTempo))) - renderStart;
		};
		QCOMPARE(playbackFrames(regionStart), renderLength);
		// What the voice is actually fed, after the tempo event and at the last tick.
		QCOMPARE(playbackFrames(96), renderLength - renderOffset(96));
		QCOMPARE(playbackFrames(regionEnd - 1), renderLength - renderOffset(regionEnd - 1));
		// The end is exclusive: the pass AT the take's end tick is not the take's, the last tick before it
		// still sounds, and the end tick itself maps to exactly the rendered length.
		QCOMPARE(playbackFrames(regionEnd), qint64{-1});
		const qint64 lastFrames = playbackFrames(regionEnd - 1);
		QVERIFY2(lastFrames > 0 && lastFrames <= renderLength, qPrintable(QString::number(lastFrames)));
		QCOMPARE(Track::frozenTakeSourceFrame(map, globalTempo, regionStart, regionEnd, rate,
			Engine::framesPerTick(rate)), renderLength);
		song->tempoMap().edit([](TempoMap& m) { m.clear(); return true; });
	}

	//! cluster new-p10-434: a pass window beyond INT_MAX frames is cut or refused, never wrapped into Sample's int bounds.
	void frozenTakeSampleWindowNeverWraps()
	{
		const qint64 intMax = std::numeric_limits<int>::max();
		int in = -7;
		int out = -7;
		// Normal window: passed through unchanged.
		QVERIFY(Track::frozenTakeSampleWindow(100, 48000, in, out));
		QCOMPARE(in, 100);
		QCOMPARE(out, 48000);
		// A take longer than INT_MAX frames: the end is cut to the playable part, not wrapped negative.
		QVERIFY(Track::frozenTakeSampleWindow(10, intMax + 5000, in, out));
		QCOMPARE(in, 10);
		QCOMPARE(out, std::numeric_limits<int>::max());
		// A pass starting at or beyond INT_MAX: nothing playable, refused (the start would wrap to a wrong region).
		QVERIFY(!Track::frozenTakeSampleWindow(intMax + 1, intMax + 9000, in, out));
		QVERIFY(!Track::frozenTakeSampleWindow(intMax, intMax + 9000, in, out));
		QVERIFY(!Track::frozenTakeSampleWindow((qint64{1} << 32) + 10, (qint64{1} << 32) + 500, in, out));
		// Empty and negative windows stay refused.
		QVERIFY(!Track::frozenTakeSampleWindow(500, 500, in, out));
		QVERIFY(!Track::frozenTakeSampleWindow(-1, 500, in, out));
	}

	//! Publication: the active/empty state comes from the pinned slot itself, through every transition.
	void pinnedMapFollowsPublicationTransitions()
	{
		TempoMapPublisher publisher;
		const auto state = [&]() {
			int seen = -1;
			publisher.withRealtimeMap([&](const TempoMap& map) { seen = (map.active() ? 2 : 0) + (map.empty() ? 0 : 1); });
			return seen;
		};
		QCOMPARE(state(), 0);  // inactive, empty
		TempoMapEvent event;
		event.tick = 48;
		event.hasTempo = true;
		event.tempo = 70;
		QVERIFY(publisher.edit([&](TempoMap& map) { return map.addEvent(event); }));
		QCOMPARE(state(), 1);  // an event, not active
		QVERIFY(publisher.edit([](TempoMap& map) { map.setActive(true); return true; }));
		QCOMPARE(state(), 3);
		QVERIFY(publisher.edit([](TempoMap& map) { map.setActive(false); return true; }));
		QCOMPARE(state(), 1);
		QVERIFY(publisher.edit([](TempoMap& map) { map.clear(); return true; }));
		QCOMPARE(state(), 0);
	}

	//! Exhausted pins: a publication lands between every pin and its re-check, so all three attempts lose. The take
	//! must still start on the CURRENT tempo map, audibly, whether the track installed its take under that map
	//! (cold: never read pinned) or the map was published after (stale: its cache said inactive).
	void exhaustedPinsStillPlayTheTakeOnTheCurrentMap_data()
	{
		QTest::addColumn<bool>("mapBeforeFreeze");
		QTest::newRow("cold: map active before the freeze") << true;
		QTest::newRow("stale: map published after the freeze") << false;
	}

	void exhaustedPinsStillPlayTheTakeOnTheCurrentMap()
	{
		QFETCH(bool, mapBeforeFreeze);
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("t.wav")), 330.0);
		constexpr tick_t takeStart = 24;
		constexpr tick_t takeEnd = 190;
		constexpr tick_t position = 96;
		Song* const song = Engine::getSong();
		TempoMapPublisher& publisher = song->tempoMap();
		const auto activate = [&]() {
			QVERIFY(publisher.edit([](TempoMap& map) {
				map.setActive(true);
				TempoMapEvent event;
				event.tick = 48;
				event.hasTempo = true;
				event.tempo = 70;
				return map.addEvent(event);
			}));
		};
		if (mapBeforeFreeze) { activate(); }
		QString why;
		QVERIFY2(track->freezeTo(wav, takeStart, takeEnd, {}, &why, true), qPrintable(why));
		if (!mapBeforeFreeze) { activate(); }

		AudioEngine* const audio = Engine::audioEngine();
		audio->renderNextPeriod();
		s_probePublisher = &publisher;
		publisher.setPinProbeForTest(&publishOnce);
		bool called = false;
		QVERIFY(!publisher.withRealtimeMap([&](const TempoMap&) { called = true; }));
		QVERIFY(!called);
		QVERIFY2(track->play(TimePos(position), audio->framesPerPeriod(), 0, -1), "an exhausted read must still start the take");
		publisher.setPinProbeForTest(nullptr);
		const double first = rms(audio->renderNextPeriod());  // the master buffer lags one period
		qint64 frames = -1;
		for (PlayHandle* handle : audio->playHandles())
		{
			auto* voice = handle->type() == PlayHandle::Type::SamplePlayHandle ? static_cast<SamplePlayHandle*>(handle) : nullptr;
			if (voice != nullptr && voice->isFrozenTakePoolVoice()) { frames = static_cast<qint64>(voice->totalFrames()); }
		}
		const int globalTempo = static_cast<int>(song->getTempo());
		const double mapped = publisher.map().framesAtTick(position, 44100, globalTempo)
			- publisher.map().framesAtTick(takeStart, 44100, globalTempo);
		QVERIFY(std::abs(mapped - (position - takeStart) * Engine::framesPerTick(44100)) > 1000.0);
		// The pass runs from that mapped start to the take's declared end - or to the end of its file
		// when the take is longer than the audio it holds (cluster 5418) - so its length is what
		// proves where on the map the take was started.
		const double fileFrames = static_cast<double>(taketest::kRate) * taketest::kSeconds;
		const double takeLength = std::min(fileFrames, publisher.map().framesAtTick(takeEnd, 44100, globalTempo)
			- publisher.map().framesAtTick(takeStart, 44100, globalTempo));
		QVERIFY2(std::abs(static_cast<double>(frames) - (takeLength - mapped)) <= 1.0,
			qPrintable(QStringLiteral("the pass ran %1 frames; the map gives %2 from its start")
				.arg(frames).arg(takeLength - mapped)));
		const double level = std::max(first, rms(audio->renderNextPeriod()));
		QVERIFY2(level > 0.01, qPrintable(QStringLiteral("the take was silent: %1").arg(level)));
		audio->removePlayHandlesOfTypes(track, PlayHandle::Type::SamplePlayHandle);
		QTest::qWait(130);
		publisher.edit([](TempoMap& m) { m.clear(); return true; });
	}

	//! A3: a take whose file is gone is reported with its ways out, the source plays on, unfreeze
	//! restores the muted clips and one control.undo brings the take back.
	void missingTakeRecoversThroughUnfreezeAndUndo()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("t.wav")), 330.0);
		QString why;
		QVERIFY2(track->freezeTo(wav, 0, 500, {}, &why, false), qPrintable(why));
		QVERIFY(!track->frozenTakeFileMissing());
		QVERIFY(track->frozenTakeSilencesSource(10));

		const QString id = QStringLiteral("trk-%1").arg(track->id());
		const auto frozenTrack = [&]() -> Track* {
			for (Track* candidate : Engine::getSong()->tracks())
			{
				if (candidate->id() == track->id()) { return candidate; }
			}
			return nullptr;
		};
		// The file moves; the next load of the track (here control.undo's checkpoint restore, the path
		// project.open takes too) finds the take gone.
		QVERIFY(run(QStringLiteral("freeze.unfreeze"), {{QStringLiteral("track"), id}}).ok);
		QVERIFY(QFile::rename(wav, scratch.filePath(QStringLiteral("moved.wav"))));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		Track* restored = frozenTrack();
		QVERIFY(restored != nullptr);
		QVERIFY(restored->isFrozen());
		QVERIFY(restored->frozenTakeFileMissing());
		QVERIFY(!restored->frozenAudioReady());
		QVERIFY2(!restored->frozenTakeSilencesSource(10), "a missing take must not silence the source");

		const ControlResult listed = run(QStringLiteral("track.get_state"), {{QStringLiteral("track"), id}});
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		QVERIFY(QJsonDocument(listed.result).toJson().contains("frozen_audio_missing"));

		// The offered way out: freeze.unfreeze, and one control.undo puts the (still missing) take back.
		const ControlResult off = run(QStringLiteral("freeze.unfreeze"), {{QStringLiteral("track"), id}});
		QVERIFY2(off.ok, qPrintable(off.errorMessage));
		QVERIFY(!frozenTrack()->isFrozen());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(frozenTrack()->isFrozen(), "one control.undo must put the unfrozen take back");
	}

	//! A3c: a REGION take saved, moved away, then reopened: the load error and the recovery fields are
	//! there, the source (whose clips the freeze had muted) is audible again, and unfreeze plus undo work.
	void missingRegionTakeIsAudibleAfterReopen()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("region.wav")), 330.0);
		std::vector<std::pair<tick_t, tick_t>> cut;
		const auto inside = arrangement::isolateRegion(track, 60, 120, &cut);
		QString why;
		QVERIFY2(track->freezeTo(wav, 60, 120, asMuted(inside), &why, true), qPrintable(why));
		const int trackId = track->id();
		const QString project = scratch.filePath(QStringLiteral("p.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(project));
		QVERIFY(QFile::remove(wav));

		const ControlResult opened = run(QStringLiteral("project.open"), {{QStringLiteral("path"), project}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QVERIFY2(QJsonDocument(opened.result).toJson().contains("Frozen take not found"), "the load names the missing take");
		Track* reopened = trackById(trackId);
		QVERIFY(reopened != nullptr);
		QVERIFY(reopened->isFrozen() && reopened->frozenTake().region);
		QVERIFY(reopened->frozenTakeFileMissing() && !reopened->frozenAudioReady());
		QVERIFY2(noClipMuted(reopened), "a clip the freeze muted stays silent");
		const QString id = QStringLiteral("trk-%1").arg(trackId);
		const ControlResult state = run(QStringLiteral("track.get_state"), {{QStringLiteral("track"), id}});
		QVERIFY(state.ok && QJsonDocument(state.result).toJson().contains("frozen_audio_missing"));

		// The source is audible inside the window: the take cannot cover it.
		const double within = loudestBetween(70, 112, 118);
		QVERIFY2(within > 0.01, qPrintable(QStringLiteral("the source is silent inside the missing region take: %1").arg(within)));

		QVERIFY(run(QStringLiteral("freeze.unfreeze"), {{QStringLiteral("track"), id}}).ok);
		QVERIFY(!reopened->isFrozen());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(reopened->isFrozen());
		QVERIFY(noClipMuted(reopened));
	}

	//! A3b: the project-asset scan lists a moved take as missing and project.relink's engine repoints it.
	void missingTakeIsAMissingAssetAndRelinks()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		const QString gone = scratch.filePath(QStringLiteral("gone.wav"));
		const QString found = taketest::writeToneWav(scratch.filePath(QStringLiteral("found.wav")), 220.0);
		const QString project = scratch.filePath(QStringLiteral("p.mmp"));
		QFile file(project);
		QVERIFY(file.open(QIODevice::WriteOnly));
		file.write(("<?xml version=\"1.0\"?><lmms-project version=\"1.0\" type=\"song\"><head/><song>"
			"<trackcontainer type=\"song\"><track type=\"2\" frozenAudio=\"" + gone + "\"/></trackcontainer>"
			"</song></lmms-project>").toUtf8());
		file.close();

		control::ProjectAssetScan scan;
		ControlResult error;
		QVERIFY(control::controlScanProjectAssets(project, &scan, &error));
		QCOMPARE(scan.references.size(), 1);
		QCOMPARE(scan.references.front().tag, QStringLiteral("track"));
		QCOMPARE(scan.references.front().attribute, QStringLiteral("frozenAudio"));
		QCOMPARE(scan.missingCount(), 1);

		control::ProjectAssetRelink relink;
		QVERIFY(control::controlRelinkProjectAsset(project, gone, found, QString(), false, &relink, &error));
		QCOMPARE(relink.replaced, 1);
		control::ProjectAssetScan after;
		QVERIFY(control::controlScanProjectAssets(project, &after, &error));
		QCOMPARE(after.missingCount(), 0);
	}

	//! A saved take can start below tick 0 (parseTick takes the whole tick_t range) and transport.seek reaches
	//! tick 0x7fffffff. The span between them is 2^31 ticks, past tick_t, so the no-tempo-map pass must map it
	//! wide and find the pass past the take's audio: no voice is queued. Subtracted in tick_t, the span wraps to
	//! a negative source frame that passes the end check and queues a voice from it.
	void negativeTakeStartAndHugeSeekDoNotWrapTheSourceFrame()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("t.wav")), 330.0);
		const TempoMap map = Engine::getSong()->tempoMap().map();
		QVERIFY2(!map.active() || map.empty(), "the fixture must take the no-tempo-map path");

		constexpr tick_t takeStart = -1;
		constexpr tick_t hugeSeek = std::numeric_limits<tick_t>::max();  // transport.seek's top tick, 0x7fffffff
		QString why;
		// A whole-track take (end <= start): the track's pass is the take's alone, so play() reports the take's result.
		QVERIFY2(track->freezeTo(wav, takeStart, takeStart, {}, &why, false), qPrintable(why));
		AudioEngine* const audio = Engine::audioEngine();
		const bool queued = track->play(TimePos(hugeSeek), audio->framesPerPeriod(), 0, -1);
		audio->removePlayHandlesOfTypes(track, PlayHandle::Type::SamplePlayHandle);
		QVERIFY2(!queued, "a pass past the take's audio queued a voice from a wrapped source frame");

		// A pass refused for lying past the take's audio must release its pass latch, as the window check does: the
		// next pass inside the take still plays, with no playback jump and no re-freeze in between. A wrapped pass
		// takes the voice branch instead, which leaves the latch set and blocks that next pass.
		const bool next = track->play(TimePos(10), audio->framesPerPeriod(), 0, -1);
		audio->removePlayHandlesOfTypes(track, PlayHandle::Type::SamplePlayHandle);
		QVERIFY2(next, "the pass after a refused pass past the take's audio was blocked by its latch");
	}
};

QTEST_GUILESS_MAIN(FreezeRegionRepairTest)
#include "FreezeRegionRepairTest.moc"
