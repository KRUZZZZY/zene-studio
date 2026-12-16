/*
 * LinkPhaseLock.cpp - include/LinkPhaseLock.h: the beat-grid arithmetic of the
 *                     Ableton Link follower. Pure, allocation-free, and called
 *                     once per audio period.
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
 */

#include "LinkPhaseLock.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "TimePos.h"

namespace lmms::link
{

namespace
{

//! A count-in ends when the target is within this of the held position: well
//! below one sample at any tempo, so it only absorbs floating-point noise.
constexpr double HoldEpsilonBeats = 1e-9;

//! Zene's beat is a quarter note, DefaultTicksPerBar / 4 ticks - a Link beat.
constexpr double TicksPerBeat = DefaultTicksPerBar / 4.0;

} // namespace

double PhaseLock::signedDistance(double a, double b, double period)
{
	if (!(period > 0.0)) { return a - b; }
	// a - b - period * ceil((a - b) / period - 0.5) puts an exact half-period
	// difference on the POSITIVE boundary, which is the interval
	// include/LinkPhaseLock.h states; floor(x + 0.5) put it on the negative one.
	// LinkSyncEngine::signedPhaseDifference (src/core/LinkSync.cpp) is the same rule.
	return a - b - period * std::ceil((a - b) / period - 0.5);
}

double PhaseLock::nextPhaseMatch(double fromBeat, double beat, double period)
{
	if (!(period > 0.0)) { return fromBeat; }
	const double ahead = beat - fromBeat;
	return fromBeat + (ahead - period * std::floor(ahead / period));
}

void PhaseLock::reset()
{
	m_armed = false;
	m_locked = false;
	m_offset = 0.0;
	m_holdAt = 0.0;
}

void PhaseLock::arm(const PhaseLockInput& in)
{
	m_armed = true;
	m_locked = false;
	m_holdAt = in.zeneBeat;
	// The session beat at which the play head's current position sounds.
	const double startBeat = in.joinRunning ? in.sessionStartBeat
		: nextPhaseMatch(in.linkBeat, in.zeneBeat, in.quantum);
	// A whole number of quanta, so position and session share the phase.
	m_offset = in.quantum * std::round((in.zeneBeat - startBeat) / in.quantum);
}

PhaseLockOutput PhaseLock::step(const PhaseLockInput& in)
{
	if (in.started || !m_armed)
	{
		arm(in);
		// Armed WITHOUT a start (sync switched on while the song plays), and a
		// start that JOINS a session already playing: no count-in - both re-lock
		// in place, at most half a quantum away. The Hold is the local start's
		// alone (include/LinkPhaseLock.h).
		m_locked = !in.started || in.joinRunning;
	}
	const double target = in.linkBeat + m_offset;
	if (!m_locked)
	{
		if (target < m_holdAt - HoldEpsilonBeats)
		{
			return PhaseLockOutput{PhaseAction::Hold, target, target - in.zeneBeat, 0.0};
		}
		m_locked = true;
	}
	if (std::fabs(target - in.zeneBeat) > JumpBeats) { return relock(in, target); }
	return nudge(in, target);
}

PhaseLockOutput PhaseLock::relock(const PhaseLockInput& in, double target)
{
	// The phase-aligned position nearest the play head: a seek lands within
	// half a quantum of where it was asked to, on the session's grid.
	m_offset += in.quantum * std::round((in.zeneBeat - target) / in.quantum);
	const double aligned = in.linkBeat + m_offset;
	if (aligned < 0.0)
	{
		// The start of the timeline: the nearest aligned position is before beat
		// 0, where the play head cannot go (playHeadForBeat clamps there).
		// Jumping to the next aligned position would move almost a whole
		// quantum, so count in at the play head instead - hold until the
		// session's phase reaches it (at most half a quantum), then lock. A
		// re-lock never moves the play head farther than half a quantum.
		m_locked = false;
		m_holdAt = in.zeneBeat;
		return PhaseLockOutput{PhaseAction::Hold, aligned, aligned - in.zeneBeat, 0.0};
	}
	return PhaseLockOutput{PhaseAction::Jump, aligned, target - in.zeneBeat, aligned - in.zeneBeat};
}

PhaseLockOutput PhaseLock::nudge(const PhaseLockInput& in, double target) const
{
	const double error = target - in.zeneBeat;
	const double bound = MaxNudgeFraction * std::max(in.periodBeats, 0.0);
	return PhaseLockOutput{PhaseAction::Nudge, target, error, std::clamp(error, -bound, bound)};
}

PlayHead playHeadForBeat(double beats, double framesPerTick)
{
	// A session beat is a double from the peer and its magnitude is local to that
	// peer (ableton::Link::SessionState beatAtTime), so a re-lock target can sit
	// past what a tick holds - `transport.seek` reaches the last tick itself. Hold
	// the play head to the last tick rather than letting the cast below wrap it to
	// a negative one; inside the range nothing changes.
	constexpr double LastTick = static_cast<double>(std::numeric_limits<tick_t>::max());
	const double ticks = std::clamp(std::max(0.0, beats) * TicksPerBeat, 0.0, LastTick);
	const double whole = std::floor(ticks);
	return PlayHead{static_cast<tick_t>(whole), static_cast<float>((ticks - whole) * framesPerTick)};
}

} // namespace lmms::link
