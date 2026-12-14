/*
 * AudioResampler.h
 *
 * Copyright (c) 2025 saker <sakertooth@gmail.com>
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

#ifndef LMMS_AUDIO_RESAMPLER_H
#define LMMS_AUDIO_RESAMPLER_H

#include <memory>
#include <cstdint>
#include <cstddef>
#include "AudioBufferView.h"
#include "SrcQuality.h"
#include "lmms_export.h"

namespace lmms {

/**
 * @class AudioResampler
 * @brief A utility class for resampling interleaved audio buffers using various resampling algorithms.
 *
 * This class provides support for zero-order hold, linear, and several levels of sinc-based resampling.
 */
class LMMS_EXPORT AudioResampler
{
public:
	//! A playback voice takes a state prebuilt on the control thread.
	struct RealtimeVoiceTag {};
	/**
	 * @enum Mode
	 * @brief Defines the resampling method to use.
	 */
	enum class Mode
	{
		ZOH,		 //!< Zero Order Hold (nearest-neighbor) interpolation.
		Linear,		 //!< Linear interpolation.
		SincFastest, //!< Fastest sinc-based resampling.
		SincMedium,	 //!< Medium quality sinc-based resampling.
		SincBest	 //!< Highest quality sinc-based resampling.
	};

	/**
	 * @struct Result
	 * @brief Result of a resampling operation.
	 */
	struct Result
	{
		f_cnt_t inputFramesUsed;	   //!< The number of input frames used during processing.
		f_cnt_t outputFramesGenerated; //!< The number of output frames generated during processing.
	};

	/**
	 * @brief Constructs an `AudioResampler` instance.
	 * @param mode The resampling mode to use.
	 * @param channels Number of audio channels. Defaults to `2` (stereo).
	 */
	AudioResampler(Mode mode, ch_cnt_t channels = 2);
	AudioResampler(RealtimeVoiceTag, ch_cnt_t channels = 2);
	~AudioResampler();
	AudioResampler(AudioResampler&& other) noexcept;
	auto operator=(AudioResampler&& other) noexcept -> AudioResampler&;

	/**
	 * @brief Process a block of interleaved audio input from `input` and resample it into `output`.
	 *
	 * @param input The interleaved audio input.
	 * @param output The interleaved audio output.
	 *
	 * @throws `std::invalid_argument` if a channel mismatch has been detected.
	 * @throws `std::runtime_error` if the resampling process has failed.
	 *
	 * @remark This utility class does not cache the input and output buffers, making it stateless. In other words,
	 * `input` is directly resampled into the `output`.
	 *
	 * @returns the result of the resampling process. See @ref Result for more details.
	 */
	[[nodiscard]] auto process(InterleavedBufferView<const float> input, InterleavedBufferView<float> output) -> Result;

	/**
	 * @brief Resets the internal resampler state.
	 * Useful when working with unreleated pieces of audio.
	 */
	void reset();

	/**
	 * @brief Sets the resampling ratio to `ratio`.
	 * @param ratio Output sample rate divided by input sample rate.
	 *
	 * @remark **THE RATIO CONVENTION - measured, not assumed.** `ratio` is
	 * output/input, and libsamplerate's `SRC_DATA::src_ratio` (which this class
	 * hands it in `process()`) is the SAME convention: `src_ratio = 2.0` consumes
	 * 4096 input frames and generates 8192 output frames, i.e. two output frames
	 * per input frame. That is asserted, on the library actually linked, by
	 * `tests/src/core/AudioResamplerRatioTest.cpp`.
	 *
	 * This is written down because three prose sites in this tree used to claim
	 * the opposite - that the converter is "inverted" and treats the ratio as
	 * input/output - and `docs/WARP.md` §3.1 concluded from that a live defect
	 * on the pre-existing mismatch-rate path that does not exist. Inverting
	 * `process()` to "fix" the phantom inversion would have made every 48 kHz
	 * source in a 44.1 kHz project play ~8.8 % fast and sharp. The convention is
	 * therefore pinned by a test, in one file, at the one place the two
	 * libraries meet.
	 */
	void setRatio(double ratio) { m_ratio = ratio; }

