/*
 * SampleBufferResample.cpp - a whole sample buffer at another rate (offline)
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

#include "SampleBufferResample.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "AudioResampler.h"

namespace lmms
{

namespace
{

//! Feed @a inFrames frames through @a resampler into @a output from @a outPos on, until the input
//! is used up, the output is full, or the resampler takes nothing more.
void pump(AudioResampler& resampler, const SampleFrame* in, f_cnt_t inFrames, std::vector<SampleFrame>& output, f_cnt_t& outPos)
{
	while (inFrames > 0 && outPos < static_cast<f_cnt_t>(output.size()))
	{
		const auto result = resampler.process(
			InterleavedBufferView<const float>(reinterpret_cast<const float*>(in), 2, inFrames),
			InterleavedBufferView<float>(reinterpret_cast<float*>(output.data() + outPos), 2,
				static_cast<f_cnt_t>(output.size()) - outPos));
		if (result.inputFramesUsed == 0 && result.outputFramesGenerated == 0) { break; }
		in += result.inputFramesUsed;
		inFrames -= result.inputFramesUsed;
		outPos += result.outputFramesGenerated;
	}
}

} // namespace

auto resampleBuffer(const std::shared_ptr<const SampleBuffer>& input, sample_rate_t rate)
	-> std::shared_ptr<const SampleBuffer>
{
	// Luna cluster 5285: the target rate was checked but a zero SOURCE rate was not, and the
	// ratio below is target/source. A buffer that cannot state its own rate is passed through
	// untouched, the same way the other unusable cases are.
	// A zero target rate is an invalid request: nullptr is the failure signal, not the input.
	if (!input || rate == 0)
	{
		return nullptr;
	}
	if (input->empty() || input->sampleRate() == 0 || input->sampleRate() == rate)
	{
		return input;
	}
	// The result has to carry its rate in an `int` (SampleBuffer's constructor), so a larger target
	// rate cannot be stored at all - narrowing it is implementation-defined - and is unusable.
	if (rate > static_cast<sample_rate_t>(std::numeric_limits<int>::max()))
	{
		return input;
	}
	// libsamplerate's own window, whose authority is AudioResampler::process(): it hands this ratio
	// to src_process(), which fails outside [1/256, 256] with SRC_ERR_BAD_SRC_RATIO
	// (src/3rdparty/libsamplerate/common.h:27). The bound also caps the result at 256x the input,
	// so `wanted + 8192` below cannot overflow.
	constexpr double MinRatio = 1.0 / 256.0;
	constexpr double MaxRatio = 256.0;
	const double ratio = static_cast<double>(rate) / input->sampleRate();
	if (ratio < MinRatio || ratio > MaxRatio)
	{
		return input;
	}
	AudioResampler resampler(AudioResampler::Mode::SincBest, 2);
	resampler.setRatio(input->sampleRate(), rate);
	const auto wanted = static_cast<f_cnt_t>(std::llround(static_cast<double>(input->size()) * ratio));
	// Room for the filter's own delay; trimmed to `wanted` at the end.
	std::vector<SampleFrame> output(static_cast<std::size_t>(wanted) + 8192);
	f_cnt_t outPos = 0;
	pump(resampler, input->data(), static_cast<f_cnt_t>(input->size()), output, outPos);
	// Flush the filter's delay with silence, so the end of the audio is not cut.
	const std::vector<SampleFrame> silence(4096);
	while (outPos < wanted)
	{
		const f_cnt_t before = outPos;
		pump(resampler, silence.data(), static_cast<f_cnt_t>(silence.size()), output, outPos);
		if (outPos == before) { break; }
	}
	output.resize(static_cast<std::size_t>(std::min(outPos, wanted)));
	// The new samples no longer match the original file, so they must be
	// embedded if a clip later saves this buffer.
	return std::make_shared<const SampleBuffer>(std::move(output), static_cast<int>(rate));
}

} // namespace lmms
