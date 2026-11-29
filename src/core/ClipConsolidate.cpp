/*
 * ClipConsolidate.cpp - R3.2: render the clips of a sample-track region to one audio file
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

#include "ClipConsolidate.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

#include <sndfile.h>

#include "AudioEngine.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"

namespace lmms
{

namespace
{

constexpr f_cnt_t BlockFrames = 512;

//! The most audio render() will write: 2 GiB of 32-bit float stereo (about 93 minutes at 48 kHz).
//! The mix and the interleaved copy writeWav makes are held at once, so the peak is twice this.
constexpr std::size_t MaxRenderBytes = std::size_t{2} << 30;
constexpr std::size_t MaxRenderFrames = MaxRenderBytes / sizeof(SampleFrame);

//! Adds \a clip's audio into \a mix, which starts at tick \a start. The clip starts where
//! the arrangement starts it (SampleTrack::play): at its start, or later by a positive
//! content offset, from the source frame under that tick to the one under its end.
void mixClip(SampleClip* clip, tick_t start, double framesPerTick, std::vector<SampleFrame>* mix)
{
	// The tick sums are taken in 64 bits: start + offset and start + length can pass the largest
	// tick, which in tick_t wraps to an early one. A part past the largest tick has no tick the
	// mix can hold, so the clip's end is clamped to it.
	const std::int64_t clipStart = clip->startPosition().getTicks();
	const std::int64_t from = std::max(clipStart, clipStart + clip->startTimeOffset().getTicks());
	const std::int64_t to = std::min(clipStart + clip->length().getTicks(),
		std::int64_t{std::numeric_limits<tick_t>::max()});
	// The range can start inside the clip: only the audio from the later of the two is in it, and
	// it is read from the source frame under THAT tick. (Rendering from `from` would place the
	// clip's first frame before the start of the mix.)
	const std::int64_t begin = std::max(from, std::int64_t{start});
	if (begin >= to) { return; }
	const auto beginTick = static_cast<tick_t>(begin);
	const auto endTick = static_cast<tick_t>(to);
	const SampleWindow window{clip->sourceFrameAt(TimePos(beginTick)), clip->sourceFrameAt(TimePos(endTick))};
	if (window.sourceIn >= window.sourceOut) { return; }

	SamplePlayHandle handle(clip, window);
	handle.setIgnoresTrackMute(true);
	// Tick differences in double: a far negative range start must not overflow tick_t.
	const auto at = static_cast<f_cnt_t>(std::llround((static_cast<double>(begin) - start) * framesPerTick));
	const auto span = static_cast<f_cnt_t>(std::llround(static_cast<double>(to - begin) * framesPerTick));
	const f_cnt_t room = static_cast<f_cnt_t>(mix->size()) > at ? static_cast<f_cnt_t>(mix->size()) - at : 0;
	const f_cnt_t length = std::min({span, room, handle.totalFrames()});

	std::vector<SampleFrame> block(BlockFrames);
	for (f_cnt_t done = 0; done < length; done += BlockFrames)
	{
		std::fill(block.begin(), block.end(), SampleFrame(0.0f, 0.0f));
		handle.play(std::span<SampleFrame>(block));
		const f_cnt_t count = std::min(BlockFrames, length - done);
		for (f_cnt_t f = 0; f < count; ++f)
		{
			(*mix)[at + done + f][0] += block[f][0];
			(*mix)[at + done + f][1] += block[f][1];
		}
	}
}

//! Moves the completed file at \a staged over \a path. A file already at \a path is moved
//! aside first and put back when the move fails, so a failed replacement never leaves less at
//! the destination than it found. \a staged is gone either way; false with \a error set.
bool installWav(const QString& path, const QString& staged, QString* error)
{
	QString backup;
	if (QFileInfo::exists(path))
	{
		backup = path + QStringLiteral(".backup.")
			+ QUuid::createUuid().toString(QUuid::WithoutBraces);
		if (!QFile::rename(path, backup))
		{
			QFile::remove(staged);
			*error = QStringLiteral("cannot replace %1: the file already there cannot be moved aside")
				.arg(path);
			return false;
		}
	}
	if (!QFile::rename(staged, path))
	{
		if (!backup.isEmpty()) { QFile::rename(backup, path); }
		QFile::remove(staged);
		*error = QStringLiteral("cannot install %1").arg(path);
		return false;
	}
	if (!backup.isEmpty()) { QFile::remove(backup); }
	return true;
}

bool writeWav(const QString& path, const std::vector<SampleFrame>& mix, int sampleRate, QString* error)
{
	if (!QDir().mkpath(QFileInfo(path).absolutePath()))
	{
		*error = QStringLiteral("cannot create the directory for %1").arg(path);
		return false;
	}
	if (QFileInfo(path).isDir())
	{
		*error = QStringLiteral("cannot write %1: it is a directory").arg(path);
		return false;
	}
	SF_INFO info{};
	info.samplerate = sampleRate;
	info.channels = 2;
	info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
	// Written beside the destination and moved over it only once the close succeeded:
	// sf_open(SFM_WRITE) empties whatever is at the path it is given, so a write that fails
	// must never open the destination itself - that would destroy the file already there.
	const QString staged = path + QStringLiteral(".part.")
		+ QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".wav");
	// Opened by Qt and handed to libsndfile as a descriptor, like every other writer here: a
	// narrow toLocal8Bit() copy for sf_open() is lossy on Windows (the ANSI code page) and can
	// name a different file than the one Qt creates, moves and removes below.
	QFile stagedFile(staged);
	if (!stagedFile.open(QIODevice::WriteOnly))
	{
		*error = QStringLiteral("cannot write %1: %2").arg(path, stagedFile.errorString());
		return false;
	}
	SNDFILE* file = sf_open_fd(stagedFile.handle(), SFM_WRITE, &info, SF_FALSE);
	if (file == nullptr)
	{
		stagedFile.close();
		QFile::remove(staged);
		*error = QStringLiteral("cannot write %1: %2").arg(path, QString::fromLocal8Bit(sf_strerror(nullptr)));
		return false;
	}
	std::vector<float> interleaved(mix.size() * 2);
	for (std::size_t i = 0; i < mix.size(); ++i)
	{
		interleaved[2 * i] = mix[i][0];
		interleaved[2 * i + 1] = mix[i][1];
	}
	const auto frames = static_cast<sf_count_t>(mix.size());
	const bool written = sf_writef_float(file, interleaved.data(), frames) == frames;
	bool closed = sf_close(file) == 0;
	stagedFile.close();
	closed = closed && stagedFile.error() == QFileDevice::NoError;
	if (!written || !closed)
	{
		QFile::remove(staged);
		*error = QStringLiteral("writing %1 failed").arg(path);
		return false;
	}
	return installWav(path, staged, error);
}

} // namespace

ClipConsolidate::Result ClipConsolidate::render(const std::vector<SampleClip*>& clips, tick_t start,
	tick_t end, const QString& outPath)
{
	Result result;
	if (end <= start)
	{
		result.error = QStringLiteral("an empty range has nothing to consolidate");
		return result;
	}
	result.sampleRate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	const double framesPerTick = Engine::framesPerTick(result.sampleRate);
	const double ticks = static_cast<double>(end) - start;  // end - start in tick_t overflows for a far negative start
	// Refused before the mix is allocated: a slow tempo or a wide range makes terabytes of frames.
	const long long frames = std::llround(ticks * framesPerTick);
	if (frames > static_cast<long long>(MaxRenderFrames))
	{
		result.error = QStringLiteral("a range of %1 frames is over the %2-frame limit (2 GiB of audio); "
			"consolidate a shorter range").arg(frames).arg(static_cast<qint64>(MaxRenderFrames));
		return result;
	}
	std::vector<SampleFrame> mix(static_cast<std::size_t>(frames), SampleFrame(0.0f, 0.0f));
	for (SampleClip* clip : clips) { mixClip(clip, start, framesPerTick, &mix); }
	if (!writeWav(outPath, mix, result.sampleRate, &result.error)) { return result; }
	result.ok = true;
	result.path = outPath;
	result.frames = static_cast<qint64>(mix.size());
	return result;
}

} // namespace lmms
