/*
 * SampleClipWarpCrossingTest.cpp - cluster new-p8-212: a warp marker crossed
 *                                  inside a rendered period changes the rate AT
 *                                  the marker, not at the next period.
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

/* The defect (Luna's patrol, cluster new-p8-212): `SamplePlayHandle` picked ONE
 * warp rate per render call - the rate at the source frame the period started
 * on - and applied it to the whole buffer. A marker crossed partway through the
 * period was ignored until the next call, so the audio past the marker came out
 * at the previous segment's speed while the handle still ended at its
 * precomputed timeline length.
 *
 * The fixture makes the error large and the expectation exact. The source is a
 * POSITION RAMP: source frame f has the level f / 2^19 (exact in float), so a
 * rendered frame states which source frame it was read from. The warp is
 *
 *   M0 = (source 0, tick 0)   M1 = (source S1, tick 1)   M2 = (S1 + 4 * 48 ticks of source, tick 49)
 *
 * i.e. natural speed (to within S1's rounding) for the first tick - about 400
 * output frames - and then FOUR times natural speed. The harness renders 4096-frame
 * periods, so M1 lies inside the first one: rendering the rest of that period at
 * the old speed puts the source about 11,000 frames behind the mapping.
 *
 * Its own executable: SampleClipWarpTest.cpp is already past the 500-line gate.
 */

#include <QtTest>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <span>
#include <vector>

#include "../core/AllocationProbe.h"

#include "AudioEngine.h"
#include "Engine.h"
#include "LmmsTypes.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "WarpMarkers.h"

using namespace lmms;

namespace
{

//! Source length: long enough that the clip is never the limiting factor.
constexpr int kSourceSeconds = 8;
//! Harness render period: long enough that a marker lies well inside it.
constexpr f_cnt_t kPeriod = 4096;
//! The ramp's slope: source frame f has the level f / 2^19, exact in float.
constexpr double kFramesPerLevel = 524288.0;
//! The second segment plays four times faster than natural, for 48 ticks.
constexpr double kFastSpeed = 4.0;
constexpr tick_t kFastTicks = 48;

std::vector<SampleFrame> makePositionRamp(int rate)
{
	const auto frames = static_cast<f_cnt_t>(kSourceSeconds) * rate;
	std::vector<SampleFrame> data(frames);
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		const auto level = static_cast<sample_t>(static_cast<double>(f) / kFramesPerLevel);
		data[f] = SampleFrame(level, level);
	}
	return data;
}

//! The source frame a rendered level was read from.
double sourceFrameOf(const SampleFrame& frame) { return static_cast<double>(frame[0]) * kFramesPerLevel; }

//! The warp above, its speeds, and the source frame the mapping places at each output frame.
struct CrossingWarp
{
	f_cnt_t s1 = 0;         //!< M1's source frame: one tick of natural frames, truncated
	double slowSpeed = 1.0; //!< source frames per output frame before M1
	double fastSpeed = 1.0; //!< ... and between M1 and M2

	//! Where the mapping is at output frame `j` (inside M0..M2).
	double expectedSourceAt(double j) const
	{
		const double crossing = s1 / slowSpeed;
		return j <= crossing ? j * slowSpeed : s1 + (j - crossing) * fastSpeed;
	}
};

CrossingWarp applyCrossingWarp(SampleClip& clip, int rate)
{
	const double natural = Engine::framesPerTick(rate);
	CrossingWarp warp;
	warp.s1 = static_cast<f_cnt_t>(natural);
	const auto fastFrames = static_cast<f_cnt_t>(std::llround(kFastSpeed * natural * kFastTicks));
	const std::array<WarpMarker, 3> markers{ WarpMarker{ 0, 0 }, WarpMarker{ warp.s1, 1 },
		WarpMarker{ warp.s1 + fastFrames, 1 + kFastTicks } };
	if (!clip.setWarpMarkers(std::span<const WarpMarker>(markers.data(), markers.size()))) { return {}; }
	warp.slowSpeed = warp.s1 / natural;
	warp.fastSpeed = fastFrames / (natural * kFastTicks);
	return warp;
}

SampleClip* makeRampClip(SampleTrack& track, int rate)
{
	auto* clip = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
	Q_ASSERT(clip != nullptr);
	auto data = makePositionRamp(rate);
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	return clip;
}

//! Every listed output frame of `rendered` (frame 0 = the handle's first) reads within `tolerance`
//! source frames of the mapping. Frames before the first ~1000 are skipped: the clip's edge fade may scale them.
void verifyReadsTheMapping(const std::vector<SampleFrame>& rendered, const CrossingWarp& warp,
	std::span<const f_cnt_t> frames, double tolerance)
{
	for (const f_cnt_t j : frames)
	{
		const double expected = warp.expectedSourceAt(static_cast<double>(j));
		const double got = sourceFrameOf(rendered[static_cast<std::size_t>(j)]);
		QVERIFY2(std::fabs(got - expected) <= tolerance,
			qPrintable(QStringLiteral("output frame %1 read source frame %2, the warp maps it to %3: "
				"the rate past the marker at source frame %4 was not applied at the marker")
				.arg(static_cast<qulonglong>(j)).arg(got, 0, 'f', 1).arg(expected, 0, 'f', 1)
				.arg(static_cast<qulonglong>(warp.s1))));
	}
}

} // namespace


