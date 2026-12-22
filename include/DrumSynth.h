/*
 * DrumSynth.h - DrumSynth DS file renderer
 *
 * Copyright (c) 1998-2000 Paul Kellett (mda-vst.com)
 * Copyright (c) 2007 Paul Giblock <drfaygo/at/gmail.com>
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

#ifndef LMMS_DRUM_SYNTH_H
#define LMMS_DRUM_SYNTH_H

#include <cstddef>
#include <cstdint>

#include "LmmsTypes.h"

class QString;

namespace lmms {

class DrumSynth
{
public:
	DrumSynth() = default;
	//! Renders @a dsfile into @a wave (new[]-allocated, the caller owns it) and returns the file's full length in frames.
	//! With @a maxFrames > 0 only the leading whole 1200-frame blocks that cover @a maxFrames are rendered and allocated
	//! (see renderedFrameCount()), so @a wave then holds fewer frames than the return value; 0 renders the whole file.
	int GetDSFileSamples(QString dsfile, int16_t*& wave, int channels, sample_rate_t Fs, std::int64_t maxFrames = 0);
	//! The frames GetDSFileSamples() stores in @a wave for a file of @a length frames and a window of @a maxFrames.
	static long renderedFrameCount(long length, std::int64_t maxFrames);
#ifdef LMMS_TESTING
	//! Test seam: the frame count the most recent GetDSFileSamples() on this thread sized and rendered its buffer for.
	static long lastRenderedFramesForTesting();
#endif
	int LongestEnv();
	static long noiseBandStepCount(double quotient);

private:
	float LoudestEnv();
	void UpdateEnv(int e, long t);
	void GetEnv(int env, const char* sec, const char* key, QString ini);

	float waveform(float ph, int form);

	std::size_t GetPrivateProfileString(const char* sec,
		const char* key, const char* def, char* buffer,
		std::size_t size, QString file);
	int GetPrivateProfileInt(const char* sec, const char* key, int def, QString file);
	float GetPrivateProfileFloat(const char* sec, const char* key, float def, QString file);
};

} // namespace lmms

#endif // LMMS_DRUM_SYNTH_H
