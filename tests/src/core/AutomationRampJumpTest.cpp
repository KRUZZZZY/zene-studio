/*
 * AutomationRampJumpTest.cpp - a loop wrap inside an audio period and the
 *                              sample-accurate automation ramps (new-p11-66)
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
 * Free Software Foundation, Inc., 51 Franklin Street,
 * Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

// Song::processNextBuffer() builds every sample-accurate clip's AutomationRamp ONCE per
// audio period, at the position the period starts on, and publishes it to the clip's
// targets. A loop wrap inside the period moves the transport to the loop's start, so the
// frames after the wrap used to read the OLD position's curve. The contract this file pins,
// rendered through the real Song::processNextBuffer():
//
//   * a wrap that lands inside a period makes the frames from the wrap on follow the curve
//     at the loop's start, the frames before it keep the curve they had;
//   * when the clip does not cover the loop's start, the frames from the wrap on HOLD the
//     value of the frame before the wrap (nothing is read there, as on the per-tick path);
//   * a period with no jump keeps exactly the ramp the clip builds for its start position.
//
// Everything is deterministic: the transport is driven period by period, no timing is used.

#include <QtTest>

#include <cmath>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationRamp.h"
#include "AutomationTrack.h"
#include "Engine.h"
#include "Song.h"
#include "TimePos.h"
#include "Timeline.h"

using namespace lmms;

namespace
{

constexpr int kLoopBegin = 100;      // ticks
constexpr int kLoopEnd = 500;        // ticks
constexpr int kStartTick = 499;      // the last tick before the loop end
constexpr int kCurveTicks = 1000;    // the curve runs 0 -> 1 over this many ticks of its clip
constexpr int kFastTempo = 900;      // short ticks, so a wrap lands well inside a 256-frame period
constexpr double kCurveTolerance = 1e-3;   // stored units; a stale curve is ~0.4 off
constexpr double kExactTolerance = 1e-6;

//! The clip curve at the absolute tick @a tick, in stored units (0 -> 1 over kCurveTicks).
double curveAt(double tick, int clipStart)
{
	return (tick - static_cast<double>(clipStart)) / static_cast<double>(kCurveTicks);
}

//! A model, an automation track and a Linear, sample-accurate clip on it at @a clipStart.
struct Rig
{
	Rig(Song* song, int clipStart)
		: model{0.0f, 0.0f, 1.0f, 0.001f}
		, track(song)
		, clip(new AutomationClip(&track))
	{
		clip->setProgressionType(AutomationClip::ProgressionType::Linear);
		clip->setRampSetting(AutomationClip::RampSetting::On);
		clip->movePosition(clipStart);
		clip->addObject(&model);
		clip->putValue(TimePos(0), 0.0f, false, true);
		clip->putValue(TimePos(kCurveTicks), 1.0f, false, true);
	}

	FloatModel model;
	AutomationTrack track;
	AutomationClip* clip;
};

//! Puts the transport into a known state and gives it back on every exit path.
class TransportGuard
{
public:
	TransportGuard(Song* song, int tempo, bool loopEnabled)
		: m_song(song)
		, m_tempo(song->getTempo())
		, m_loopBegin(timeline().loopBegin())
		, m_loopEnd(timeline().loopEnd())
		, m_loopEnabled(timeline().loopEnabled())
	{
		m_song->stop();
		m_song->setTempo(tempo);
		timeline().setLoopPoints(TimePos(kLoopBegin), TimePos(kLoopEnd));
		timeline().setLoopEnabled(loopEnabled);
	}

	~TransportGuard()
	{
		m_song->stop();
		timeline().setLoopEnabled(m_loopEnabled);
		timeline().setLoopPoints(m_loopBegin, m_loopEnd);
		m_song->setTempo(m_tempo);
	}

	TransportGuard(const TransportGuard&) = delete;
	TransportGuard& operator=(const TransportGuard&) = delete;

private:
	Timeline& timeline() { return m_song->getTimeline(Song::PlayMode::Song); }

	Song* m_song;
	int m_tempo;
	TimePos m_loopBegin;
	TimePos m_loopEnd;
	bool m_loopEnabled;
};

//! What one rendered period left behind.
struct Period
{
	const AutomationRamp* ramp = nullptr;
	double framesPerTick = 0.0;
	f_cnt_t frames = 0;
	f_cnt_t wrap = 0;        // the frame the tick boundary into the loop end lands on
	tick_t endTick = 0;      // the play position after the period
};

//! Reads the geometry the engine runs with; returns the reason it is unusable, or an empty string.
QString readGeometry(Period* period)
{
	period->framesPerTick = static_cast<double>(Engine::framesPerTick());
	period->frames = Engine::audioEngine()->framesPerPeriod();
	period->wrap = static_cast<f_cnt_t>(std::ceil(Engine::framesPerTick()));
	if (period->framesPerTick * 2.0 >= static_cast<double>(period->frames))
	{
		return QStringLiteral("a tick (%1 frames) is not well under a period (%2 frames)")
			.arg(period->framesPerTick).arg(period->frames);
	}
	if (period->wrap <= 0 || period->wrap >= period->frames)
	{
		return QStringLiteral("the tick boundary at frame %1 is not inside the %2 frame period")
			.arg(period->wrap).arg(period->frames);
	}
	return QString();
}

//! Starts the song at kStartTick with no frame offset and renders ONE period.
QString renderPeriod(Song* song, const Rig& rig, Period* period)
{
	song->stop();
	song->playSong();
	song->getTimeline().setTicks(kStartTick);
	if (song->getTimeline().frameOffset() != 0.0f)
	{
		return QStringLiteral("the period does not start at frame offset 0");
	}
	AutomatableModel::incrementPeriodCounter();
	song->processNextBuffer();
	period->ramp = rig.model.automationRamp();
	period->endTick = song->getPlayPos().getTicks();
	return period->ramp == nullptr ? QStringLiteral("Song published no ramp to the target") : QString();
}

//! Geometry, then the render: the reason the period cannot be measured, or an empty string.
QString prepare(Song* song, const Rig& rig, Period* period)
{
	const QString geometry = readGeometry(period);
	return geometry.isEmpty() ? renderPeriod(song, rig, period) : geometry;
}

//! The first frame in [from, to) whose ramp value is further than @a tolerance from
//! @a expected(frame), described; an empty string when there is none.
template<class Expected>
QString firstMismatch(const AutomationRamp& ramp, f_cnt_t from, f_cnt_t to, double tolerance,
	const QString& what, Expected expected)
{
	for (f_cnt_t f = from; f < to; ++f)
	{
		const double got = static_cast<double>(ramp.valueAt(f));
		const double want = expected(f);
		if (std::abs(got - want) > tolerance)
		{
			return QStringLiteral("%1: frame %2 reads %3, expected %4 (tolerance %5)")
				.arg(what).arg(f).arg(got, 0, 'g', 8).arg(want, 0, 'g', 8).arg(tolerance);
		}
	}
	return QString();
}

//! The wrap went through: the play position is back in the loop, a few ticks after its start.
QString wrapHappened(const Period& period)
{
	const int ticksAfterWrap = static_cast<int>(static_cast<double>(period.frames - period.wrap)
		/ period.framesPerTick) + 1;
	if (period.endTick < kLoopBegin || period.endTick > kLoopBegin + ticksAfterWrap)
	{
		return QStringLiteral("the play position after the period is tick %1, not in [%2, %3]: no wrap")
			.arg(period.endTick).arg(kLoopBegin).arg(kLoopBegin + ticksAfterWrap);
	}
	return QString();
}

} // namespace


class AutomationRampJumpTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// The tests drive the periods themselves; a real device would advance on its own.
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! A wrap at frame W of the period: the frames before it follow the curve of the
	//! block's start (tick 499 on), the frames from it on the curve at the loop start (tick 100 on).
	void aLoopWrapInsideABlockFollowsTheLoopStartCurve()
	{
		Song* song = Engine::getSong();
		TransportGuard guard(song, kFastTempo, true);
		Rig rig(song, 0);
		Period period;
		const QString why = prepare(song, rig, &period);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		const QString wrapped = wrapHappened(period);
		QVERIFY2(wrapped.isEmpty(), qPrintable(wrapped));

		const QString before = firstMismatch(*period.ramp, 0, period.wrap, kCurveTolerance,
			QStringLiteral("before the wrap"), [&](f_cnt_t f) {
				return curveAt(kStartTick + f / period.framesPerTick, 0);
			});
		QVERIFY2(before.isEmpty(), qPrintable(before));
		const QString after = firstMismatch(*period.ramp, period.wrap, period.frames, kCurveTolerance,
			QStringLiteral("after the wrap (loop start curve)"), [&](f_cnt_t f) {
				return curveAt(kLoopBegin + (f - period.wrap) / period.framesPerTick, 0);
			});
		QVERIFY2(after.isEmpty(), qPrintable(after));
	}

	//! The clip starts at tick 300, past the loop start: nothing covers the position the
	//! wrap jumped to, so the frames from the wrap on hold the value of the frame before it.
	void aWrapOutOfAClipHoldsTheValueBeforeTheJump()
	{
		constexpr int clipStart = 300;
		Song* song = Engine::getSong();
		TransportGuard guard(song, kFastTempo, true);
		Rig rig(song, clipStart);
		Period period;
		const QString why = prepare(song, rig, &period);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		const QString wrapped = wrapHappened(period);
		QVERIFY2(wrapped.isEmpty(), qPrintable(wrapped));

		const QString before = firstMismatch(*period.ramp, 0, period.wrap, kCurveTolerance,
			QStringLiteral("before the wrap"), [&](f_cnt_t f) {
				return curveAt(kStartTick + f / period.framesPerTick, clipStart);
			});
		QVERIFY2(before.isEmpty(), qPrintable(before));
		const double held = static_cast<double>(period.ramp->valueAt(period.wrap - 1));
		const QString after = firstMismatch(*period.ramp, period.wrap, period.frames, kExactTolerance,
			QStringLiteral("after the wrap (held value %1)").arg(held, 0, 'g', 8),
			[held](f_cnt_t) { return held; });
		QVERIFY2(after.isEmpty(), qPrintable(after));
	}

	//! Control: with the loop off nothing jumps, and the published ramp is the one the clip
	//! builds for the period's start position - the rebase leaves an un-jumped block alone.
	void aBlockWithoutAJumpKeepsItsRamp()
	{
		Song* song = Engine::getSong();
		TransportGuard guard(song, kFastTempo, false);
		Rig rig(song, 0);
		Period period;
		const QString why = prepare(song, rig, &period);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		QVERIFY2(period.endTick > kStartTick,
			qPrintable(QStringLiteral("the play position after the period is tick %1").arg(period.endTick)));

		AutomationRamp expected;
		rig.clip->writeBlockRamp(expected, TimePos(kStartTick), period.frames, period.framesPerTick, 0);
		QVERIFY2(expected.knotCount() > 1, "the reference ramp has no curve to compare with");
		const QString same = firstMismatch(*period.ramp, 0, period.frames, kExactTolerance,
			QStringLiteral("un-jumped block"), [&](f_cnt_t f) {
				return static_cast<double>(expected.valueAt(f));
			});
		QVERIFY2(same.isEmpty(), qPrintable(same));
	}
};

QTEST_GUILESS_MAIN(AutomationRampJumpTest)
#include "AutomationRampJumpTest.moc"
