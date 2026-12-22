/*
 * FixedRateAudioDevice.h - a test audio device that reports one fixed sample rate and runs nothing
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

#ifndef LMMS_TESTS_FIXED_RATE_AUDIO_DEVICE_H
#define LMMS_TESTS_FIXED_RATE_AUDIO_DEVICE_H

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "LmmsTypes.h"

namespace lmms::test
{

/*! A device the test installs through AudioEngine::storeAudioDevice()/setAudioDevice() to pin the
 *  engine's output rate: it runs no thread and no callback, and reports exactly @a sampleRate.
 *  AudioDevice::setSampleRateForTesting is the LMMS_TESTING seam that pins it. A replacement at the
 *  SAME rate is the case a rate change cannot be inferred from - the swap itself is the only signal. */
class FixedRateAudioDevice final : public AudioDevice
{
public:
	FixedRateAudioDevice(AudioEngine* engine, sample_rate_t sampleRate) :
		AudioDevice(DEFAULT_CHANNELS, engine)
	{
		setSampleRateForTesting(sampleRate);
	}

private:
	void startProcessingImpl() override {}
	void stopProcessingImpl() override {}
};

} // namespace lmms::test

#endif // LMMS_TESTS_FIXED_RATE_AUDIO_DEVICE_H
