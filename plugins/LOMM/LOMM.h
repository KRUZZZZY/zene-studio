/*
 * LOMM.h
 *
 * Copyright (c) 2023 Lost Robot <r94231/at/gmail/dot/com>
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


#ifndef LMMS_LOMM_H
#define LMMS_LOMM_H

#include <array>
#include <atomic>

#include "AudioPlugin.h"
#include "LOMMControls.h"

#include "BasicFilters.h"

namespace lmms
{

constexpr inline float LOMM_MIN_FLOOR = 0.00012589f;// -72 dBFS
constexpr inline float LOMM_MAX_LOOKAHEAD = 20.f;
constexpr inline float LOMM_AUTO_TIME_ADJUST = 5.f;

class LOMMEffect : public DefaultEffect
{
	Q_OBJECT
public:
	LOMMEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~LOMMEffect() override = default;

	EffectControls* controls() override
	{
		return &m_lommControls;
	}
	
	inline float msToCoeff(float ms)
	{
		return (ms == 0) ? 0 : std::exp(m_coeffPrecalc / ms);
	}

	//! The meter levels the control dialog draws (dBFS) for a band and a channel, as the
	//! audio thread published them at the end of its last period. Safe from any thread.
	float displayIn(int band, int channel) const
	{
		return m_publishedIn[band][channel].load(std::memory_order_relaxed);
	}
	float displayOut(int band, int channel) const
	{
		return m_publishedOut[band][channel].load(std::memory_order_relaxed);
	}

private slots:
	void changeSampleRate();

private:
	ProcessStatus processImpl(InterleavedBufferView<float, 2> inOut) override;

	LOMMControls m_lommControls;
	
	float m_sampleRate;
	
	StereoLinkwitzRiley m_lp1;
	StereoLinkwitzRiley m_lp2;
	
	StereoLinkwitzRiley m_hp1;
	StereoLinkwitzRiley m_hp2;
	
	BasicFilters<2> m_ap;
	
	bool m_needsUpdate;
	float m_coeffPrecalc;
	
	std::array<std::array<float, 2>, 3> m_yL;
	std::array<std::array<float, 2>, 3> m_rms;
	std::array<std::array<float, 2>, 3> m_gainResult;
	
	// The audio thread's working meter levels. Only processImpl() and the sample-rate handler
	// (which runs while processing is stopped) touch them; other threads read the snapshot.
	std::array<std::array<float, 2>, 3> m_displayIn;
	std::array<std::array<float, 2>, 3> m_displayOut;

	// Cluster new-p9-239: the snapshot the control dialog reads. The dialog used to read the
	// working levels above while the audio thread wrote them, a data race. publishMeters()
	// copies them here once per period; relaxed atomics suffice because each level is drawn
	// on its own and nothing else is published with it.
	static_assert(std::atomic<float>::is_always_lock_free, "meter publication must not lock");
	std::array<std::array<std::atomic<float>, 2>, 3> m_publishedIn;
	std::array<std::array<std::atomic<float>, 2>, 3> m_publishedOut;
	void publishMeters();
	
	std::array<float, 2> m_crestPeakVal;
	std::array<float, 2> m_crestRmsVal;
	std::array<float, 2> m_crestFactorVal;
	float m_crestTimeConst = 0.0f;
	
	std::array<std::array<float, 2>, 3> m_prevOut;
	
	std::array<std::array<std::vector<float>, 2>, 3> m_inLookBuf;
	std::array<std::array<std::vector<float>, 2>, 3> m_scLookBuf;
	
	int m_lookWrite = 0;
	int m_lookBufLength = 0;
	
	friend class LOMMControls;
};


} // namespace lmms

#endif // LMMS_LOMM_H
