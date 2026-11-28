/*
 * WaveformPeaks.h - ranged waveform peaks and sample reads (Q050-523, Rune E7)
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

/*! The pure half of the waveform lane (sample.peaks / sample.read): where frames come from, how a
 *  frame range is cut into buckets, the min/max pyramid that answers a wide range without scanning
 *  it, and the little-endian float32 wire layout. No control-surface or Qt-object state lives here,
 *  so every part is unit-tested on synthetic data (WaveformPeaksTest).
 *
 *  Coordinates are SOURCE frames: frames of the decoded sample at its own rate (a clip's
 *  SampleBuffer, or the file libsndfile decodes), never timeline ticks. Every frame is read as a
 *  left/right pair, the engine's SampleFrame model: a mono file is dual-mono (left == right), and a
 *  file of more than two channels contributes its first two - SampleDecoder's own rule, so a file
 *  read by path and the same file loaded into a clip give the same frames. */

#ifndef LMMS_WAVEFORM_PEAKS_H
#define LMMS_WAVEFORM_PEAKS_H

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QString>

#include "lmms_export.h"

namespace lmms
{

class SampleBuffer;

namespace waveform
{

//! Most buckets one request answers. 8192 is wider than any screen draws one bucket a pixel at (an 8K
//! display is 7680), and its largest answer - 8192 buckets x 2 channels x 8 bytes = 128 KiB, 171 KiB as
//! base64 - stays far below the server's 8 MiB reply cap in every encoding.
constexpr int MaxBuckets = 8192;
//! Widest range answered by scanning its frames directly, without a pyramid: 2^19 frames (11.9 s at
//! 44.1 kHz) is about a millisecond of memory scan, so a zoomed-in view never waits for a pyramid build.
constexpr std::int64_t DirectScanFrames = std::int64_t{1} << 19;
//! Frames one entry of each pyramid level covers, finest first; each level is 16x the one below.
constexpr std::array<std::int64_t, 3> LevelFrames = {256, 4096, 65536};
//! The series a pyramid keeps per entry: left, right and the mix (L+R)/2. The mix needs its own:
//! the extremes of a sum are not derivable from the extremes of its parts.
constexpr int Series = 3;
constexpr int LeftSeries = 0;
constexpr int RightSeries = 1;
constexpr int MixSeries = 2;

//! One channel's lowest and highest sample over some frames; empty until a sample is added.
struct MinMax
{
	float min = std::numeric_limits<float>::infinity();
	float max = -std::numeric_limits<float>::infinity();

	void add(float value)
	{
		min = value < min ? value : min;
		max = value > max ? value : max;
	}
	void merge(const MinMax& other)
	{
		min = other.min < min ? other.min : min;
		max = other.max > max ? other.max : max;
	}
	bool empty() const { return min > max; }
	bool operator==(const MinMax& other) const { return min == other.min && max == other.max; }
};

//! The three series' extremes over some frames: 24 bytes, the pyramid's entry.
struct FramePeak
{
	std::array<MinMax, Series> series;

	void addFrame(float left, float right)
	{
		series[LeftSeries].add(left);
		series[RightSeries].add(right);
		series[MixSeries].add((left + right) * 0.5f);
	}
	void merge(const FramePeak& other)
	{
		for (int s = 0; s < Series; ++s) { series[s].merge(other.series[s]); }
	}
	bool operator==(const FramePeak& other) const { return series == other.series; }
};

//! Where frames come from. One instance belongs to one thread at a time.
class LMMS_EXPORT FrameSource
{
public:
	virtual ~FrameSource() = default;
	virtual std::int64_t frames() const = 0;
	//! Frames [start, start + count) as interleaved left/right floats into @a out (2 * count floats).
	//! The caller keeps the range inside [0, frames()). False on a read error (error() says why).
	virtual bool read(std::int64_t start, std::int64_t count, float* out) = 0;
	//! Merges the peak of frames [begin, end) into @a peak. The default reads blocks through read().
	virtual bool scan(std::int64_t begin, std::int64_t end, FramePeak* peak);
	QString error() const { return m_error; }

protected:
	QString m_error;
	std::vector<float> m_scratch;
};

/*! A decoded sample held in memory: a clip's SampleBuffer. The buffer is immutable once made (the
 *  engine hands it around as shared_ptr<const SampleBuffer>, and every destructive edit swaps in a
 *  transformed COPY through SampleClip::setSampleBuffer), and this source holds a reference, so any
 *  thread may read it for as long as the source lives - the audio thread reads the same frames and
 *  nobody writes them. Nothing here touches the audio thread or takes a lock it takes. */
class LMMS_EXPORT BufferSource : public FrameSource
{
public:
	explicit BufferSource(std::shared_ptr<const SampleBuffer> buffer);
	std::int64_t frames() const override;
	bool read(std::int64_t start, std::int64_t count, float* out) override;
	bool scan(std::int64_t begin, std::int64_t end, FramePeak* peak) override;

private:
	std::shared_ptr<const SampleBuffer> m_buffer;
};

//! An audio file read through libsndfile (the decoder browser.peaks uses), opened by the thread that reads it.
class LMMS_EXPORT FileSource : public FrameSource
{
public:
	explicit FileSource(QString path);
	~FileSource() override;
	FileSource(const FileSource&) = delete;
	FileSource& operator=(const FileSource&) = delete;

