/*
 * AutomationRamp.cpp - the per-sample automation ramp (feature-list row 9)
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

#include "AutomationRamp.h"

namespace lmms
{

void AutomationRamp::reset(f_cnt_t frames) noexcept
{
	m_knotCount = 0;
	m_frames = frames;
	m_refusals = 0;
	m_preFirstMask = 0;
}

bool AutomationRamp::addKnot(f_cnt_t frame, float value, bool preFirst) noexcept
{
	if (m_knotCount >= MaxKnots)
	{
		++m_refusals;
		return false;
	}
	// BUG 15 (new-p10-535): the block is only as long as reset() made it, so a knot
	// PAST its end is refused, exactly as a knot past the capacity is. Stored, it
	// would bend every frame INSIDE the block toward a value the block never reaches
	// (four frames with knots at 0 and 100 read 0.02 at frame 2 instead of 0.0):
	// valueAt() interpolates between the two knots around a frame, and nothing else
	// bounds the second one. `m_frames` ITSELF is the permitted endpoint - it is the
	// frame one past the block's last sample, and AutomationClip::writeBlockRamp()
	// writes the block's own end knot there so the last samples interpolate to where
	// the curve ends. A ramp that never got a block length (frames() == 0) has no
	// endpoint to check and keeps taking knots, which is how a plain ramp is built.
	if (m_frames > 0 && frame > m_frames)
	{
		++m_refusals;
		return false;
	}
	if (m_knotCount > 0 && frame < m_knots[m_knotCount - 1].frame)
	{
		++m_refusals;
		return false;
	}
	m_knots[m_knotCount].frame = frame;
	m_knots[m_knotCount].value = value;
	const std::uint32_t bit = std::uint32_t{1} << m_knotCount;
	if (preFirst) { m_preFirstMask |= bit; }
	else { m_preFirstMask &= ~bit; }
	++m_knotCount;
	return true;
}

void AutomationRamp::setValueBefore(f_cnt_t frameExclusive, float value) noexcept
{
	for (int i = 0; i < m_knotCount; ++i)
	{
		if (m_knots[i].frame < frameExclusive)
		{
			m_knots[i].value = value;
		}
	}
}

void AutomationRamp::setPreFirstValue(float value) noexcept
{
	for (int i = 0; i < m_knotCount; ++i)
	{
		if (knotPreFirst(i)) { m_knots[i].value = value; }
	}
}

void AutomationRamp::holdFrom(f_cnt_t frame) noexcept
{
	if (m_knotCount == 0) { return; }
	const f_cnt_t last = frame > 0 ? frame - 1 : 0;
	const float held = valueAt(last);
	int kept = 0;
	while (kept < m_knotCount && m_knots[kept].frame < frame) { ++kept; }
	m_knotCount = kept;
	m_preFirstMask &= kept >= MaxKnots ? ~std::uint32_t{0} : ((std::uint32_t{1} << kept) - 1u);
	// The frame before the jump carries the value the old curve had there, so the
	// frames up to it stay exact and everything after it holds that value.
	if (kept == 0 || m_knots[kept - 1].frame != last) { addKnot(last, held); }
}

void AutomationRamp::spliceFrom(f_cnt_t frame, const AutomationRamp& tail) noexcept
{
	if (frame <= 0)
	{
		*this = tail;
		return;
	}
	holdFrom(frame);
	for (int i = 0; i < tail.m_knotCount; ++i)
	{
		addKnot(frame + tail.m_knots[i].frame, tail.m_knots[i].value, tail.knotPreFirst(i));
	}
	m_frames = frame + tail.m_frames;
	m_refusals += tail.m_refusals;
}

void AutomationRamp::setBlockValue(float value) noexcept
{
	reset(m_frames);
	addKnot(0, value);
}

float AutomationRamp::valueAt(f_cnt_t frame) const noexcept
{
	if (m_knotCount == 0)
	{
		return 0.0f;
	}
	// Walk from the last knot down: the common case is a handful of knots and
	// the frame wants the tail of them, and a linear scan over at most
	// MaxKnots bounded knots allocates nothing and cannot run away.
	for (int i = m_knotCount - 1; i >= 0; --i)
	{
		if (m_knots[i].frame > frame)
		{
			continue;
		}
		if (i + 1 >= m_knotCount)
		{
			return m_knots[i].value;
		}
		const Knot& a = m_knots[i];
		const Knot& b = m_knots[i + 1];
		if (b.frame <= a.frame)
		{
			// Two knots on one frame: the later one is the value (a step).
			return b.value;
		}
		const float t = static_cast<float>(frame - a.frame) / static_cast<float>(b.frame - a.frame);
		return a.value + t * (b.value - a.value);
	}
	return m_knots[0].value;
}

const AutomationRamp::Knot& AutomationRamp::knot(int index) const noexcept
{
	static const Knot empty{0, 0.0f};
	if (index < 0 || index >= m_knotCount)
	{
		return empty;
	}
	return m_knots[index];
}

} // namespace lmms
