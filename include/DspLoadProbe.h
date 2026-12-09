/*
 * DspLoadProbe.h - how much of a period a piece of the render took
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

#ifndef LMMS_DSP_LOAD_PROBE_H
#define LMMS_DSP_LOAD_PROBE_H

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>

#include "LmmsTypes.h"

namespace lmms
{

/*! 0.5.0 W3 (WF-104, CPU load per channel): times the scope it lives in and folds the share of the
 *  period it took - in percent of the period's duration - into @a load, smoothed over recent periods.
 *  AUDIO THREAD: two steady-clock reads and one relaxed atomic load and store; it allocates nothing,
 *  takes no lock and makes no blocking call. The reader (mixer.cpu_load) does a relaxed load. */
class DspLoadProbe
{
	static_assert(std::atomic<float>::is_always_lock_free, "the audio thread's load figure must be a lock-free atomic");

public:
	DspLoadProbe(std::atomic<float>& load, f_cnt_t frames, sample_rate_t rate) noexcept :
		m_load(load),
		m_periodSeconds(rate > 0 ? static_cast<double>(frames) / rate : 0.0),
		m_start(std::chrono::steady_clock::now())
	{
	}

	~DspLoadProbe()
	{
		if (m_periodSeconds <= 0.0) { return; }
		const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count();
		const float previous = m_load.load(std::memory_order_relaxed);
		m_load.store(smoothedLoad(previous, 100.0 * took / m_periodSeconds), std::memory_order_relaxed);
	}

	DspLoadProbe(const DspLoadProbe&) = delete;
	DspLoadProbe& operator=(const DspLoadProbe&) = delete;

	//! The weight of the newest period: about the last 20 periods count.
	static constexpr float Smoothing = 0.1f;

	/*! The next smoothed load. `percent` is a share of one period in percent,
	 *  computed in double before this narrowing: a stalled period can make it
	 *  past float range (an extreme ``periodSeconds`` in SynthesisLoad::fold,
	 *  or a ``took`` that never ends), and the cast would store infinity,
	 *  which the next fold turns into NaN forever. Saturate in double to the
	 *  finite float range first; a percent inside it folds exactly as before.
	 *  A negative or NaN percent (no real duration produces one) folds as 0. */
	static float smoothedLoad(float previous, double percent) noexcept
	{
		const double bounded = std::isfinite(percent)
			? std::clamp(percent, 0.0, static_cast<double>(std::numeric_limits<float>::max()))
			: (percent > 0.0 ? static_cast<double>(std::numeric_limits<float>::max()) : 0.0);
		const float sample = static_cast<float>(bounded);
		return previous + (sample - previous) * Smoothing;
	}

private:
	std::atomic<float>& m_load;
	double m_periodSeconds;
	std::chrono::steady_clock::time_point m_start;
};

} // namespace lmms

#endif // LMMS_DSP_LOAD_PROBE_H
