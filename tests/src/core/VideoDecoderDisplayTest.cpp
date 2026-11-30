/*
 * VideoDecoderDisplayTest.cpp - a frame's display width, stretched by its sample aspect, must not overflow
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

/*! The size a decoded frame is shown at is its own pixels stretched by the stream's sample aspect ratio, and the
 *  decoder multiplies the two as `int`: `width * aspect.num / aspect.den`. FFmpeg's av_guess_sample_aspect_ratio()
 *  reduces the stored ratio against INT_MAX but keeps any positive numerator, and the MP4 `pasp` box carries the
 *  ratio as two 32-bit integers, so a file whose metadata says 20000000:1 makes `160 * 20000000` (3 200 000 000)
 *  wrap: the frame is shown one pixel wide instead of stretched, and the multiplication is undefined behaviour.
 *
 *  The clips here are encoded with libavformat's MP4 muxer, which writes the stream's sample aspect ratio as given
 *  and the demuxer reads it back unchanged, so the ratio that reaches the decoder is known exactly and the case is
 *  deterministic - no timing, no external program, no fixture bytes committed. */

#include <QtTest>

#include <QTemporaryDir>

#include "lmmsconfig.h"

#include "VideoDecoder.h"

#ifdef ZENE_HAVE_FFMPEG

#include <cstring>

#include <QFile>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace
{

constexpr int ClipWidth = 160;
constexpr int ClipHeight = 90;
constexpr int ClipFps = 25;
constexpr int ClipFrames = 2;

/*! The width the decoder shows a frame at when the sample aspect stretches it past what an image can hold: the
 *  clamp the fix adds (VideoDecoder.cpp's MaxDisplayWidth). The frame is 160 wide here, so 20000000:1 asks for
 *  3 200 000 000 pixels of width and only the capped value is a sane answer. */
constexpr int CappedDisplayWidth = 32768;

//! The file an encoder writes, and everything the encoder owns: freed on every return path.
struct ClipEncoder
{
	QByteArray path;
	AVFormatContext* out = nullptr;
	AVCodecContext* codec = nullptr;
	AVStream* stream = nullptr;
	AVFrame* frame = nullptr;

	explicit ClipEncoder(QByteArray name) : path(std::move(name)) {}
	ClipEncoder(const ClipEncoder&) = delete;
	ClipEncoder& operator=(const ClipEncoder&) = delete;
	~ClipEncoder()
	{
		av_frame_free(&frame);
		avcodec_free_context(&codec);
		if (out != nullptr)
		{
			avio_closep(&out->pb);
			avformat_free_context(out);
		}
	}
};

//! A grey YUV420P frame's planes.
void fillGrey(AVFrame* frame)
{
	for (int plane = 0; plane < 3; ++plane)
	{
		const int rows = plane == 0 ? ClipHeight : ClipHeight / 2;
		for (int y = 0; y < rows; ++y) { std::memset(frame->data[plane] + y * frame->linesize[plane], 128, frame->linesize[plane]); }
	}
}

//! One MPEG-4 video stream at the clip's size, carrying @a sar as its sample aspect ratio (a zero ratio: none).
bool openCodec(ClipEncoder& e, AVRational sar)
{
	const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
	e.stream = avformat_new_stream(e.out, nullptr);
	e.codec = codec != nullptr ? avcodec_alloc_context3(codec) : nullptr;
	if (e.stream == nullptr || e.codec == nullptr) { return false; }
	e.codec->width = ClipWidth;
	e.codec->height = ClipHeight;
	e.codec->pix_fmt = AV_PIX_FMT_YUV420P;
	e.codec->time_base = AVRational{1, ClipFps};
	e.codec->framerate = AVRational{ClipFps, 1};
	e.codec->gop_size = 10;
	e.codec->bit_rate = 400000;
	if ((e.out->oformat->flags & AVFMT_GLOBALHEADER) != 0) { e.codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER; }
	if (avcodec_open2(e.codec, codec, nullptr) < 0) { return false; }
	avcodec_parameters_from_context(e.stream->codecpar, e.codec);
	e.stream->time_base = e.codec->time_base;
	if (sar.num > 0 && sar.den > 0)
	{
		// The MP4 muxer writes these as the pasp box; the demuxer hands them to av_guess_sample_aspect_ratio.
		e.stream->sample_aspect_ratio = sar;
		e.stream->codecpar->sample_aspect_ratio = sar;
	}
	return true;
}

//! Send the encoder's frame and write the packets it produces.
bool writeFrame(ClipEncoder& e, int index)
{
	e.frame->pts = index;
	if (avcodec_send_frame(e.codec, e.frame) < 0) { return false; }
	AVPacket* packet = av_packet_alloc();
	if (packet == nullptr) { return false; }
	while (avcodec_receive_packet(e.codec, packet) == 0)
	{
		av_packet_rescale_ts(packet, e.codec->time_base, e.stream->time_base);
		packet->stream_index = e.stream->index;
		const int written = av_interleaved_write_frame(e.out, packet);
		av_packet_unref(packet);
		if (written < 0) { break; }
	}
	av_packet_free(&packet);
	return true;
}

//! Encode the clip's frames and finish the file.
bool encodeFrames(ClipEncoder& e)
{
	e.frame = av_frame_alloc();
	if (e.frame == nullptr) { return false; }
	e.frame->format = AV_PIX_FMT_YUV420P;
	e.frame->width = ClipWidth;
	e.frame->height = ClipHeight;
	if (av_frame_get_buffer(e.frame, 0) < 0) { return false; }
	for (int i = 0; i < ClipFrames; ++i)
	{
		if (av_frame_make_writable(e.frame) < 0) { return false; }
		fillGrey(e.frame);
		if (!writeFrame(e, i)) { return false; }
	}
	avcodec_send_frame(e.codec, nullptr);
	return av_write_trailer(e.out) >= 0;
}

//! Write the clip to @a path, its video stream carrying the sample aspect ratio @a sar.
bool writeClip(const QString& path, AVRational sar)
{
	ClipEncoder e(QFile::encodeName(path));
	if (avformat_alloc_output_context2(&e.out, nullptr, nullptr, e.path.constData()) < 0 || e.out == nullptr) { return false; }
	if (!openCodec(e, sar)) { return false; }
	if (avio_open(&e.out->pb, e.path.constData(), AVIO_FLAG_WRITE) < 0) { return false; }
	if (avformat_write_header(e.out, nullptr) < 0) { return false; }
	return encodeFrames(e);
}

//! The frame a decoder shows at the start of a fresh clip carrying @a sar; a null image, @a why set, when there is none.
QImage shownFrame(AVRational sar, QString* why)
{
	QTemporaryDir dir;
	if (!dir.isValid())
	{
		*why = QStringLiteral("no temporary directory");
		return QImage();
	}
	const QString file = dir.filePath(QStringLiteral("aspect.mp4"));
	if (!writeClip(file, sar))
	{
		*why = QStringLiteral("the clip could not be encoded");
		return QImage();
	}
	lmms::VideoDecoder decoder;
	if (!decoder.open(file, why)) { return QImage(); }
	return decoder.frameAt(0.0, QSize());
}

} // namespace

