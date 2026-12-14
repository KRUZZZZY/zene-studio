/*
 * RubberBandPoolLifetimeTest.cpp - a claimed Rubber Band voice outlives the pool that built it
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

/*! Cluster new-p9-398: destroying a RubberBandPool freed a RubberBandVoice that a
 *  play handle still held (claimed).
 *
 *  A SamplePlayHandle claims a voice in its constructor and releases it in its
 *  destructor. A clip's destructor removes only the handles the AudioEngine
 *  lists; a handle the engine already retired, or one that is not in the engine,
 *  still holds the voice when its pool dies with the clip, and its destructor
 *  then wrote to freed memory. The intended behaviour, observed through
 *  RubberBandVoice::liveVoices():
 *   * a claimed voice outlives its pool and is freed once it is released
 *     (RubberBandPool::recycleNow() or the background recycler);
 *   * unclaimed voices still die with the pool;
 *   * the same holds through a SampleClip deleted under a live handle.
 *  No slot skips: a build without Rubber Band checks that the pool hands out nothing.
 */

#include <QtTest>

#include <cmath>
#include <memory>
#include <vector>

#include "AudioEngine.h"
#include "Engine.h"
#include "RubberBandStretch.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "WarpMarkers.h"

using namespace lmms;

namespace
{

constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kLowTone = 440.0;
constexpr double kHighTone = 660.0;
constexpr int kPoolRate = 44100;
constexpr f_cnt_t kBlockFrames = 256;

SampleClip* makeClip(SampleTrack& track, int rate)
{
	auto* clip = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
	std::vector<SampleFrame> data(static_cast<std::size_t>(2 * rate));
	for (std::size_t f = 0; f < data.size(); ++f)
	{
		const auto value = static_cast<sample_t>(0.5 * std::sin(kTwoPi * kLowTone * f / rate)
			+ 0.3 * std::sin(kTwoPi * kHighTone * f / rate));
		data[f] = SampleFrame(value, value);
	}
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	return clip;
}

//! The clip's 2 s pinned to half the ticks: a 2x warp, at the SOURCE's rate.
void applyTwoTimesWarp(SampleClip& clip, int sourceRate)
{
	const auto frames = static_cast<f_cnt_t>(clip.sample().sampleSize());
	const auto ticks = static_cast<tick_t>(std::llround(frames / (2.0 * Engine::framesPerTick(sourceRate))));
	const std::array<WarpMarker, 2> markers{ WarpMarker{ 0, 0 }, WarpMarker{ frames, ticks } };
	QVERIFY(clip.setWarpMarkers(std::span<const WarpMarker>(markers.data(), markers.size())));
}

std::vector<SampleFrame> sineSource(f_cnt_t frames)
{
	std::vector<SampleFrame> data(static_cast<std::size_t>(frames));
	for (std::size_t f = 0; f < data.size(); ++f)
	{
		const auto value = static_cast<sample_t>(0.5 * std::sin(kTwoPi * kLowTone * f / kPoolRate));
		data[f] = SampleFrame(value, value);
	}
	return data;
}

//! One 256-frame block through a voice a holder still owns.
f_cnt_t renderOneBlock(RubberBandVoice& voice)
{
	const std::vector<SampleFrame> source = sineSource(1024);
	std::vector<SampleFrame> out(static_cast<std::size_t>(kBlockFrames));
	voice.begin(1.0);
	return voice.render(source.data(), static_cast<f_cnt_t>(source.size()), out.data(), kBlockFrames, 1.0);
}

//! The live count once every released voice has been reset (and so freed, if orphaned).
int settledLiveVoices()
{
	RubberBandPool::recycleNow();
	return RubberBandVoice::liveVoices();
}

//! When the claimed voice was already freed under the handle, the handle's destructor would
//! write to freed memory and the run would die in heap corruption instead of reporting the
//! failing QCOMPARE; the handle is leaked so the failure reads as an assertion.
void leakIfOrphaned(std::unique_ptr<SamplePlayHandle>& handle, int live, int expected)
{
	if (live != expected) { (void) handle.release(); }
}

} // namespace


class RubberBandPoolLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		m_rate = Engine::audioEngine()->outputSampleRate();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void aClaimedVoiceOutlivesItsPool()
	{
		if (!RubberBandPool::available())
		{
			RubberBandPool unavailable(kPoolRate, WarpStretchMode::Complex);
			QCOMPARE(unavailable.claim(), nullptr);
			return;
		}
		const int before = settledLiveVoices();
		auto pool = std::make_unique<RubberBandPool>(kPoolRate, WarpStretchMode::Complex);
		QCOMPARE(RubberBandVoice::liveVoices(), before + RubberBandPool::VoiceCount);
		RubberBandVoice* voice = pool->claim();
		QVERIFY(voice != nullptr);

		pool.reset();
		QCOMPARE(RubberBandVoice::liveVoices(), before + 1);

		QCOMPARE(renderOneBlock(*voice), kBlockFrames);
		voice->release();
		RubberBandPool::recycleNow();
		QCOMPARE(RubberBandVoice::liveVoices(), before);
	}

	void unclaimedVoicesDieWithThePool()
	{
		if (!RubberBandPool::available()) { return; }
		const int before = settledLiveVoices();
		auto pool = std::make_unique<RubberBandPool>(kPoolRate, WarpStretchMode::Complex);
		RubberBandVoice* voice = pool->claim();
		QVERIFY(voice != nullptr);
		voice->release();

		pool.reset();
		QCOMPARE(RubberBandVoice::liveVoices(), before);
	}

	void aHandleOutlivesItsDeletedClip()
	{
		if (!RubberBandPool::available()) { return; }
		SampleTrack track(Engine::getSong());
		auto* clip = makeClip(track, m_rate);
		QVERIFY(clip != nullptr);
		applyTwoTimesWarp(*clip, m_rate);
		clip->setWarpStretchMode(WarpStretchMode::Complex);
		QVERIFY(clip->rubberBandPool() != nullptr);
		const int before = settledLiveVoices();

		auto handle = std::make_unique<SamplePlayHandle>(clip, clip->sampleWindow());
		QCOMPARE(clip->rubberBandPool()->readyVoices(), RubberBandPool::VoiceCount - 1);

		delete clip;
		const int expected = before - RubberBandPool::VoiceCount + 1;
		leakIfOrphaned(handle, RubberBandVoice::liveVoices(), expected);
		QCOMPARE(RubberBandVoice::liveVoices(), expected);

		handle.reset();
		RubberBandPool::recycleNow();
		QCOMPARE(RubberBandVoice::liveVoices(), before - RubberBandPool::VoiceCount);
	}

private:
	int m_rate = 44100;
};

QTEST_GUILESS_MAIN(RubberBandPoolLifetimeTest)

#include "RubberBandPoolLifetimeTest.moc"
