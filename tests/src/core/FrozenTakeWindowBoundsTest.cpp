/*
 * FrozenTakeWindowBoundsTest.cpp - cluster new-p10-434: a frozen take's source window never wraps
 *
 * Track::playFrozenTake() hands its qint64 source window to Sample's int frame bounds. A window
 * ending beyond INT_MAX frames is cut there, and one starting beyond it is refused, instead of being
 * narrowed by a cast that wraps it negative (refused by the voice pool) or to a low frame (the wrong
 * region of the take). The production pass is driven through Track::play with the window injected
 * by the LMMS_TESTING probe in Track.cpp, and the queued pooled voice is observed.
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
#include <QDir>
#include <QTemporaryDir>

#include <cstdlib>
#include <limits>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioEngineWorkerThread.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TakeLaneTestSupport.h"
#include "Timeline.h"
#include "Track.h"

using namespace lmms;

// The LMMS_TESTING seam in Track.cpp (not declared in any header): rewrites a frozen-take pass's source window.
namespace lmms { void setFrozenTakeWindowProbeForTest(void (*probe)(qint64&, qint64&)); }

namespace
{

//! One sample track holding a single clip that starts at tick 0, in a cleared project.
SampleTrack* trackWithOneClip(const QString& dir)
{
	Song* const song = Engine::getSong();
	song->clearProject();
	song->getTimeline(Song::PlayMode::Song).setLoopEnabled(false);
	QVector<SampleClip*> clips;
	return taketest::makeTakeTrack(dir, 1, &clips);
}

qint64 s_injectedIn = 0;
qint64 s_injectedOut = 0;

//! The window probe: replaces the frame window the frozen-take pass computed with the injected one.
void injectWindow(qint64& in, qint64& out)
{
	in = s_injectedIn;
	out = s_injectedOut;
}

//! What one frozen-take pass did: whether play() queued a voice, how many frozen pool voices of the track the
//! engine then held, and the total frames of the last of them.
struct InjectedPass
{
	bool played = false;
	int voices = 0;
	qint64 frames = 0;
};

//! Counts the track's frozen pool voices among the engine's play handles and records the last one's total frames.
void countFrozenVoices(AudioEngine* audio, const Track* track, InjectedPass& pass)
{
	for (PlayHandle* handle : audio->playHandles())
	{
		auto* voice = handle->type() == PlayHandle::Type::SamplePlayHandle
			? static_cast<SamplePlayHandle*>(handle) : nullptr;
		if (voice == nullptr || !voice->isFromTrack(track) || !voice->isFrozenTakePoolVoice()) { continue; }
		++pass.voices;
		pass.frames = static_cast<qint64>(voice->totalFrames());
	}
}

//! One production pass (Track::play -> playFrozenTake) whose computed source window is replaced by [in, out).
InjectedPass playInjectedPass(Track* track, qint64 in, qint64 out)
{
	AudioEngine* const audio = Engine::audioEngine();
	s_injectedIn = in;
	s_injectedOut = out;
	setFrozenTakeWindowProbeForTest(&injectWindow);
	InjectedPass pass;
	pass.played = track->play(TimePos(10), audio->framesPerPeriod(), 0, -1);
	setFrozenTakeWindowProbeForTest(nullptr);
	audio->renderNextPeriod();  // the queued voice joins the engine's handle list
	countFrozenVoices(audio, track, pass);
	audio->removePlayHandlesOfTypes(track, PlayHandle::Type::SamplePlayHandle);
	return pass;
}

//! The frames a voice over @a windowFrames source frames plays for: the engine's own float ratio, on the 44.1 kHz take.
qint64 expectedOutputFrames(qint64 windowFrames)
{
	const float ratio = static_cast<float>(Engine::audioEngine()->outputSampleRate()) / 44100;
	return static_cast<qint64>(static_cast<float>(windowFrames) * ratio);
}

bool refusedPass(const InjectedPass& pass) { return !pass.played && pass.voices == 0; }

//! Freezes @a track whole (end <= start: the take plays to its own end) from a fresh tone file in @a dir.
bool freezeWholeTrack(SampleTrack* track, const QString& dir, QString* why)
{
	const QString wav = taketest::writeToneWav(QDir(dir).filePath(QStringLiteral("t.wav")), 330.0);
	return track->freezeTo(wav, 0, 0, {}, why, false);
}

} // namespace

class FrozenTakeWindowBoundsTest : public QObject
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

	//! Cluster new-p10-434: a source window ending beyond INT_MAX is cut to INT_MAX, not wrapped negative and refused.
	void frozenPassCutsAnEndBeyondIntMax()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		QString why;
		QVERIFY2(freezeWholeTrack(track, scratch.path(), &why), qPrintable(why));

		constexpr qint64 intMax = std::numeric_limits<int>::max();
		const InjectedPass pass = playInjectedPass(track, 0, intMax + 5000);
		QVERIFY2(pass.played, "a window ending past INT_MAX was refused instead of cut");
		QCOMPARE(pass.voices, 1);
		QVERIFY2(std::abs(pass.frames - expectedOutputFrames(intMax)) <= 256,
			qPrintable(QStringLiteral("the voice plays %1 frames").arg(pass.frames)));
	}

	//! Cluster new-p10-434: a window starting beyond INT_MAX is refused (never wrapped to a low frame) and releases the latch.
	void frozenPassBeyondIntMaxIsRefusedAndReleasesItsLatch()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* track = trackWithOneClip(scratch.path());
		QString why;
		QVERIFY2(freezeWholeTrack(track, scratch.path(), &why), qPrintable(why));

		constexpr qint64 intMax = std::numeric_limits<int>::max();
		constexpr qint64 wrapOffset = qint64(1) << 32;
		QVERIFY2(refusedPass(playInjectedPass(track, wrapOffset + 10, wrapOffset + 500)),
			"a window at 2^32 + 10 wrapped to frame 10 and queued a voice");
		QVERIFY2(refusedPass(playInjectedPass(track, intMax + 1, intMax + 9000)),
			"a window starting past INT_MAX queued a voice");

		const InjectedPass next = playInjectedPass(track, 10, 500);
		QVERIFY2(next.played && next.voices == 1, "the pass after the refusals was blocked by the pass latch");
		QVERIFY2(std::abs(next.frames - expectedOutputFrames(490)) <= 2,
			qPrintable(QStringLiteral("the voice plays %1 frames").arg(next.frames)));
	}
};

QTEST_GUILESS_MAIN(FrozenTakeWindowBoundsTest)
#include "FrozenTakeWindowBoundsTest.moc"
