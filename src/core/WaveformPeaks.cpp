/*
 * WaveformPeaks.cpp - ranged waveform peaks and sample reads (Q050-523, Rune E7)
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

#include "WaveformPeaks.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include <QElapsedTimer>
#include <QFile>
#include <QtEndian>

#include <sndfile.h>

#include "SampleBuffer.h"

namespace lmms::waveform
{

namespace
{

//! Frames read per block: a multiple of every level's entry, 512 KiB of floats.
constexpr std::int64_t BlockFrames = 65536;

SNDFILE* sndfileOf(void* file) { return static_cast<SNDFILE*>(file); }

} // namespace

bool FrameSource::scan(std::int64_t begin, std::int64_t end, FramePeak* peak)
{
	for (std::int64_t at = begin; at < end; at += BlockFrames)
	{
		const std::int64_t count = std::min(BlockFrames, end - at);
		m_scratch.resize(static_cast<std::size_t>(count * 2));
		if (!read(at, count, m_scratch.data())) { return false; }
		for (std::int64_t i = 0; i < count; ++i)
		{
			peak->addFrame(m_scratch[static_cast<std::size_t>(2 * i)], m_scratch[static_cast<std::size_t>(2 * i + 1)]);
		}
	}
	return true;
}

BufferSource::BufferSource(std::shared_ptr<const SampleBuffer> buffer) : m_buffer(std::move(buffer)) {}

std::int64_t BufferSource::frames() const
{
	return m_buffer ? static_cast<std::int64_t>(m_buffer->size()) : 0;
}

bool BufferSource::read(std::int64_t start, std::int64_t count, float* out)
{
	const SampleFrame* frames = m_buffer->data() + start;
	for (std::int64_t i = 0; i < count; ++i)
	{
		out[2 * i] = frames[i].left();
		out[2 * i + 1] = frames[i].right();
	}
	return true;
}

bool BufferSource::scan(std::int64_t begin, std::int64_t end, FramePeak* peak)
{
	const SampleFrame* frames = m_buffer->data();
	for (std::int64_t i = begin; i < end; ++i) { peak->addFrame(frames[i].left(), frames[i].right()); }
	return true;
}

FileSource::FileSource(QString path) : m_path(std::move(path)) {}

FileSource::~FileSource()
{
	if (m_file != nullptr) { sf_close(sndfileOf(m_file)); }
}

bool FileSource::open()
{
	SF_INFO info{};
	const QByteArray encoded = QFile::encodeName(m_path);
	SNDFILE* file = sf_open(encoded.constData(), SFM_READ, &info);
	if (file == nullptr)
	{
		m_error = QStringLiteral("libsndfile cannot read %1: %2").arg(m_path, QString::fromUtf8(sf_strerror(nullptr)));
		return false;
	}
	if (info.frames <= 0 || info.channels <= 0 || info.samplerate <= 0)
	{
		// A range is placed against the file's length; a stream whose header names none cannot be mapped.
		m_error = QStringLiteral("%1 carries no usable length in its header").arg(m_path);
		sf_close(file);
		return false;
	}
	m_file = file;
	m_frames = static_cast<std::int64_t>(info.frames);
	m_channels = info.channels;
	m_sampleRate = info.samplerate;
	return true;
}

bool FileSource::read(std::int64_t start, std::int64_t count, float* out)
{
	SNDFILE* file = sndfileOf(m_file);
	if (file == nullptr || sf_seek(file, start, SEEK_SET) != start)
	{
		m_error = QStringLiteral("cannot seek %1 to frame %2").arg(m_path).arg(start);
		return false;
	}
	m_raw.resize(static_cast<std::size_t>(count * m_channels));
	if (sf_readf_float(file, m_raw.data(), count) != count)
	{
		// A short read would leave frames nobody decoded: a refusal, never a quieter waveform.
		m_error = QStringLiteral("%1 decoded fewer frames than its header declares").arg(m_path);
		return false;
	}
	const std::size_t stride = static_cast<std::size_t>(m_channels);
	const std::size_t right = m_channels > 1 ? 1 : 0;  // a mono file is dual-mono, as SampleDecoder makes it
	for (std::int64_t i = 0; i < count; ++i)
	{
		const std::size_t at = static_cast<std::size_t>(i) * stride;
		out[2 * i] = m_raw[at];
		out[2 * i + 1] = m_raw[at + right];
	}
	return true;
}

Range clampRange(std::int64_t frames, std::int64_t start, std::int64_t end)
{
	const std::int64_t first = std::clamp<std::int64_t>(start, 0, std::max<std::int64_t>(frames, 0));
	return {first, std::clamp<std::int64_t>(end, first, std::max<std::int64_t>(frames, 0))};
}

int bucketCount(const Range& range, int requested)
{
	const std::int64_t wanted = std::clamp(requested, 1, MaxBuckets);
	return static_cast<int>(std::min(wanted, range.length()));
}

std::int64_t bucketEdge(const Range& range, int buckets, int index)
{
	// length < 2^40 and index <= 8192, so the product stays far inside 63 bits.
	return range.start + range.length() * index / std::max(buckets, 1);
}

bool peaksByScan(FrameSource& source, const Range& range, int buckets, std::vector<FramePeak>* out)
{
	out->assign(static_cast<std::size_t>(std::max(buckets, 0)), FramePeak());
	std::vector<float> block;
	int bucket = 0;
	std::int64_t next = bucketEdge(range, buckets, 1);
	for (std::int64_t at = range.start; at < range.end; at += BlockFrames)
	{
		const std::int64_t count = std::min(BlockFrames, range.end - at);
		block.resize(static_cast<std::size_t>(count * 2));
		if (!source.read(at, count, block.data())) { return false; }
		for (std::int64_t i = 0; i < count; ++i)
		{
			while (at + i >= next) { next = bucketEdge(range, buckets, ++bucket + 1); }
			(*out)[static_cast<std::size_t>(bucket)].addFrame(block[static_cast<std::size_t>(2 * i)],
				block[static_cast<std::size_t>(2 * i + 1)]);
		}
	}
	return true;
}

std::size_t PeakPyramid::bytes() const
{
	std::size_t total = sizeof(PeakPyramid);
	for (const auto& level : m_levels) { total += level.capacity() * sizeof(FramePeak); }
	return total;
}

bool PeakPyramid::build(FrameSource& source, const std::atomic<bool>* cancel, std::atomic<double>* progress)
{
	QElapsedTimer timer;
	timer.start();
	m_frames = source.frames();
	const std::int64_t base = LevelFrames[0];
	auto& finest = m_levels[0];
	finest.clear();
	finest.reserve(static_cast<std::size_t>((m_frames + base - 1) / base));
	std::vector<float> block;
	for (std::int64_t at = 0; at < m_frames; at += BlockFrames)
	{
		if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) { return false; }
		const std::int64_t count = std::min(BlockFrames, m_frames - at);
		block.resize(static_cast<std::size_t>(count * 2));
		if (!source.read(at, count, block.data())) { return false; }
		for (std::int64_t entry = 0; entry < count; entry += base)
		{
			FramePeak peak;
			for (std::int64_t i = entry; i < std::min(entry + base, count); ++i)
			{
				peak.addFrame(block[static_cast<std::size_t>(2 * i)], block[static_cast<std::size_t>(2 * i + 1)]);
			}
			finest.push_back(peak);
		}
		if (progress != nullptr) { progress->store(static_cast<double>(at + count) / static_cast<double>(m_frames)); }
	}
	for (std::size_t level = 1; level < m_levels.size(); ++level)
	{
		const auto& below = m_levels[level - 1];
		const auto factor = static_cast<std::size_t>(LevelFrames[level] / LevelFrames[level - 1]);
		auto& here = m_levels[level];
		here.assign((below.size() + factor - 1) / factor, FramePeak());
		for (std::size_t i = 0; i < below.size(); ++i) { here[i / factor].merge(below[i]); }
	}
	m_buildMs = static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
	return true;
}

bool PeakPyramid::collect(FrameSource& source, int level, std::int64_t begin, std::int64_t end, FramePeak* peak) const
{
	if (begin >= end) { return true; }
	if (level < 0) { return source.scan(begin, end, peak); }
	const std::int64_t width = LevelFrames[static_cast<std::size_t>(level)];
	const std::int64_t first = (begin + width - 1) / width;
	// The last entry covers fewer frames when the source ends inside it; it is whole whenever the range runs to the end.
	const std::int64_t last = end == m_frames ? (end + width - 1) / width : end / width;
	if (first >= last) { return collect(source, level - 1, begin, end, peak); }
	const auto& entries = m_levels[static_cast<std::size_t>(level)];
	for (std::int64_t i = first; i < last; ++i) { peak->merge(entries[static_cast<std::size_t>(i)]); }
	return collect(source, level - 1, begin, first * width, peak)
		&& collect(source, level - 1, std::min(last * width, m_frames), end, peak);
}

bool PeakPyramid::peakOf(FrameSource& source, std::int64_t begin, std::int64_t end, FramePeak* peak) const
{
	return collect(source, static_cast<int>(m_levels.size()) - 1, begin, end, peak);
}

bool PeakPyramid::peaks(FrameSource& source, const Range& range, int buckets, std::vector<FramePeak>* out) const
{
	out->assign(static_cast<std::size_t>(std::max(buckets, 0)), FramePeak());
	for (int i = 0; i < buckets; ++i)
	{
		if (!peakOf(source, bucketEdge(range, buckets, i), bucketEdge(range, buckets, i + 1), &(*out)[static_cast<std::size_t>(i)]))
		{
			return false;
		}
	}
	return true;
}

std::vector<float> flattenPeaks(const std::vector<FramePeak>& peaks, Channels channels)
{
	std::vector<float> values;
	values.reserve(peaks.size() * (channels == Channels::Mix ? 2 : 4));
	for (const FramePeak& peak : peaks)
	{
		if (channels == Channels::Mix)
		{
			values.push_back(peak.series[MixSeries].min);
			values.push_back(peak.series[MixSeries].max);
			continue;
		}
		for (const int series : {LeftSeries, RightSeries})
		{
			values.push_back(peak.series[static_cast<std::size_t>(series)].min);
			values.push_back(peak.series[static_cast<std::size_t>(series)].max);
		}
	}
	return values;
}

QByteArray toFloat32LE(const std::vector<float>& values)
{
	QByteArray bytes(static_cast<qsizetype>(values.size() * 4), Qt::Uninitialized);
	auto* out = reinterpret_cast<uchar*>(bytes.data());
	for (std::size_t i = 0; i < values.size(); ++i)
	{
		quint32 bits = 0;
		std::memcpy(&bits, &values[i], 4);
		qToLittleEndian<quint32>(bits, out + 4 * i);
	}
	return bytes;
}

std::vector<float> fromFloat32LE(const QByteArray& bytes)
{
	std::vector<float> values(static_cast<std::size_t>(bytes.size() / 4));
	const auto* in = reinterpret_cast<const uchar*>(bytes.constData());
	for (std::size_t i = 0; i < values.size(); ++i)
	{
		const quint32 bits = qFromLittleEndian<quint32>(in + 4 * i);
		std::memcpy(&values[i], &bits, 4);
	}
	return values;
}

std::vector<float> pcmForChannels(const std::vector<float>& stereo, Channels channels)
{
	if (channels == Channels::Split) { return stereo; }
	std::vector<float> mono(stereo.size() / 2);
	for (std::size_t i = 0; i < mono.size(); ++i) { mono[i] = (stereo[2 * i] + stereo[2 * i + 1]) * 0.5f; }
	return mono;
}

} // namespace lmms::waveform
