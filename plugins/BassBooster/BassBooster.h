/*
 * BassBooster.h - bass-booster-effect-plugin
 *
 * Copyright (c) 2006-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#ifndef BASS_BOOSTER_H
#define BASS_BOOSTER_H

#include "AudioPlugin.h"
#include "DspEffectLibrary.h"
#include "BassBoosterControls.h"

#include <atomic>

namespace lmms
{

class BassBoosterEffect : public DefaultEffect
{
public:
	BassBoosterEffect( Model* parent, const Descriptor::SubPluginFeatures::Key* key );
	~BassBoosterEffect() override = default;

	EffectControls* controls() override
	{
		return &m_bbControls;
	}


protected:
	void changeFrequency();
	void changeGain();
	void changeRatio();

	// The sample-rate request BassBoosterControls::changeFrequency() publishes on the thread
	// that delivers AudioEngine::sampleRateChanged() and processImpl() consumes on the audio
	// thread. It is an atomic handoff, not a plain bool: the two accesses are ordered by this
	// member alone (BUG new-p10-524).
	std::atomic<bool> m_frequencyChangeNeeded{false};

private:
	ProcessStatus processImpl(InterleavedBufferView<float, 2> inOut) override;

	DspEffectLibrary::MonoToStereoAdaptor<DspEffectLibrary::FastBassBoost> m_bbFX;

	BassBoosterControls m_bbControls;

	friend class BassBoosterControls;

} ;


} // namespace lmms

#endif
