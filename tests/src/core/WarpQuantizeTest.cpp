/*
 * WarpQuantizeTest.cpp - quantise audio: a clip's transients warped onto the grid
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

/*! ED-137 (0.5.0 L07): warp.quantize on a sample clip of four bursts each 10 ticks after a quarter
 *  note - the markers land on the quarters (strength 1), stay where the bursts are (strength 0), one
 *  undo takes them back, and silent audio is refused not_found. detectOnsetFrames finds the bursts. */

#include <QtTest>

#include <cmath>
#include <memory>
#include <stdexcept>
#include <vector>

#include "AudioBurstSupport.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "ImportDetectionDsp.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;

namespace
{

constexpr int BurstTicks[] = {10, 58, 106, 154};

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

std::vector<SampleFrame> clicks(bool bursts)
{
	return test::burstAudio(200, bursts ? std::initializer_list<int>{10, 58, 106, 154} : std::initializer_list<int>{});
}

//! @a bursts noise bursts, each 10 ticks after a successive 48-tick step - the
//! same shape clicks() uses, repeated past the marker capacity.
std::vector<SampleFrame> manyClicks(int bursts)
{
	const double framesPerTick = Engine::framesPerTick();
	std::vector<SampleFrame> data(static_cast<std::size_t>((bursts * 48 + 96) * framesPerTick), SampleFrame(0.f, 0.f));
	unsigned seed = 7;
	for (int burst = 0; burst < bursts; ++burst)
	{
		const auto start = static_cast<std::size_t>((10 + 48 * burst) * framesPerTick);
		for (std::size_t i = 0; i < 1024 && start + i < data.size(); ++i)
		{
			seed = seed * 1103515245u + 12345u;
			const float noise = (static_cast<float>((seed >> 8) & 0xFFFF) / 32768.f - 1.f) * std::exp(-static_cast<float>(i) / 200.f);
			data[start + i] = SampleFrame(noise, noise);
		}
	}
	return data;
}

} // namespace

class WarpQuantizeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	void theDetectorFindsEveryBurst()
	{
		const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
		const std::vector<SampleFrame> data = clicks(true);
		std::vector<float> mono;
		for (const SampleFrame& frame : data) { mono.push_back(frame.left()); }
		const std::vector<std::int64_t> onsets = detection::detectOnsetFrames(mono.data(), mono.size(), rate);
		QCOMPARE(onsets.size(), std::size_t{4});
		for (std::size_t i = 0; i < onsets.size(); ++i)
		{
			const double expected = BurstTicks[i] * Engine::framesPerTick();
			QVERIFY2(std::abs(static_cast<double>(onsets[i]) - expected) < 2048.0, qPrintable(QStringLiteral("onset %1 at %2, burst at %3")
				.arg(i).arg(onsets[i]).arg(expected)));
		}
	}

	void theTransientsLandOnTheGrid()
	{
		SampleClip* clip = test::sampleClipOf(clicks(true));
		const QString id = control::clipIdOf(clip);
		const ControlResult done = run(QStringLiteral("warp.quantize"), {{QStringLiteral("clip"), id}, {QStringLiteral("grid"), 48}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("transients")).toInt(), 4);
		const WarpMarkers& warp = clip->warpMarkers();
		QCOMPARE(warp.size(), 4);
		for (int i = 0; i < warp.size(); ++i) { QCOMPARE(static_cast<int>(warp[i].offsetTicks), 48 * i); }
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(clip->warpMarkers().empty());
		// Strength 0: the markers stay where the bursts are heard (within the detector's window).
		QVERIFY(run(QStringLiteral("warp.quantize"), {{QStringLiteral("clip"), id}, {QStringLiteral("grid"), 48},
			{QStringLiteral("strength"), 0.0}}).ok);
		for (int i = 0; i < clip->warpMarkers().size(); ++i)
		{
			QVERIFY(std::abs(clip->warpMarkers()[i].offsetTicks - BurstTicks[i]) <= 6);
		}
		QCOMPARE(run(QStringLiteral("warp.quantize"), {{QStringLiteral("clip"), id}, {QStringLiteral("strength"), 2.0}}).errorKind,
			ControlErrorKind::InvalidArgs);
	}

	/*! The grid quantised onto is the SONG's, not the clip's own: a marker's
	 *  audio sounds at `origin + offsetTicks`, so the tick that has to land on
	 *  a grid step is the absolute timeline tick. With the same four bursts and
	 *  the clip at tick 10, the grid steps on the timeline are 0, 48, 96, 144
	 *  and the transients sound at 20, 68, 116, 164 - they belong there.
	 *  Rounding the clip-relative tick instead put them at 10, 58, 106, 154: a
	 *  grid ten ticks off the song's, which moves with the clip, so a clip
	 *  dropped a little late would sound a little late however often it was
	 *  quantised (docs/WARP.md: the snap is the PROJECT grid). */
	void theGridIsTheSongsNotTheClipsOrigin()
	{
		SampleClip* clip = test::sampleClipOf(clicks(true));
		clip->movePosition(TimePos(10));
		const tick_t origin = clip->startPosition().getTicks() + clip->startTimeOffset().getTicks();
		QCOMPARE(static_cast<int>(origin), 10);
		const QString id = control::clipIdOf(clip);
		const ControlResult done = run(QStringLiteral("warp.quantize"),
			{{QStringLiteral("clip"), id}, {QStringLiteral("grid"), 48}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("transients")).toInt(), 4);
		const WarpMarkers& warp = clip->warpMarkers();
		QCOMPARE(warp.size(), 4);
		for (int i = 0; i < warp.size(); ++i)
		{
			const tick_t onTimeline = origin + warp[i].offsetTicks;
			QVERIFY2(onTimeline % 48 == 0, qPrintable(QStringLiteral("marker %1 sounds at tick %2, off the 48 tick grid")
				.arg(i).arg(onTimeline)));
			QCOMPARE(static_cast<int>(onTimeline), 48 * i);
		}
		// One undo takes the whole set back, as everywhere else in the group.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(clip->warpMarkers().empty());
		// Strength 0 moves nothing, so the transients stay where they sound.
		QVERIFY(run(QStringLiteral("warp.quantize"), {{QStringLiteral("clip"), id}, {QStringLiteral("grid"), 48},
			{QStringLiteral("strength"), 0.0}}).ok);
		QCOMPARE(clip->warpMarkers().size(), 4);
		for (int i = 0; i < clip->warpMarkers().size(); ++i)
		{
			QVERIFY(std::abs(origin + clip->warpMarkers()[i].offsetTicks - (BurstTicks[i] + 10)) <= 10);
		}
	}

	/*! A transient may play BEFORE the clip's own origin - the engine's rule for
	 *  marker offsets is "strictly increasing", not "non-negative", and
	 *  offsetTicksProperty() therefore declares the bound signed. A clip whose
	 *  existing map pins an audio frame 1000 ticks before its origin puts every
	 *  transient at a negative relative tick, and strength 0 (no movement) must
	 *  still emit all four of them. A sentinel of -1 for "nothing emitted yet"
	 *  instead drops every one of them, so quantize reports not_found "no
	 *  transient found" for a clip whose audio plainly has four. */
	void negativeRelativeTicksAreStillEmitted()
	{
		SampleClip* clip = test::sampleClipOf(clicks(true));
		const QString id = control::clipIdOf(clip);
		QVERIFY(run(QStringLiteral("warp.add"), {{QStringLiteral("clip"), id},
			{QStringLiteral("source_frame"), 0}, {QStringLiteral("offset_ticks"), -1000}}).ok);

		const ControlResult done = run(QStringLiteral("warp.quantize"),
			{{QStringLiteral("clip"), id}, {QStringLiteral("grid"), 48},
				{QStringLiteral("strength"), 0.0}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("transients")).toInt(), 4);
		QCOMPARE(clip->warpMarkers().size(), 4);
		// Still strictly increasing in both coordinates, still all negative.
		for (int i = 0; i < clip->warpMarkers().size(); ++i)
		{
			QVERIFY(clip->warpMarkers()[i].offsetTicks < 0);
			if (i > 0)
			{
				QVERIFY(clip->warpMarkers()[i - 1].offsetTicks
					< clip->warpMarkers()[i].offsetTicks);
			}
		}
	}

	/*! A reversed clip's transients reach the grid in the opposite order: the
	 *  burst that is heard LAST is the first one in the source, so the ticks
	 *  descend with the source frames. The marker set is written in PLAY frames
	 *  - the coordinate the warp map itself is written in - and the transients
	 *  are walked in play-frame order, so all four of them survive the "strictly
	 *  increasing" rule. Before, the ascending-only rule kept the first
	 *  transient and dropped the other three. */
	void aReversedClipKeepsEveryTransientInOrder()
	{
		SampleClip* clip = test::sampleClipOf(clicks(true));
		clip->sample().setReversed(true);
		const QString id = control::clipIdOf(clip);
		const ControlResult done = run(QStringLiteral("warp.quantize"),
			{{QStringLiteral("clip"), id}, {QStringLiteral("grid"), 48}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("transients")).toInt(), 4);
		const WarpMarkers& warp = clip->warpMarkers();
		QCOMPARE(warp.size(), 4);
		const auto size = static_cast<f_cnt_t>(clip->sample().sampleSize());
		for (int i = 0; i < warp.size(); ++i)
		{
			// on the grid, and strictly increasing in both coordinates
			QCOMPARE(static_cast<int>(warp[i].offsetTicks % 48), 0);
			if (i > 0)
			{
				QVERIFY(warp[i - 1].offsetTicks < warp[i].offsetTicks);
				QVERIFY(warp[i - 1].sourceFrame < warp[i].sourceFrame);
			}
		}
		// the markers are PLAY frames: the burst heard first is the one the
		// source carries last, so it is played early - a source frame near the
		// start of the window, not near its end.
		QVERIFY(warp[0].sourceFrame < size / 2);
		QVERIFY(warp[3].sourceFrame > size / 2);
	}

	/*! A trimmed reversed clip sounds the MIRROR of its window, so its
	 *  transients are the ones of the audio it plays - not the ones of the
	 *  region the window names, which it never plays. The fixture's bursts sit
	 *  in BOTH halves and the window covers the first one, so a detector that
	 *  looked at the window found the two bursts of the half the clip does not
	 *  play - and their ticks collapse onto the play window's edge, so the
	 *  quantise kept one of them instead of the two the clip actually plays. */
	void aTrimmedReversedClipQuantisesTheAudioItPlays()
	{
		SampleClip* clip = test::sampleClipOf(clicks(true));
		const auto framesPerTick = static_cast<f_cnt_t>(Engine::framesPerTick());
		clip->setSamplePlayLength(100 * framesPerTick);
		clip->sample().setReversed(true);
		const QString id = control::clipIdOf(clip);
		const ControlResult done = run(QStringLiteral("warp.quantize"),
			{{QStringLiteral("clip"), id}, {QStringLiteral("grid"), 48}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		// the two bursts of the second half are the ones the clip plays
		QCOMPARE(done.result.value(QStringLiteral("transients")).toInt(), 2);
		const WarpMarkers& warp = clip->warpMarkers();
		QCOMPARE(warp.size(), 2);
		for (int i = 0; i < warp.size(); ++i)
		{
			QCOMPARE(static_cast<int>(warp[i].offsetTicks % 48), 0);
			if (i > 0) { QVERIFY(warp[i - 1].offsetTicks < warp[i].offsetTicks); }
		}
	}

	/*! Past the 128-marker capacity the tail must not silently drop: the
	 *  markers are chosen across the whole clip (first and last transient
	 *  included, all on the grid) and the result reports how many detected
	 *  transients became no marker. Before the fix the loop stopped at the
	 *  128th transient, so the last marker sat at tick 48*127 and no count
	 *  of the omitted tail was reported. */
	void transientsPastTheMarkerLimitAreSpreadAcrossTheClipAndReported()
	{
		constexpr int bursts = 140;
		SampleClip* clip = test::sampleClipOf(manyClicks(bursts));
		const QString id = control::clipIdOf(clip);
		const ControlResult done = run(QStringLiteral("warp.quantize"), {{QStringLiteral("clip"), id}, {QStringLiteral("grid"), 48}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("transients")).toInt(), bursts);
		QCOMPARE(clip->warpMarkers().size(), WarpMarkers::MaxMarkers);
		QVERIFY(done.result.contains(QStringLiteral("omitted_transients")));
		QCOMPARE(done.result.value(QStringLiteral("omitted_transients")).toInt(), bursts - WarpMarkers::MaxMarkers);
		QCOMPARE(static_cast<int>(clip->warpMarkers()[0].offsetTicks), 0);
		QCOMPARE(static_cast<int>(clip->warpMarkers()[WarpMarkers::MaxMarkers - 1].offsetTicks), 48 * (bursts - 1));
		for (int i = 0; i < clip->warpMarkers().size(); ++i)
		{
			QCOMPARE(static_cast<int>(clip->warpMarkers()[i].offsetTicks % 48), 0);
			if (i > 0) { QVERIFY(clip->warpMarkers()[i - 1].offsetTicks < clip->warpMarkers()[i].offsetTicks); }
		}
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(clip->warpMarkers().empty());
	}

	void silenceIsRefused()
	{
		SampleClip* clip = test::sampleClipOf(clicks(false));
		QCOMPARE(run(QStringLiteral("warp.quantize"), {{QStringLiteral("clip"), control::clipIdOf(clip)}}).errorKind,
			ControlErrorKind::NotFound);
		QVERIFY(clip->warpMarkers().empty());
	}

	void burstAudioRejectsNonpositiveTickCounts()
	{
		QVERIFY_EXCEPTION_THROWN(test::burstAudio(-1, {}), std::invalid_argument);
	}
};

QTEST_MAIN(WarpQuantizeTest)
#include "WarpQuantizeTest.moc"
