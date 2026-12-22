/*
 * AutomationRampJumpSupport.h - the fixture shared by the automation ramp jump tests
 *                               (AutomationRampJumpTest, AutomationRampSeekTest; new-p11-66)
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

#ifndef LMMS_TEST_AUTOMATION_RAMP_JUMP_SUPPORT_H
#define LMMS_TEST_AUTOMATION_RAMP_JUMP_SUPPORT_H

// Header-only: the rig (a model, an automation track and a Linear clip), the transport guard,
// the period geometry, the frame-by-frame comparisons and the tick-stretch probe that makes a
// seek at a known frame. Every test that includes this header drives Song::processNextBuffer()
// period by period; nothing here uses timing.

#include <QString>
#include <QtTest>

#include <cmath>
#include <limits>

#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationRamp.h"
#include "AutomationTrack.h"
#include "Engine.h"
#include "Song.h"
#include "TimePos.h"
#include "Timeline.h"
#include "ValueBuffer.h"

namespace lmms::rampjump
{

inline constexpr int kLoopBegin = 100;      // ticks
inline constexpr int kLoopEnd = 500;        // ticks
inline constexpr int kStartTick = 499;      // the last tick before the loop end
inline constexpr int kCurveTicks = 1000;    // the curve runs 0 -> 1 over this many ticks of its clip
inline constexpr int kFastTempo = 900;      // short ticks (61.25 frames at 44.1 kHz), so several tick boundaries land inside a 256-frame period
inline constexpr double kCurveTolerance = 1e-3;   // stored units; a stale curve is ~0.4 off
inline constexpr double kExactTolerance = 1e-6;

//! The clip curve at the absolute tick @a tick, in stored units (0 -> 1 over kCurveTicks).
inline double curveAt(double tick, int clipStart)
{
	return (tick - static_cast<double>(clipStart)) / static_cast<double>(kCurveTicks);
}

//! A model, an automation track and a Linear, sample-accurate clip on it at @a clipStart.
struct Rig
{
	Rig(Song* song, int clipStart, AutomationClip::RampSetting ramp = AutomationClip::RampSetting::On)
		: model{0.0f, 0.0f, 1.0f, 0.001f}
		, track(song)
		, clip(new AutomationClip(&track))
	{
		clip->setProgressionType(AutomationClip::ProgressionType::Linear);
		clip->setRampSetting(ramp);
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
inline QString readGeometry(Period* period)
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

//! The value buffer's frames in [from, to) that are further than @a tolerance from
//! @a expected(frame): the first such frame described; an empty string when there is none.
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

//! What the tick-stretch probe does, and saw. The seam takes a plain function pointer, so the
//! probe's parameters and captures live here.
struct SeekProbeState
{
	FloatModel* model = nullptr;
	double startAbove = 0.0;   // the probe acts on the first stretch that starts above this frame
	tick_t seekTo = 0;
	int hits = 0;              // stretches that started above startAbove
	//! The first frame of the stretch the seek was made after; the largest frame until then.
	f_cnt_t firedAt = std::numeric_limits<f_cnt_t>::max();
	float valueBefore = 0.0f;  // the model's value when the seek was made
};

inline SeekProbeState g_seekProbe;

//! The seek: the GUI moving the play head while the render thread is inside a stretch.
inline void seekProbe(Song* song, f_cnt_t stretchStart)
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
	SeekProbeGuard& operator=(const SeekProbeGuard&) = delete;
};

//! Starts the song at @a startTick with no frame offset and renders ONE period; the reason it
//! could not, or an empty string.
inline QString renderFrom(Song* song, int startTick)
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
inline QString renderWithSeek(Song* song, Rig& rig, int startTick, double startAbove, tick_t seekTo)
{
	const SeekProbeGuard probe(&rig.model, startAbove, seekTo);
	return renderFrom(song, startTick);
}

} // namespace lmms::rampjump

#endif // LMMS_TEST_AUTOMATION_RAMP_JUMP_SUPPORT_H