class SampleClipWarpCrossingTest : public QObject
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

	/*! The resample path: two periods, M1 about 400 frames into the first one.
	 *  The tolerance covers the linear converter's one-input-frame delay at the
	 *  fast speed; the defect's error is about 11,000 source frames. */
	void aMarkerInsideAPeriodChangesTheRateAtTheMarker()
	{
		SampleTrack track(Engine::getSong());
		auto* clip = makeRampClip(track, m_rate);
		const CrossingWarp warp = applyCrossingWarp(*clip, m_rate);
		QVERIFY(warp.s1 > 0 && warp.s1 < kPeriod / 4);

		SamplePlayHandle handle(clip);
		QVERIFY(handle.totalFrames() > 2 * kPeriod);
		std::vector<SampleFrame> rendered(2 * kPeriod, SampleFrame(0.0f, 0.0f));
		handle.play(std::span<SampleFrame>(rendered.data(), kPeriod));
		handle.play(std::span<SampleFrame>(rendered.data() + kPeriod, kPeriod));

		const std::array<f_cnt_t, 5> frames{ 1000, 2000, kPeriod - 1, kPeriod + 1000, 2 * kPeriod - 1 };
		verifyReadsTheMapping(rendered, warp, frames, 3.0 * warp.fastSpeed);
	}

	/*! The muted pass (cluster new-p12-223) keeps the source in step with the
	 *  same ratio sequence the audible pass uses, so a marker crossed while the
	 *  track is muted must change the rate at the marker too: the first audible
	 *  period after the mute reads where the mapping is. */
	void aMarkerCrossedWhileMutedChangesTheRateAtTheMarker()
	{
		SampleTrack track(Engine::getSong());
		auto* clip = makeRampClip(track, m_rate);
		const CrossingWarp warp = applyCrossingWarp(*clip, m_rate);
		QVERIFY(warp.s1 > 0 && warp.s1 < kPeriod / 4);

		SamplePlayHandle handle(clip);
		std::vector<SampleFrame> rendered(2 * kPeriod, SampleFrame(0.0f, 0.0f));
		track.setMuted(true);
		handle.play(std::span<SampleFrame>(rendered.data(), kPeriod));
		track.setMuted(false);
		handle.play(std::span<SampleFrame>(rendered.data() + kPeriod, kPeriod));

		const std::array<f_cnt_t, 3> frames{ kPeriod + 1000, kPeriod + 3000, 2 * kPeriod - 1 };
		verifyReadsTheMapping(rendered, warp, frames, 3.0 * warp.fastSpeed);
	}

	/*! The pitch-preserving path takes the same rate from the same mapping
	 *  through the stretcher, so it must cross the marker in the same place. A
	 *  stretcher assembles its output from grains, so this compares the MEAN
	 *  source position over the middle half of the second period with the
	 *  mapping's position at its centre - a tolerance of 2000 source frames
	 *  against the defect's 11,000. */
	void aMarkerInsideAPeriodChangesTheStretchedRateAtTheMarker()
	{
		SampleTrack track(Engine::getSong());
		auto* clip = makeRampClip(track, m_rate);
		const CrossingWarp warp = applyCrossingWarp(*clip, m_rate);
		QVERIFY(warp.s1 > 0 && warp.s1 < kPeriod / 4);
		clip->setWarpStretchMode(WarpStretchMode::PreservePitch);

		SamplePlayHandle handle(clip);
		std::vector<SampleFrame> rendered(2 * kPeriod, SampleFrame(0.0f, 0.0f));
		handle.play(std::span<SampleFrame>(rendered.data(), kPeriod));
		handle.play(std::span<SampleFrame>(rendered.data() + kPeriod, kPeriod));

		const f_cnt_t from = kPeriod + kPeriod / 4;
		const f_cnt_t to = 2 * kPeriod - kPeriod / 4;
		double mean = 0.0;
		for (f_cnt_t j = from; j < to; ++j) { mean += sourceFrameOf(rendered[static_cast<std::size_t>(j)]); }
		mean /= static_cast<double>(to - from);
		const double expected = warp.expectedSourceAt(0.5 * (from + to));
		QVERIFY2(std::fabs(mean - expected) <= 2000.0,
			qPrintable(QStringLiteral("the stretched second period read source frame %1 on average, the "
				"warp maps its centre to %2: the marker inside the first period was not applied there")
				.arg(mean, 0, 'f', 1).arg(expected, 0, 'f', 1)));
	}

	/*! I8: splitting a period at a marker allocates nothing - the crossing
	 *  period is rendered under the allocation probe. */
	void crossingAMarkerDoesNotAllocate()
	{
		SampleTrack track(Engine::getSong());
		auto* clip = makeRampClip(track, m_rate);
		QVERIFY(applyCrossingWarp(*clip, m_rate).s1 > 0);
		SamplePlayHandle handle(clip);
		std::vector<SampleFrame> rendered(kPeriod, SampleFrame(0.0f, 0.0f));
		const auto span = std::span<SampleFrame>(rendered);

		test::resetAllocationCount();
		test::tlCountAllocations = true;
		handle.play(span);
		handle.play(span);
		test::tlCountAllocations = false;
		QCOMPARE(static_cast<qulonglong>(test::tlAllocationCount), static_cast<qulonglong>(0));
	}

private:
	int m_rate = 0;
};

QTEST_GUILESS_MAIN(SampleClipWarpCrossingTest)
#include "SampleClipWarpCrossingTest.moc"
