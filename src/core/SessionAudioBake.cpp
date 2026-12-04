/*
 * SessionAudioBake.cpp - warp and repitch of an audio cell's clip, off the audio thread (Q050-013)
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

#include "SessionAudioBake.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include "AudioResampler.h"
#include "AudioStretcher.h"
#include "SessionModel.h"

namespace lmms::sessionaudio
{

bool BakeParams::isIdentity() const noexcept
{
	return std::fabs(warpSpeed - 1.0) < 1e-9 && std::fabs(pitchRatio - 1.0) < 1e-9;
}

BakeParams bakeParamsFor(const ClipSlot& slot, double tempo) noexcept
{
	BakeParams params;
	if (slot.warp() && slot.warpBpm() > 0.0 && tempo > 0.0) { params.warpSpeed = tempo / slot.warpBpm(); }
	params.pitchRatio = std::exp2((static_cast<double>(slot.transpose()) + slot.detune() / 100.0) / 12.0);
	return params;
}

namespace
{

//! The most frames one baked clip may have (8 GiB of stereo floats). A malformed project or command can ask for a
//! warp speed or pitch ratio so small that frames / factor leaves the range of size_t; converting that double is
//! undefined, so it is refused before the cast and the bake yields nothing (the cell then plays its file as it is).
constexpr double MaxBakedFrames = 1073741824.0;

//! @a length as a frame count, or 0 when it is not a finite number within MaxBakedFrames.
std::size_t boundedFrames(double length) noexcept
{
	if (!std::isfinite(length) || length > MaxBakedFrames) { return 0; }
	return static_cast<std::size_t>(std::max(1.0, length));
}

//! frames / factor, or NaN when the factor is not a finite positive number.
double quotient(std::size_t frames, double factor) noexcept
{
	if (!std::isfinite(factor) || factor <= 0.0) { return std::nan(""); }
	return static_cast<double>(frames) / factor;
}

std::vector<SampleFrame> stretched(const SampleFrame* source, std::size_t frames, double speed)
{
	const std::size_t out = boundedFrames(std::round(quotient(frames, speed)));
	if (out == 0) { return {}; }
	std::vector<SampleFrame> dst(out);
	auto stretcher = std::make_unique<AudioStretcher>();  // ~30 KB of state: not for the stack
	stretcher->prepare();
	stretcher->process(source, static_cast<f_cnt_t>(frames), dst.data(), static_cast<f_cnt_t>(out), speed);
	return dst;
}

std::vector<SampleFrame> repitched(const SampleFrame* source, std::size_t frames, double ratio)
{
	// Playing `ratio` times faster is the same as resampling to 1/ratio of the length.
	const std::size_t capacity = boundedFrames(std::ceil(quotient(frames, ratio)));
	if (capacity == 0) { return {}; }
	AudioResampler resampler(AudioResampler::Mode::SincMedium);
	resampler.setRatio(1.0 / ratio);
	std::vector<SampleFrame> out(capacity + 8);
	const auto result = resampler.process({&source[0][0], 2, frames}, {&out[0][0], 2, out.size()});
	out.resize(static_cast<std::size_t>(result.outputFramesGenerated));
	return out;
}

} // namespace

std::vector<SampleFrame> bakeClip(const SampleFrame* source, std::size_t frames, const BakeParams& params)
{
	if (frames == 0) { return {}; }
	std::vector<SampleFrame> current;
	const SampleFrame* from = source;
	std::size_t count = frames;
	if (std::fabs(params.warpSpeed - 1.0) >= 1e-9 && params.warpSpeed > 0.0)
	{
		current = stretched(from, count, params.warpSpeed);
		if (current.empty()) { return {}; }  // an unusable speed: nothing is baked
		from = current.data();
		count = current.size();
	}
	if (std::fabs(params.pitchRatio - 1.0) >= 1e-9 && params.pitchRatio > 0.0)
	{
		current = repitched(from, count, params.pitchRatio);
		return current;
	}
	if (!current.empty()) { return current; }
	return std::vector<SampleFrame>(source, source + frames);
}

} // namespace lmms::sessionaudio