	/**
	 * @brief Sets the ratio and makes the next `process()` use it from its first frame.
	 *
	 * `setRatio()` lets libsamplerate glide from the previous ratio to the new one
	 * across the next block; this (`src_set_ratio`) makes the change a step - what a
	 * warp marker is (cluster new-p8-212). No allocation, no lock.
	 *
	 * @throws `std::runtime_error` if libsamplerate refuses the ratio, as `process()` does.
	 */
	void setRatioNow(double ratio);

	/**
	 * @brief Sets the resampling ratio to `output / input`.
	 * @param input Input sample rate.
	 * @param output Output sample rate.
	 */
	void setRatio(sample_rate_t input, sample_rate_t output) { m_ratio = static_cast<double>(output) / input; }

	//! @returns the resampling ratio.
	auto ratio() const -> double { return m_ratio; }

	//! @returns the number of channels expected by the resampler.
	auto channels() const -> ch_cnt_t { return m_channels; }

	//! @returns the interpolation mode used by this resampler.
	auto mode() const -> Mode;

	/*! Switches the converter, re-creating the libsamplerate state.
	 *
	 *  This allocates (`src_new`) and drops the converter's filter history, so it
	 *  must not be called from the audio play path. Playback states are built
	 *  with their converter off that path, and retained states are reconfigured
	 *  at a control-thread boundary.
	 *
	 *  @throws std::runtime_error when libsamplerate cannot create the state.
	 */
	void setMode(Mode mode);

	//! Exception-safe form used when a larger set of playback states is switched.
	//! A failed allocation leaves this resampler unchanged.
	auto trySetMode(Mode mode) noexcept -> bool;

	//! Prepare/adopt/discard let a set of states switch atomically. Preparing may
	//! allocate and fail; adopting is a pointer swap and cannot fail.
	auto prepareMode(Mode mode) noexcept -> bool;
	void adoptPreparedMode() noexcept;
	void discardPreparedMode() noexcept;
	auto hasPreparedMode() const noexcept -> bool;

#ifdef LMMS_TESTING
	//! Deterministically fail the next converter allocations in tests.
	static void forceConverterAllocationFailuresForTest(int failuresToInject,
		int allocationsToSkip = 0) noexcept;
	//! Count converter states created while RealtimeScope is active.
	static auto realtimeConverterAllocationsForTest() noexcept -> std::uint64_t;
	static void resetRealtimeConverterAllocationsForTest() noexcept;
	//! Count converter states dropped while RealtimeScope is active.
	static auto realtimeConverterDeletionsForTest() noexcept -> std::uint64_t;
	static void resetRealtimeConverterDeletionsForTest() noexcept;
	static auto realtimeVoiceConverterCapacityForTest() noexcept -> std::size_t;
	static auto freeRealtimeVoiceConvertersForTest() noexcept -> std::size_t;
#endif

	//! The converter \p quality selects. `Linear` is `Mode::Linear`, the
	//! converter this engine has always used.
	static Mode modeForSrcQuality(SrcQuality quality) noexcept;
	//! The mode selected for playback states built now, away from Sample::play.
	static Mode modeForCurrentSrcQuality() noexcept;
	//! Engine lifecycle and mode-transaction hooks for prebuilt realtime voices.
	static auto initializeRealtimeVoiceConverterPool(Mode mode, std::size_t capacity) noexcept -> bool;
	static auto ensureRealtimeVoiceConverterPoolCapacity(std::size_t capacity) noexcept -> bool;
	static auto prepareRealtimeVoiceConverterPool(Mode mode) noexcept -> bool;
	static void adoptRealtimeVoiceConverterPool() noexcept;
	static void discardRealtimeVoiceConverterPool() noexcept;

private:
	struct LMMS_EXPORT StateDeleter { void operator()(void* state); };
	auto currentState() const noexcept -> void*;
	std::unique_ptr<void, StateDeleter> m_state;
	std::unique_ptr<void, StateDeleter> m_preparedState;
	void* m_poolSlot = nullptr;
	Mode m_mode;
	Mode m_preparedMode = Mode::Linear;
	bool m_hasPrepared = false;
	ch_cnt_t m_channels = 0;
	double m_ratio = 1.0;
	int m_error = 0;
};

} // namespace lmms

#endif // LMMS_AUDIO_RESAMPLER_H