#endif // ZENE_HAVE_FFMPEG

class VideoDecoderDisplayTest : public QObject
{
	Q_OBJECT

private slots:
	//! A ratio whose product with the frame's width overflows int is capped, not wrapped to nothing.
	void aHugeSampleAspectIsCappedNotWrapped()
	{
#ifdef ZENE_HAVE_FFMPEG
		QString why;
		const QImage frame = shownFrame(AVRational{20000000, 1}, &why);
		QVERIFY2(!frame.isNull(), qPrintable(why));
		QCOMPARE(frame.height(), ClipHeight);
		QVERIFY2(frame.width() != 1, "160 * 20000000 wrapped: the frame is shown one pixel wide");
		QCOMPARE(frame.width(), CappedDisplayWidth);
#else
		// Without FFmpeg there is no frame to size, and the decoder says so rather than showing a wrong one.
		QVERIFY(!lmms::VideoDecoder::available());
#endif
	}

	//! A legitimate anamorphic ratio still stretches the frame: the cap must not reject real content.
	void aLegitimateSampleAspectStretchesTheFrame()
	{
#ifdef ZENE_HAVE_FFMPEG
		QString why;
		const QImage frame = shownFrame(AVRational{5, 2}, &why);
		QVERIFY2(!frame.isNull(), qPrintable(why));
		QCOMPARE(frame.width(), ClipWidth * 5 / 2);
		QCOMPARE(frame.height(), ClipHeight);
#else
		QVERIFY(!lmms::VideoDecoder::available());
#endif
	}

	//! A stream without a sample aspect ratio is shown at its own size, as before.
	void aFrameWithoutSampleAspectKeepsItsOwnWidth()
	{
#ifdef ZENE_HAVE_FFMPEG
		QString why;
		const QImage frame = shownFrame(AVRational{0, 0}, &why);
		QVERIFY2(!frame.isNull(), qPrintable(why));
		QCOMPARE(frame.width(), ClipWidth);
		QCOMPARE(frame.height(), ClipHeight);
#else
		QVERIFY(!lmms::VideoDecoder::available());
#endif
	}
};

QTEST_GUILESS_MAIN(VideoDecoderDisplayTest)

#include "VideoDecoderDisplayTest.moc"