	//! Opens the file and reads its header. False (error() says why) when libsndfile cannot, or the
	//! header carries no usable length.
	bool open();
	int sampleRate() const { return m_sampleRate; }
	//! The file's own channel count (frames are still read as left/right pairs).
	int channels() const { return m_channels; }
	std::int64_t frames() const override { return m_frames; }
	bool read(std::int64_t start, std::int64_t count, float* out) override;

private:
	QString m_path;
	void* m_file = nullptr;  //!< SNDFILE*, kept out of this header
	int m_sampleRate = 0;
	int m_channels = 0;
	std::int64_t m_frames = 0;
	std::vector<float> m_raw;
};

//! A half-open frame range [start, end).
struct Range
{
	std::int64_t start = 0;
	std::int64_t end = 0;
	std::int64_t length() const { return end > start ? end - start : 0; }
	bool empty() const { return end <= start; }
};

//! [@a start, @a end) clamped into [0, @a frames]; empty when nothing of it is inside.
LMMS_EXPORT Range clampRange(std::int64_t frames, std::int64_t start, std::int64_t end);
//! The buckets a request is answered with: @a requested clamped to [1, MaxBuckets], and never more
//! than the range has frames - a bucket narrower than a frame would be invented data.
LMMS_EXPORT int bucketCount(const Range& range, int requested);
//! The first frame of bucket @a index of @a buckets over @a range (index == buckets gives range.end).
//! Bucket widths differ by at most one frame.
LMMS_EXPORT std::int64_t bucketEdge(const Range& range, int buckets, int index);

//! Every bucket's peak in one sequential pass over the range's frames: the path for a narrow range.
LMMS_EXPORT bool peaksByScan(FrameSource& source, const Range& range, int buckets, std::vector<FramePeak>* out);

/*! A mip-map of min/max per LevelFrames entry for each series. Built once, in one sequential pass,
 *  off the control thread for a long source; immutable afterwards, so it is shared as
 *  shared_ptr<const PeakPyramid>. A 10 minute stereo file at 44.1 kHz (26.5 M frames) costs 2.6 MB. */
class LMMS_EXPORT PeakPyramid
{
public:
	//! Builds from @a source. Stops (false) once @a cancel is true; keeps @a progress at the fraction read.
	bool build(FrameSource& source, const std::atomic<bool>* cancel, std::atomic<double>* progress);
	std::int64_t frames() const { return m_frames; }
	std::size_t bytes() const;
	int levelEntries(int level) const { return static_cast<int>(m_levels[static_cast<std::size_t>(level)].size()); }
	double buildMs() const { return m_buildMs; }
	void setBuildMs(double ms) { m_buildMs = ms; }

	/*! The exact peak of [@a begin, @a end): whole entries of the coarsest level that fits, then finer
	 *  levels toward the edges, and the source's own frames for what is left (under LevelFrames[0] a side).
	 *  It equals a scan of every frame in the range. */
	bool peakOf(FrameSource& source, std::int64_t begin, std::int64_t end, FramePeak* peak) const;
	//! Every bucket of @a buckets over @a range through peakOf().
	bool peaks(FrameSource& source, const Range& range, int buckets, std::vector<FramePeak>* out) const;

private:
	bool collect(FrameSource& source, int level, std::int64_t begin, std::int64_t end, FramePeak* peak) const;

	std::int64_t m_frames = 0;
	double m_buildMs = 0.0;
	std::array<std::vector<FramePeak>, LevelFrames.size()> m_levels;
};

//! Which series a reply carries: "mix" (one channel, (L+R)/2) or "split" (left then right).
enum class Channels
{
	Mix,
	Split
};

//! The flat float sequence of @a peaks in wire order: per bucket, per channel, min then max.
LMMS_EXPORT std::vector<float> flattenPeaks(const std::vector<FramePeak>& peaks, Channels channels);
//! @a values as little-endian IEEE-754 float32, 4 bytes each, in order.
LMMS_EXPORT QByteArray toFloat32LE(const std::vector<float>& values);
//! The inverse of toFloat32LE (a trailing partial value is dropped).
LMMS_EXPORT std::vector<float> fromFloat32LE(const QByteArray& bytes);
//! Interleaved left/right @a frames as the reply's channels: unchanged for split, (L+R)/2 per frame for mix.
LMMS_EXPORT std::vector<float> pcmForChannels(const std::vector<float>& stereo, Channels channels);

} // namespace waveform

} // namespace lmms

#endif // LMMS_WAVEFORM_PEAKS_H
