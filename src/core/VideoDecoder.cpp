/*
 * VideoDecoder.cpp - a video file's frames, sought and scaled through FFmpeg, for the video window and lane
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

#include "VideoDecoder.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QObject>

#include "VideoFfmpeg.h"

#ifdef ZENE_HAVE_FFMPEG
extern "C" {
#include <libswscale/swscale.h>
}
#endif

namespace lmms
{

#ifdef ZENE_HAVE_FFMPEG

namespace
{

constexpr double MaxDecodeAhead = 2.0;  //!< seconds: further ahead than this, a seek is cheaper than decoding forward
constexpr double Epsilon = 1e-4;
//! pixels: the widest a frame is displayed at - beyond any real frame (an 8K picture stretched 2:1 is 15360), and
//! inside what an image of it can hold in memory, so a sample aspect that asks for more is malformed metadata.
constexpr int MaxDisplayWidth = 32768;

VideoProbe probeOf(const video::MediaStream& media)
{
	VideoProbe out;
	AVStream* stream = media.stream();
	out.fps = av_q2d(av_guess_frame_rate(media.format, stream, nullptr));
	out.width = media.codec->width;
	out.height = media.codec->height;
	if (media.format->duration > 0) { out.duration = static_cast<double>(media.format->duration) / AV_TIME_BASE; }
	else if (stream->duration > 0) { out.duration = static_cast<double>(stream->duration) * media.timeBase(); }
	out.hasAudio = av_find_best_stream(media.format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;
	return out;
}

} // namespace

struct VideoDecoder::Impl
{
	video::MediaStream media;
	AVFrame* shown = av_frame_alloc();
	AVFrame* pending = av_frame_alloc();  //!< decoded past the time asked for: the next call's first candidate
	AVPacket* packet = av_packet_alloc();
	SwsContext* scaler = nullptr;
	bool hasShown = false;
	bool hasPending = false;
	bool seekFailed = false;
	double shownAt = -1.0;
	double pendingAt = -1.0;
	double frameLength = 1.0 / 25.0;

	~Impl()
	{
		sws_freeContext(scaler);
		av_frame_free(&shown);
		av_frame_free(&pending);
		av_packet_free(&packet);
	}

	double timeOf(const AVFrame* frame, double fallback) const
	{
		const int64_t ts = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
		return ts == AV_NOPTS_VALUE ? fallback : media.secondsOf(ts);
	}

	void reset()
	{
		hasShown = false;
		hasPending = false;
		shownAt = -1.0;
	}

	//! The time inside the video that @a seconds asks for, clamped into it; false when it asks for no time at all -
	//! not a number, or infinite. A NaN must not reach the clamp: it hands the NaN straight back, every comparison the
	//! decode makes with it is false, so no seek is asked for and advanceTo's "past the time asked for" test never
	//! holds - the decode would run to the end of the file. Where the duration is unknown the request is the only
	//! bound the clamp has, so an infinite one goes the same way.
	bool timeInside(double seconds, double duration, double* at) const
	{
		if (!std::isfinite(seconds)) { return false; }
		const double last = duration > 0.0 ? duration - frameLength / 2 : seconds;  // unknown length: no clamp
		*at = std::clamp(seconds, 0.0, std::max(0.0, last));
		return true;
	}

	//! Seek the stream to @a seconds; false when the demuxer refused it, so the caller must not decode on.
	bool seek(double seconds)
	{
		const bool sought = media.seek(seconds);
		reset();
		seekFailed = !sought;
		return sought;
	}

	//! Whether the frame for @a seconds needs a seek first: nothing shown yet and the ask is past the start, the
	//! ask is behind or far ahead of the shown frame, a seek already failed, or a demux read error stopped the
	//! reading (cluster new-p14-360-port) - a seek that works clears that error, and one that does not is
	//! remembered by seekFailed, so a failed read is never answered with the frame before it.
	bool needsSeek(double at) const
	{
		if (seekFailed || media.readError != 0) { return true; }
		if (!hasShown) { return at > Epsilon; }
		return at < shownAt - Epsilon || at > shownAt + MaxDecodeAhead;
	}

	//! Decode forward until the shown frame is the last one at or before @a seconds (or the stream ends).
	void advanceTo(double seconds)
	{
		for (;;)
		{
			if (!hasPending)
			{
				if (!media.receive(pending, packet)) { return; }
				pendingAt = timeOf(pending, shownAt + frameLength);
				hasPending = true;
			}
			if (hasShown && pendingAt > seconds + Epsilon) { return; }
			std::swap(shown, pending);  // the frame passed over is unreferenced by the next receive
			shownAt = pendingAt;
			hasShown = true;
			hasPending = false;
		}
	}

	//! The shown frame's width on screen: its pixels stretched by their sample aspect. The product is computed in
	//! 64 bits (the ratio reaches INT_MAX, so `width * num` overflows an int) and capped at MaxDisplayWidth.
	int displayWidth() const
	{
		const AVRational aspect = av_guess_sample_aspect_ratio(media.format, media.stream(), shown);
		const int64_t stretched = aspect.num > 0 && aspect.den > 0
			? static_cast<int64_t>(shown->width) * aspect.num / aspect.den : shown->width;
		return static_cast<int>(std::clamp<int64_t>(stretched, 1, MaxDisplayWidth));
	}

	//! The shown frame's size on screen: its pixels stretched by their aspect ratio.
	QSize displaySize()
	{
		return QSize(displayWidth(), std::max(1, shown->height));
	}

	QImage scaled(const QSize& box)
	{
		const QSize size = box.isEmpty() ? displaySize() : displaySize().scaled(box, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
		scaler = sws_getCachedContext(scaler, shown->width, shown->height, static_cast<AVPixelFormat>(shown->format),
			size.width(), size.height(), AV_PIX_FMT_RGB32, SWS_BILINEAR, nullptr, nullptr, nullptr);
		if (scaler == nullptr) { return QImage(); }
		QImage image(size, QImage::Format_RGB32);  // AV_PIX_FMT_RGB32 is the native-endian 0xAARRGGBB QImage stores
		uint8_t* planes[4] = {image.bits(), nullptr, nullptr, nullptr};
		const int strides[4] = {static_cast<int>(image.bytesPerLine()), 0, 0, 0};
		sws_scale(scaler, shown->data, shown->linesize, 0, shown->height, planes, strides);
		return image;
	}
};

bool VideoDecoder::available()
{
	return true;
}

bool VideoDecoder::open(const QString& path, QString* error)
{
	close();
	auto made = std::make_unique<Impl>();
	// Out of memory: the decode never starts.
	if (made->shown == nullptr || made->pending == nullptr || made->packet == nullptr)
	{
		if (error) { *error = QObject::tr("the video cannot be decoded: out of memory"); }
		return false;
	}
	if (!made->media.open(path, AVMEDIA_TYPE_VIDEO, error)) { return false; }
	m_info = probeOf(made->media);
	made->frameLength = m_info.fps > 0.0 ? 1.0 / m_info.fps : made->frameLength;
	m_impl = std::move(made);
	return true;
}

QImage VideoDecoder::frameAt(double seconds, const QSize& box)
{
	if (!isOpen()) { return QImage(); }
	Impl& d = *m_impl;
	double at = 0.0;
	if (!d.timeInside(seconds, m_info.duration, &at)) { return QImage(); }  // no frame answers a request that is no time
	if (d.needsSeek(at) && !d.seek(at)) { return QImage(); }  // the demuxer refused the seek: no frame is the right one
	d.advanceTo(at);
	if (d.media.readError != 0) { return QImage(); }  // reading stopped on an error: the next frame is unknown, not the shown one
	return d.hasShown ? d.scaled(box) : QImage();
}

double VideoDecoder::shownSeconds() const
{
	return isOpen() && m_impl->hasShown ? m_impl->shownAt : -1.0;
}

#else // no FFmpeg: every call fails, and says why

struct VideoDecoder::Impl
{
};

bool VideoDecoder::available()
{
	return false;
}

bool VideoDecoder::open(const QString&, QString* error)
{
	close();
	*error = unavailableReason();
	return false;
}

QImage VideoDecoder::frameAt(double, const QSize&)
{
	return QImage();
}

double VideoDecoder::shownSeconds() const
{
	return -1.0;
}

#endif // ZENE_HAVE_FFMPEG

VideoDecoder::VideoDecoder() = default;

VideoDecoder::~VideoDecoder() = default;

QString VideoDecoder::unavailableReason()
{
	return QObject::tr("video is unavailable: this build has no FFmpeg (configure with ZENE_WANT_FFMPEG and the FFmpeg "
		"development files)");
}

bool VideoDecoder::probe(const QString& path, VideoProbe* out, QString* error)
{
	VideoDecoder decoder;
	if (!decoder.open(path, error)) { return false; }
	*out = decoder.info();
	return true;
}

void VideoDecoder::close()
{
	m_impl.reset();
	m_info = VideoProbe();
}

bool VideoDecoder::isOpen() const
{
	return m_impl != nullptr;
}

const VideoProbe& VideoDecoder::info() const
{
	return m_info;
}

} // namespace lmms
