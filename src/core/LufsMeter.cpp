/*
 * LufsMeter.cpp - ITU-R BS.1770-4 / EBU R128 loudness and true-peak measurement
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

#include "LufsMeter.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>

namespace lmms
{

namespace
{

//! pi, so this file does not depend on a platform's M_PI macro.
constexpr double Pi = 3.14159265358979323846;

#ifdef LMMS_TESTING
//! Histogram scans performed since the process started (test seam only).
std::atomic<std::uint64_t> histogramScansForTesting{0};
#define LMMS_COUNT_HISTOGRAM_SCAN() histogramScansForTesting.fetch_add(1, std::memory_order_relaxed)
#else
#define LMMS_COUNT_HISTOGRAM_SCAN() ((void)0)
#endif

//! Recommendation ITU-R BS.1770-4, Annex 2 ("Guidelines for accurate
//! measurement of true-peak level"): the published order-48, 4-phase FIR
//! interpolation filter, 12 taps per phase, values exactly as printed there.
//! Its per-phase DC gains are 1.0016 (phases 0 and 3) and 0.9730 (phases 1 and
//! 2), i.e. the recommendation's example filter carries ~0.02 dB of passband
//! ripple - the true-peak readings below are within the 0.2 dB the EBU
//! tolerance allows.
constexpr double TruePeakCoefficients[12][4] = {
	{ 0.0017089843750, -0.0291748046875, -0.0189208984375, -0.0083007812500 },
	{ 0.0109863281250, 0.0292968750000, 0.0330810546875, 0.0148925781250 },
	{ -0.0196533203125, -0.0517578125000, -0.0582275390625, -0.0266113281250 },
	{ 0.0332031250000, 0.0891113281250, 0.1015625000000, 0.0476074218750 },
	{ -0.0594482421875, -0.1665039062500, -0.2003173828125, -0.1022949218750 },
	{ 0.1373291015625, 0.4650878906250, 0.7797851562500, 0.9721679687500 },
	{ 0.9721679687500, 0.7797851562500, 0.4650878906250, 0.1373291015625 },
	{ -0.1022949218750, -0.2003173828125, -0.1665039062500, -0.0594482421875 },
	{ 0.0476074218750, 0.1015625000000, 0.0891113281250, 0.0332031250000 },
	{ -0.0266113281250, -0.0582275390625, -0.0517578125000, -0.0196533203125 },
	{ 0.0148925781250, 0.0330810546875, 0.0292968750000, 0.0109863281250 },
	{ -0.0083007812500, -0.0189208984375, -0.0291748046875, 0.0017089843750 },
};

//! BS.1770-4 Annex 1: the equivalent analogue prototypes of the two published
//! 48 kHz coefficient rows. The recommendation prints those rows for 48 kHz only
//! and asks implementations at other rates to reproduce the same frequency
//! response; the unit test asserts that the bilinear transform of these
//! parameters reproduces the printed rows at 48 kHz (to 1e-16).
//! Stage 1: high-shelf pre-filter.
constexpr double PreFilterFrequencyHz = 1681.974450955533;
constexpr double PreFilterGainDb = 3.999843853973347;
constexpr double PreFilterQ = 0.7071752369554196;
//! Stage 2: RLB high-pass.
constexpr double RlbFrequencyHz = 38.13547087602444;
constexpr double RlbQ = 0.5003270373238773;
//! The exponent of the Vb term in the pre-filter design, as the reference
//! implementations of the recommendation use it.
constexpr double PreFilterVbExponent = 0.4996667741545416;

//! Bin 0 of the gating histogram collects everything at or below the absolute
//! gate; it is never counted by the gated means.
constexpr int BelowGateBin = 0;

} // namespace

LufsMeter::LufsMeter(sample_rate_t sampleRate, ch_cnt_t channelCount)
{
	setChannelCount(channelCount);
	setSampleRate(sampleRate);
}

void LufsMeter::setChannelCount(ch_cnt_t channelCount)
{
	m_channelCount = static_cast<ch_cnt_t>(std::clamp<int>(channelCount, 1, MaxChannels));
}

void LufsMeter::setSampleRate(sample_rate_t sampleRate)
{
	m_sampleRate = sampleRate;
	// 100 ms sub-blocks; a sample rate below 10 Hz would give 0 frames.
	m_subBlockFrames = std::max<int>(static_cast<int>(sampleRate) / SubBlocksPerSecond, 1);
	m_framesInSubBlock = 0;
	kWeightingCoefficients(sampleRate, m_preFilter, m_rlbHighPass);
}

void LufsMeter::reset()
{
	m_filterState = {};
	m_truePeak = {};
	m_pendingSum = {};
	m_ring = {};
	m_ringWrite = 0;
	m_subBlocksClosed = 0;
	m_framesInSubBlock = 0;
	m_gating = {};
	m_shortTerm = {};
}

void LufsMeter::kWeightingCoefficients(sample_rate_t sampleRate, Biquad& preFilter, Biquad& rlbHighPass)
{
	const double fs = std::max<double>(sampleRate, 1.0);

	// Stage 1: high-shelf pre-filter. The Annex 1 prototype is the analogue
	// shelf whose bilinear transform at 48 kHz reproduces the published table
	// [1.53512485958697, -2.69169618940638, 1.19839281085285] /
	// [1, -1.69065929318241, 0.73248077421585] (asserted by LufsMeterTest).
	const double shelfK = std::tan(Pi * PreFilterFrequencyHz / fs);
	const double vh = std::pow(10.0, PreFilterGainDb / 20.0);
	const double vb = std::pow(vh, PreFilterVbExponent);
	const double shelfA0 = 1.0 + shelfK / PreFilterQ + shelfK * shelfK;
	preFilter.b0 = (vh + vb * shelfK / PreFilterQ + shelfK * shelfK) / shelfA0;
	preFilter.b1 = 2.0 * (shelfK * shelfK - vh) / shelfA0;
	preFilter.b2 = (vh - vb * shelfK / PreFilterQ + shelfK * shelfK) / shelfA0;
	preFilter.a1 = 2.0 * (shelfK * shelfK - 1.0) / shelfA0;
	preFilter.a2 = (1.0 - shelfK / PreFilterQ + shelfK * shelfK) / shelfA0;

	// Stage 2: RLB high-pass. At 48 kHz this reproduces the published table
	// [1, -2, 1] / [1, -1.99004745483398, 0.99007225036621].
	const double highPassK = std::tan(Pi * RlbFrequencyHz / fs);
	const double highPassA0 = 1.0 + highPassK / RlbQ + highPassK * highPassK;
	rlbHighPass.b0 = 1.0;
	rlbHighPass.b1 = -2.0;
	rlbHighPass.b2 = 1.0;
	rlbHighPass.a1 = 2.0 * (highPassK * highPassK - 1.0) / highPassA0;
	rlbHighPass.a2 = (1.0 - highPassK / RlbQ + highPassK * highPassK) / highPassA0;
}

void LufsMeter::processBlock(const SampleFrame* frames, f_cnt_t frameCount)
{
	// SampleFrame is stereo, so this entry point only serves mono and stereo
	// meters; a 5.1 meter has to be fed through processPlanar().
	if (frames == nullptr || m_channelCount > 2) { return; }

	for (f_cnt_t frame = 0; frame < frameCount; ++frame)
	{
		const sample_t* data = frames[frame].data();
		accumulateSample(0, data[0]);
		if (m_channelCount > 1) { accumulateSample(1, data[1]); }
		endOfFrame();
	}
}

void LufsMeter::processPlanar(const sample_t* const* channels, ch_cnt_t channelCount, f_cnt_t frameCount)
{
	if (channels == nullptr || channelCount != m_channelCount) { return; }
	for (ch_cnt_t channel = 0; channel < channelCount; ++channel)
	{
		if (channels[channel] == nullptr) { return; }
	}

	for (f_cnt_t frame = 0; frame < frameCount; ++frame)
	{
		for (ch_cnt_t channel = 0; channel < channelCount; ++channel)
		{
			accumulateSample(channel, channels[channel][frame]);
		}
		endOfFrame();
	}
}

void LufsMeter::accumulateSample(ch_cnt_t channel, sample_t sample)
{
	// A non-finite sample (a misbehaving plug-in) would poison the filter state
	// and the pending energy for good, and +inf would reach binIndex()'s int
	// conversion; it is measured as silence instead.
	const sample_t value = std::isfinite(sample) ? sample : 0.0f;
	FilterState& state = m_filterState[channel];
	const double x = static_cast<double>(value);

	// Stage 1 (Direct Form I), then stage 2. Double precision state: the
	// published coefficients carry 15 significant digits.
	const double stage1 = m_preFilter.b0 * x + m_preFilter.b1 * state.preX1 + m_preFilter.b2 * state.preX2
		- m_preFilter.a1 * state.preY1 - m_preFilter.a2 * state.preY2;
	state.preX2 = state.preX1;
	state.preX1 = x;
	state.preY2 = state.preY1;
	state.preY1 = stage1;

	const double weighted = m_rlbHighPass.b0 * stage1 + m_rlbHighPass.b1 * state.rlbX1 + m_rlbHighPass.b2 * state.rlbX2
		- m_rlbHighPass.a1 * state.rlbY1 - m_rlbHighPass.a2 * state.rlbY2;
	state.rlbX2 = state.rlbX1;
	state.rlbX1 = stage1;
	state.rlbY2 = state.rlbY1;
	state.rlbY1 = weighted;

	m_pendingSum[channel] += weighted * weighted;
	updateTruePeak(channel, value);
}

void LufsMeter::endOfFrame()
{
	if (++m_framesInSubBlock < m_subBlockFrames) { return; }
	closeSubBlock();
	m_framesInSubBlock = 0;
}

void LufsMeter::closeSubBlock()
{
	for (ch_cnt_t channel = 0; channel < m_channelCount; ++channel)
	{
		m_ring[m_ringWrite * MaxChannels + channel] = m_pendingSum[channel];
		m_pendingSum[channel] = 0.0;
	}
	m_ringWrite = (m_ringWrite + 1) % ShortTermSubBlocks;
	m_subBlocksClosed = std::min(m_subBlocksClosed + 1, ShortTermSubBlocks);
	addGatingBlock();
}

void LufsMeter::addGatingBlock()
{
	const double meanSquare = windowMeanSquare(MomentarySubBlocks);
	if (meanSquare < 0.0) { return; }

	const int index = binIndex(loudnessFromEnergy(meanSquare));
	m_gating[index].energy += meanSquare;
	++m_gating[index].count;

	// The short-term window is the one EBU Tech 3342 measures the loudness range
	// over, so it is binned here too - at the same 10 Hz block rate, so the two
	// histograms stay one pass over the audio. windowMeanSquare() answers
	// negative until the window is full, and loudnessRangeLu() needs a filled
	// window to mean anything.
	const double shortTermSquare = windowMeanSquare(ShortTermSubBlocks);
	if (shortTermSquare >= 0.0)
	{
		const int shortIndex = binIndex(loudnessFromEnergy(shortTermSquare));
		m_shortTerm[shortIndex].energy += shortTermSquare;
		++m_shortTerm[shortIndex].count;
	}
}

double LufsMeter::windowMeanSquare(int blocks) const
{
	if (m_subBlocksClosed < blocks) { return -1.0; }

	double total = 0.0;
	for (int back = 0; back < blocks; ++back)
	{
		const int slot = (m_ringWrite - 1 - back + 2 * ShortTermSubBlocks) % ShortTermSubBlocks;
		for (ch_cnt_t channel = 0; channel < m_channelCount; ++channel)
		{
			total += channelWeight(channel, m_channelCount) * m_ring[slot * MaxChannels + channel];
		}
	}
	return total / (static_cast<double>(blocks) * static_cast<double>(m_subBlockFrames));
}

float LufsMeter::windowLoudness(int blocks) const
{
	const double meanSquare = windowMeanSquare(blocks);
	return meanSquare < 0.0 ? MinusInfinity : loudnessFromEnergy(meanSquare);
}

float LufsMeter::loudnessFromEnergy(double energy)
{
	// NaN and the all-zero (digital silence) case both land on the sentinel.
	if (!(energy > 0.0)) { return MinusInfinity; }
	return static_cast<float>(LoudnessOffset + 10.0 * std::log10(energy));
}

double LufsMeter::channelWeight(int channel, int channelCount)
{
	// Annex 1 Table 3, for the layouts the recommendation defines: L, R and C
	// are weighted 1.0 and the surrounds 1.41; the LFE channel of a 5.1 layout
	// is not part of the measurement at all. Any other channel count is
	// measured with every channel at 1.0 (mono and stereo are exact).
	if (channelCount != 6) { return 1.0; }
	if (channel == 3) { return 0.0; }
	return channel >= 4 ? SurroundWeight : 1.0;
}

int LufsMeter::binIndex(float lufs) const
{
	// The absolute gate is applied exactly here; what is left is quantised into
	// bins of BinWidthLu. Bin 0 holds everything at or below the gate (and -inf).
	if (!(lufs > AbsoluteGateLufs)) { return BelowGateBin; }
	if (lufs >= OverflowBinMinimumLu)
	{
		if (lufs >= OverflowBinLimitLu) { return LastBinIndex; }
		const int offset = static_cast<int>((lufs - OverflowBinMinimumLu) / OverflowBinWidthLu);
		return OverflowBinIndex + offset;
	}
	const int index = 1 + static_cast<int>((lufs - AbsoluteGateLufs) / BinWidthLu);
	return std::min(index, BinCount - 1);
}

float LufsMeter::binLoudness(int index) const
{
	if (index >= OverflowBinIndex)
	{
		return OverflowBinMinimumLu +
			(static_cast<float>(index - OverflowBinIndex) + 0.5f) * OverflowBinWidthLu;
	}
	// Bin 0 is not on the scale; every other bin stands for the blocks whose
	// loudness is within half a bin of its centre.
	return AbsoluteGateLufs + (static_cast<float>(index) - 0.5f) * BinWidthLu;
}

float LufsMeter::gatedLoudness() const
{
	// Absolute gate: every bin above bin 0 (binIndex() already applied the
	// gate exactly when the block was added).
	LMMS_COUNT_HISTOGRAM_SCAN();
	double energy = 0.0;
	std::uint64_t count = 0;
	for (int index = 1; index <= LastBinIndex; ++index)
	{
		energy += m_gating[index].energy;
		count += m_gating[index].count;
	}
	if (count == 0) { return MinusInfinity; }

	// Relative gate: 10 LU below the ungated mean of the surviving blocks.
	const float threshold = loudnessFromEnergy(energy / static_cast<double>(count)) + RelativeGateLu;
	double gatedEnergy = 0.0;
	std::uint64_t gatedCount = 0;
	for (int index = 1; index <= LastBinIndex; ++index)
	{
		const GatingBin& bin = m_gating[index];
		if (bin.count == 0 || binLoudness(index) <= threshold) { continue; }
		gatedEnergy += bin.energy;
		gatedCount += bin.count;
	}
	if (gatedCount == 0) { return MinusInfinity; }
	return loudnessFromEnergy(gatedEnergy / static_cast<double>(gatedCount));
}

float LufsMeter::integratedLufs() const
{
	return gatedLoudness();
}

float LufsMeter::momentaryLufs() const
{
	return windowLoudness(MomentarySubBlocks);
}

float LufsMeter::shortTermLufs() const
{
	return windowLoudness(ShortTermSubBlocks);
}

float LufsMeter::truePeakDbtp() const
{
	double peak = 0.0;
	for (ch_cnt_t channel = 0; channel < m_channelCount; ++channel)
	{
		peak = std::max(peak, std::max(m_truePeak[channel].peak, m_truePeak[channel].flushedPeak));
	}
	return peak > 0.0 ? static_cast<float>(20.0 * std::log10(peak)) : MinusInfinity;
}

float LufsMeter::loudnessRangeLu() const
{
	// EBU Tech 3342, in two stages: the relative gate over the short-term
	// distribution, then the 10th..95th percentile spread of what survives it.
	float threshold = 0.0f;
	if (!shortTermRelativeGate(&threshold)) { return MinusInfinity; }
	return shortTermSpreadAbove(threshold);
}

bool LufsMeter::shortTermRelativeGate(float* threshold) const
{
	// The absolute gate is already applied: binIndex() refuses a value below it,
	// so every binned short-term window is a survivor of it.
	constexpr float ShortTermRelativeGateLu = -20.0f;

	LMMS_COUNT_HISTOGRAM_SCAN();
	double energy = 0.0;
	std::uint64_t count = 0;
	for (int index = 1; index <= LastBinIndex; ++index)
	{
		energy += m_shortTerm[index].energy;
		count += m_shortTerm[index].count;
	}
	if (count == 0) { return false; }

	// The relative gate: 20 LU below the mean of the survivors - the same shape
	// as the integrated gate, a different offset.
	*threshold = loudnessFromEnergy(energy / static_cast<double>(count)) + ShortTermRelativeGateLu;
	return true;
}

float LufsMeter::shortTermSpreadAbove(float threshold) const
{
	std::uint64_t surviving = 0;
	for (int index = 1; index <= LastBinIndex; ++index)
	{
		const GatingBin& bin = m_shortTerm[index];
		if (bin.count > 0 && binLoudness(index) > threshold) { surviving += bin.count; }
	}
	if (surviving == 0) { return MinusInfinity; }

	// Percentiles by COUNT, not by energy: LRA is a spread of LEVELS, so every
	// surviving window weighs the same regardless of how loud it is.
	// Nearest-rank targets, ceil(p * surviving), in integer arithmetic so a
	// mathematically exact multiple (95 of 100) cannot drift up to the next
	// window through floating-point rounding: ceil(10%) is (n + 9) / 10 and
	// ceil(95%) is (19n + 19) / 20. Both ranks are at least 1, so with a
	// single surviving window both percentiles are that window. Flooring
	// instead picks the 9th of 10 windows for the 95th percentile - and,
	// with the old strictly-greater low scan, the 2nd for the 10th.
	const std::uint64_t lowTarget = (surviving + 9) / 10;
	const std::uint64_t highTarget = (19 * surviving + 19) / 20;

	// The high percentile first: the low one must be found at or before it (one
	// scan used to stop at the high bin, so a low bin past it never counted).
	const int high = shortTermBinAtCount(threshold, highTarget, LastBinIndex);
	if (high < 0) { return MinusInfinity; }
	const int low = shortTermBinAtCount(threshold, lowTarget, high);
	if (low < 0) { return MinusInfinity; }
	return binLoudness(high) - binLoudness(low);
}

int LufsMeter::shortTermBinAtCount(float threshold, std::uint64_t target, int lastIndex) const
{
	std::uint64_t seen = 0;
	for (int index = 1; index <= lastIndex; ++index)
	{
		// An empty bin is never a percentile: it holds no window, so the
		// running count cannot reach the (at least 1) target inside it.
		const GatingBin& bin = m_shortTerm[index];
		if (bin.count == 0 || binLoudness(index) <= threshold) { continue; }
		seen += bin.count;
		if (seen >= target) { return index; }
	}
	return -1;
}

float LufsMeter::peakToLoudnessRatioDb() const
{
	const float integrated = integratedLufs();
	const float peak = truePeakDbtp();
	if (integrated == MinusInfinity || peak == MinusInfinity) { return MinusInfinity; }
	return peak - integrated;
}

LufsMeter::Reading LufsMeter::read() const
{
	Reading reading;
	reading.integratedLufs = integratedLufs();
	reading.momentaryLufs = momentaryLufs();
	reading.shortTermLufs = shortTermLufs();
	reading.truePeakDbtp = truePeakDbtp();
	return reading;
}

void LufsMeter::updateTruePeak(ch_cnt_t channel, sample_t value)
{
	static_assert(std::size(TruePeakCoefficients) == TruePeakTaps, "true-peak table is not 12 taps per phase");

	TruePeakState& state = m_truePeak[channel];
	// A real sample after a flush means the stream did not end there: the
	// flushed contribution was computed against assumed silence and no longer
	// applies. The delay line was never polluted by the virtual padding, so
	// discarding it leaves the causal history exactly as fed.
	state.flushedPeak = 0.0;
	state.line[state.writeIndex] = value;
	state.peak = std::max(state.peak, interpolatedPeak(state.line, state.writeIndex, value));
	state.writeIndex = (state.writeIndex + 1) % TruePeakTaps;
}

double LufsMeter::interpolatedPeak(const std::array<float, TruePeakTaps>& line, int writeIndex, sample_t value)
{
	// The un-interpolated sample is part of the maximum, so the meter can never
	// under-read a peak-sample meter.
	double peak = std::fabs(static_cast<double>(value));
	for (int phase = 0; phase < TruePeakPhases; ++phase)
	{
		double interpolated = 0.0;
		for (int tap = 0; tap < TruePeakTaps; ++tap)
		{
			// writeIndex holds x[n]; tap k wants x[n-k].
			interpolated += TruePeakCoefficients[tap][phase]
				* line[(writeIndex + TruePeakTaps - tap) % TruePeakTaps];
		}
		peak = std::max(peak, std::fabs(interpolated));
	}
	return peak;
}

void LufsMeter::flushTruePeak()
{
	// The interpolation phases centred on the last real samples are only
	// reported once samples several taps later have passed through the delay
	// line, so a stream that ends there never reports them. Run the same FIR
	// over TruePeakTaps of zero padding - enough for every real sample to
	// leave the line, after which every phase is exactly zero - on a scratch
	// copy of each channel's line, and keep the largest magnitude seen. The
	// real line and write index are untouched (see updateTruePeak()).
	for (ch_cnt_t channel = 0; channel < m_channelCount; ++channel)
	{
		TruePeakState& state = m_truePeak[channel];
		auto line = state.line;
		int writeIndex = state.writeIndex;
		double flushed = state.flushedPeak;
		for (int step = 0; step < TruePeakTaps; ++step)
		{
			line[writeIndex] = 0.0f;
			flushed = std::max(flushed, interpolatedPeak(line, writeIndex, 0.0f));
			writeIndex = (writeIndex + 1) % TruePeakTaps;
		}
		state.flushedPeak = flushed;
	}
}

#ifdef LMMS_TESTING
std::uint64_t lufsMeterHistogramScansForTesting() noexcept
{
	return histogramScansForTesting.load(std::memory_order_relaxed);
}
#endif

} // namespace lmms
