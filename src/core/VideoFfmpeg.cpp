/*
 * VideoFfmpeg.cpp - one opened stream of a media file through FFmpeg, shared by the video decoder and the audio extractor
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

#include "VideoFfmpeg.h"

#ifdef ZENE_HAVE_FFMPEG

#include <algorithm>
#include <cmath>
#include <limits>

#include <QFile>

namespace lmms::video
{

QString errorText(int code)
{
	char text[AV_ERROR_MAX_STRING_SIZE] = {};
	av_strerror(code, text, sizeof(text));
	return QString::fromUtf8(text);
}

bool MediaStream::open(const QString& path, AVMediaType type, QString* error)
{
	close();
	int code = avformat_open_input(&format, QFile::encodeName(path).constData(), nullptr, nullptr);
	if (code >= 0) { code = avformat_find_stream_info(format, nullptr); }
	const AVCodec* decoder = nullptr;
	if (code >= 0) { code = av_find_best_stream(format, type, -1, -1, &decoder, 0); }
	if (code >= 0)
	{
		index = code;
		codec = avcodec_alloc_context3(decoder);
		code = codec != nullptr ? avcodec_parameters_to_context(codec, stream()->codecpar) : AVERROR(ENOMEM);
	}
	if (code >= 0) { code = avcodec_open2(codec, decoder, nullptr); }
	if (code < 0)
	{
		if (error) { *error = errorText(code); }
		close();
		return false;
	}
	draining = false;
	readError = 0;
	return true;
}

void MediaStream::close()
{
	avcodec_free_context(&codec);
	avformat_close_input(&format);
	index = -1;
	draining = false;
	readError = 0;
}

int64_t MediaStream::startPts() const
{
	const int64_t start = stream()->start_time;
	return start == AV_NOPTS_VALUE ? 0 : start;
}

bool MediaStream::receive(AVFrame* frame, AVPacket* packet)
{
	for (;;)
	{
		const int got = avcodec_receive_frame(codec, frame);
		if (got == 0) { return true; }
		if (got != AVERROR(EAGAIN) || !feed(packet)) { return false; }
	}
}

bool MediaStream::feed(AVPacket* packet)
{
	if (draining || readError != 0) { return false; }
	for (;;)
	{
		const int got = av_read_frame(format, packet);
		if (got < 0 && got != AVERROR_EOF)
		{
			// A read error is not the end of the file: do not flush the decoder as though the
			// stream had ended cleanly, and do not read again until a seek repositions the
			// demuxer (cluster new-p14-360-port). The caller sees receive() fail with
			// readError set, where a clean end fails it with draining set instead.
			readError = got;
			return false;
		}
		if (got < 0) { break; }  // AVERROR_EOF: the file is read to its end
		const bool ours = packet->stream_index == index;
		if (ours) { avcodec_send_packet(codec, packet); }
		av_packet_unref(packet);
		if (ours) { return true; }
	}
	draining = true;
	avcodec_send_packet(codec, nullptr);  // the decoder hands out what it still holds, then reports the end
	return true;
}

bool MediaStream::seek(double seconds)
{
	const double base = timeBase();
	if (!std::isfinite(seconds) || !std::isfinite(base) || base <= 0.0) { return false; }
	const double offsetPts = std::max(0.0, seconds) / base;
	if (!std::isfinite(offsetPts) || offsetPts >= 0x1p63) { return false; }
	const int64_t offset = static_cast<int64_t>(offsetPts);
	const int64_t start = startPts();
	if (start > 0 && offset > std::numeric_limits<int64_t>::max() - start) { return false; }
	const int64_t target = start + offset;
	if (av_seek_frame(format, index, target, AVSEEK_FLAG_BACKWARD) < 0) { return false; }  // the demuxer stayed where it was
	avcodec_flush_buffers(codec);
	draining = false;
	readError = 0;  // the demuxer is repositioned: a read error before the seek no longer stops the reading
	return true;
}

} // namespace lmms::video

#endif // ZENE_HAVE_FFMPEG
