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
//   * a period with no jump keeps exactly the ramp the clip builds for its start position;
//   * a SEEK (Timeline::setTicks, which the GUI can call at any moment) is followed the same way,
//     also into a clip whose target had no ramp at the block start, and after the last tick boundary.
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
constexpr int kSeekTick = 400;       // where the seeks of the seek cases land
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

//! What the tick-stretch probe does, and saw. The seam takes a plain function pointer, so the
//! probe's parameters and captures live here.
struct SeekProbeState
{
	FloatModel* model = nullptr;
	double startAbove = 0.0;   // the probe acts on the first stretch that starts above this frame
	tick_t seekTo = 0;
	int hits = 0;              // stretches that started above startAbove
	f_cnt_t firedAt = -1;      // the first frame of the stretch the seek was made after
	float valueBefore = 0.0f;  // the model's value when the seek was made
};

SeekProbeState g_seekProbe;

//! The seek: the GUI moving the play head while the render thread is inside a stretch.
void seekProbe(Song* song, f_cnt_t stretchStart)
{
	SeekProbeState& state = g_seekProbe;
	if (static_cast<double>(stretchStart) <= state.startAbove) { return; }
	if (state.hits++ > 0) { return; }
	state.firedAt = stretchStart;
	state.valueBefore = state.model->value();
	song->getTimeline().setTicks(state.seekTo);
}

//! Installs the seek probe, and clears it again on every exit path.
class SeekProbeGuard
{
public:
	SeekProbeGuard(FloatModel* model, double startAbove, tick_t seekTo)
	{
		g_seekProbe = SeekProbeState{};
		g_seekProbe.model = model;
		g_seekProbe.startAbove = startAbove;
		g_seekProbe.seekTo = seekTo;
		Song::setTickStretchProbeForTest(&seekProbe);
	}

	~SeekProbeGuard() { Song::setTickStretchProbeForTest(nullptr); }

	SeekProbeGuard(const SeekProbeGuard&) = delete;
};

//! Starts the song at @a startTick with no frame offset and renders ONE period; the reason it
//! could not, or an empty string.
QString renderFrom(Song* song, int startTick)
{
	song->stop();
	song->playSong();
	song->getTimeline().setTicks(startTick);
	if (song->getTimeline().frameOffset() != 0.0f)
	{
		return QStringLiteral("the period does not start at frame offset 0");
	}
	AutomatableModel::incrementPeriodCounter();
	song->processNextBuffer();
	return QString();
}

//! Renders one period from @a startTick with the seek probe armed.
QString renderWithSeek(Song* song, Rig& rig, int startTick, double startAbove, tick_t seekTo)
{
	const SeekProbeGuard probe(&rig.model, startAbove, seekTo);
	return renderFrom(song, startTick);
}

//! The ramp frames in [from, to) follow the clip's curve from @a tailTick on, @a from being its first frame.
QString followsCurveFrom(const AutomationRamp& ramp, const Period& period, f_cnt_t from, f_cnt_t to,
	tick_t tailTick, int clipStart, const QString& what)
{
	return firstMismatch(ramp, from, to, kCurveTolerance, what, [&](f_cnt_t f) {
		return curveAt(tailTick + (f - from) / period.framesPerTick, clipStart);
	});
}

//! The value buffer's frames in [from, to) are further than @a tolerance from @a expected(frame):
//! the first such frame described; an empty string when there is none.
template<class Expected>
QString bufferMismatch(const ValueBuffer& buffer, f_cnt_t from, f_cnt_t to, double tolerance,
	const QString& what, Expected expected)
{
	for (f_cnt_t f = from; f < to; ++f)
	{
		const double got = static_cast<double>(buffer.value(f));
		const double want = expected(f);
		if (std::abs(got - want) > tolerance)
		{
			return QStringLiteral("%1: frame %2 reads %3, expected %4 (tolerance %5)")
				.arg(what).arg(f).arg(got, 0, 'g', 8).arg(want, 0, 'g', 8).arg(tolerance);
		}
	}
	return QString();
}

//! Case 4's ramp: published after the seek, following the clip from the jump's frame on.
QString noRampSeekRamp(const Rig& rig, const Period& period, int clipStart)
{
	const AutomationRamp* ramp = rig.model.automationRamp();
	if (ramp == nullptr) { return QStringLiteral("the seek gave the target no ramp for the rest of the block"); }
	return followsCurveFrom(*ramp, period, period.wrap, period.frames, kSeekTick + 1, clipStart,
		QStringLiteral("after the seek (destination curve)"));
}

