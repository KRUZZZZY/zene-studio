/*
 * SfzSimdGainAVXAlignmentTest.cpp - the AVX gain helper checks the gain array's alignment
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the Free
 * Software Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston,
 * MA 02110-1301 USA.
 */

// gainAVX seeds its scalar prologue from unaligned<ByteAlignment>(input, output) and then runs
// _mm256_load_ps(gain) in the vector loop, so every array the aligned loop loads - gain, input
// and output - has to be part of that check. With aligned input and output and a gain array one
// float past a 32-byte boundary, the old check let the loop load a misaligned __m256.
//
// An optimiser is free to fold that aligned load into an arithmetic operand, which accepts a
// misaligned address and hides the fault, so this target compiles HelpersAVX.cpp from its own
// source with -fsanitize=alignment and -fno-sanitize-recover=alignment: a 32-byte-aligned load
// of a misaligned address aborts the process with the address and type in the diagnostic.

#include "HelpersAVX.h"

#include <array>
#include <cstddef>
#include <cstdio>

namespace
{

bool matchesGainTimesInput(const float* gain, const float* input, float* output, unsigned size)
{
	gainAVX(gain, input, output, size);

	for (unsigned i = 0; i < size; ++i)
	{
		const auto expected = gain[i] * input[i];
		if (output[i] != expected)
		{
			std::fprintf(stderr, "gainAVX mismatch at sample %u: expected %g, got %g\n",
				i, static_cast<double>(expected), static_cast<double>(output[i]));
			return false;
		}
	}

	return true;
}

bool checkAlignedVectorPath()
{
	alignas(32) std::array<float, 40> gain{};
	alignas(32) std::array<float, 40> input{};
	alignas(32) std::array<float, 40> output{};
	for (std::size_t i = 0; i < gain.size(); ++i)
	{
		gain[i] = static_cast<float>(i + 1) * 0.25f;
		input[i] = static_cast<float>(i + 2) * 0.5f;
	}

	// Three aligned AVX blocks followed by one scalar sample: the whole-buffer result is checked,
	// so the vector loop keeps running for callers that do align all three pointers.
	return matchesGainTimesInput(gain.data(), input.data(), output.data(), 25);
}

bool checkUnalignedGainWithAlignedInputAndOutput()
{
	alignas(32) std::array<float, 16> gainStorage{};
	alignas(32) std::array<float, 16> input{};
	alignas(32) std::array<float, 16> output{};
	for (std::size_t i = 0; i < gainStorage.size(); ++i)
	{
		gainStorage[i] = 0.5f;
		input[i] = static_cast<float>(i + 1);
	}

	// One float past a 32-byte boundary, everything else aligned: the aligned loop must not run
	// here. 15 samples leave one whole AVX block (eight samples) inside the buffer, which is what
	// the old guard reached with an unaligned gain pointer.
	const bool matched = matchesGainTimesInput(gainStorage.data() + 1, input.data(), output.data(), 15);
	return matched && output[15] == 0.0f;
}

bool checkUnalignedGainOnTheScalarPath()
{
	alignas(32) std::array<float, 9> gainStorage{};
	alignas(32) std::array<float, 9> input{};
	alignas(32) std::array<float, 9> output{};
	for (std::size_t i = 0; i < gainStorage.size(); ++i)
	{
		gainStorage[i] = 0.25f;
		input[i] = static_cast<float>(i + 1) * 4.0f;
	}

	// Shorter than one AVX block: the guard's scalar prologue covers every sample.
	const bool matched = matchesGainTimesInput(gainStorage.data() + 1, input.data(), output.data(), 5);
	const float firstWritten = output[0];

	// A zero-length range writes nothing, whatever the pointer alignment.
	gainAVX(gainStorage.data() + 1, input.data(), output.data(), 0);
	return matched && output[0] == firstWritten && output[5] == 0.0f;
}

bool checkUnalignedGainWithMatchingInputOffset()
{
	alignas(32) std::array<float, 33> gainStorage{};
	alignas(32) std::array<float, 33> inputStorage{};
	alignas(32) std::array<float, 33> outputStorage{};
	for (std::size_t i = 0; i < gainStorage.size(); ++i)
	{
		gainStorage[i] = 0.5f;
		inputStorage[i] = static_cast<float>(i + 1);
	}

	// gain, input and output share the same four-byte offset: the prologue has to advance all
	// three pointers together, which leaves 32 samples for the aligned loop and the scalar tail.
	const bool matched = matchesGainTimesInput(
		gainStorage.data() + 1, inputStorage.data() + 1, outputStorage.data() + 1, 30);
	return matched && outputStorage[0] == 0.0f && outputStorage[31] == 0.0f;
}

} // namespace

int main()
{
	__builtin_cpu_init();
	if (!__builtin_cpu_supports("avx"))
	{
		return 77;
	}

	if (!checkAlignedVectorPath())
	{
		return 1;
	}

	if (!checkUnalignedGainWithAlignedInputAndOutput())
	{
		return 1;
	}

	if (!checkUnalignedGainOnTheScalarPath())
	{
		return 1;
	}

	if (!checkUnalignedGainWithMatchingInputOffset())
	{
		return 1;
	}

	return 0;
}