//! Case 4's value buffer: the model's old value before the jump, the destination curve after it.
QString noRampSeekBuffer(Rig& rig, const Period& period, int clipStart)
{
	const ValueBuffer* buffer = rig.model.valueBuffer();
	if (buffer == nullptr) { return QStringLiteral("the target has no per-sample buffer"); }
	const double before = static_cast<double>(g_seekProbe.valueBefore);
	const QString held = bufferMismatch(*buffer, 0, period.wrap, kExactTolerance,
		QStringLiteral("before the seek (value %1)").arg(before, 0, 'g', 8), [before](f_cnt_t) { return before; });
	if (!held.isEmpty()) { return held; }
	return bufferMismatch(*buffer, period.wrap, period.frames, kCurveTolerance,
		QStringLiteral("buffer after the seek"), [&](f_cnt_t f) {
			return curveAt(kSeekTick + 1 + (f - period.wrap) / period.framesPerTick, clipStart);
		});
}

//! Case 5: the seek was made in the last stretch, which started inside the period.
QString lastStretchSeekMade(const Period& period)
{
	const f_cnt_t at = g_seekProbe.firedAt;
	if (g_seekProbe.hits == 1 && at > 0 && at < period.frames) { return QString(); }
	return QStringLiteral("the probe hit %1 time(s), first stretch at frame %2 of %3: not the last stretch")
		.arg(g_seekProbe.hits).arg(at).arg(period.frames);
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

	//! The clip starts at tick 300, so its target has NO ramp when the block starts at tick 10. A
	//! seek to tick 400 lands at the first tick boundary (frame C): from there the target follows
	//! the clip at the play position the loop reached (tick 401), before it keeps the value it had.
	void aSeekIntoAClipWithoutARampFollowsItAfterTheJump()
	{
		constexpr int clipStart = 300;
		Song* song = Engine::getSong();
		TransportGuard guard(song, kFastTempo, false);
		Rig rig(song, clipStart);
		rig.model.setValue(0.9f);
		Period period;
		const QString geometry = readGeometry(&period);
		QVERIFY2(geometry.isEmpty(), qPrintable(geometry));
		const QString why = renderWithSeek(song, rig, 10, -1.0, kSeekTick);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		QVERIFY2(g_seekProbe.firedAt == 0, "the seek was not made after the block's first stretch");

		const QString ramp = noRampSeekRamp(rig, period, clipStart);
		QVERIFY2(ramp.isEmpty(), qPrintable(ramp));
		const QString buffer = noRampSeekBuffer(rig, period, clipStart);
		QVERIFY2(buffer.isEmpty(), qPrintable(buffer));
	}

	//! The block starts on tick 499 inside the clip (a ramp is published at its start). The seek to
	//! tick 800 is made while the LAST stretch plays, after the last tick boundary, so no tick
	//! boundary is left to see it: the ramp must follow the clip at tick 800 from that stretch on.
	void aSeekAfterTheLastTickBoundaryIsRebasedOverTheLastStretch()
	{
		constexpr int seekTick = 800;
		Song* song = Engine::getSong();
		TransportGuard guard(song, kFastTempo, false);
		Rig rig(song, 0);
		Period period;
		const QString geometry = readGeometry(&period);
		QVERIFY2(geometry.isEmpty(), qPrintable(geometry));
		const double lastStart = static_cast<double>(period.frames) - period.framesPerTick;
		const QString why = renderWithSeek(song, rig, kStartTick, lastStart, seekTick);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		const QString made = lastStretchSeekMade(period);
		QVERIFY2(made.isEmpty(), qPrintable(made));
		const AutomationRamp* ramp = rig.model.automationRamp();
		QVERIFY2(ramp != nullptr, "the target has no ramp for the block");

		const f_cnt_t last = g_seekProbe.firedAt;
		const QString before = firstMismatch(*ramp, 0, last, kCurveTolerance,
			QStringLiteral("before the last stretch"), [&](f_cnt_t f) {
				return curveAt(kStartTick + f / period.framesPerTick, 0);
			});
		QVERIFY2(before.isEmpty(), qPrintable(before));
		const QString after = followsCurveFrom(*ramp, period, last, period.frames, seekTick, 0,
			QStringLiteral("the last stretch (destination curve)"));
		QVERIFY2(after.isEmpty(), qPrintable(after));
	}
};

QTEST_GUILESS_MAIN(AutomationRampJumpTest)
#include "AutomationRampJumpTest.moc"
