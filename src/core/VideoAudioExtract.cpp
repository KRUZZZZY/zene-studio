/*
 * VideoAudioExtract.cpp - a video's sound decoded to a stereo WAV through FFmpeg (libswresample)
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

#include "VideoAudioExtract.h"

#include <QFileInfo>
#include <QMutex>
#include <QObject>
#include <QSaveFile>
#include <QSet>

#include "BounceInPlace.h"
#include "VideoDecoder.h"
#include "VideoFfmpeg.h"

#ifdef ZENE_HAVE_FFMPEG

#include <algorithm>
#include <vector>

#include <sndfile.h>

extern "C" {
#include <libavutil/error.h>
#include <libswresample/swresample.h>
}

#endif

namespace lmms
{

namespace
{

/*! cluster new-p9-67: the WAVs extractions are writing right now. The file appears only when its decode commits
 *  (QSaveFile, in WavSink), so the file system alone cannot keep two extractions off one path - a name is therefore
 *  claimed when it is handed out and given back when the extraction that took it returns. Both sides run on the
 *  calling (control or worker) thread, never on the audio thread. */
QMutex PathClaimMutex;
QSet<QString> PathsInFlight;

//! One spelling per path, so a claim and its release never miss each other.
QString claimKey(const QString& path)
{
	return QFileInfo(path).absoluteFilePath();
}

//! The first default name neither a file nor an extraction in flight takes; the caller holds PathClaimMutex.
QString firstUnclaimedAudioName(const QDir& dir, const QString& stem, int maxNames)
{
	QString candidate = dir.filePath(stem + QStringLiteral(".wav"));
	for (int n = 2; QFileInfo::exists(candidate) || PathsInFlight.contains(claimKey(candidate)); ++n)
	{
		if (n > maxNames) { return QString(); }
		candidate = dir.filePath(QStringLiteral("%1-%2.wav").arg(stem).arg(n));
	}
	return candidate;
}

//! Give @a path back: the extraction that claimed it has ended, so it can be named again.
void releaseClaim(const QString& path)
{
	QMutexLocker lock(&PathClaimMutex);
	PathsInFlight.remove(claimKey(path));
}

} // namespace

#ifdef ZENE_HAVE_FFMPEG

namespace
{

//! The decoder's resampler and the WAV it writes to, closed on destruction.
struct WavSink
{
	SwrContext* resampler = nullptr;
	SNDFILE* file = nullptr;
	QSaveFile output;
	std::vector<float> buffer;
	long long frames = 0;
	bool writeFailed = false;
	bool convertFailed = false;
	QString error;

	WavSink() = default;
	WavSink(const WavSink&) = delete;
	WavSink& operator=(const WavSink&) = delete;
	~WavSink()
	{
		swr_free(&resampler);
		if (file != nullptr) { sf_close(file); }
	}

	bool openResampler(const AVCodecContext* codec)
	{
		AVChannelLayout in{};
		if (codec->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) { av_channel_layout_default(&in, codec->ch_layout.nb_channels); }
		else { av_channel_layout_copy(&in, &codec->ch_layout); }
		const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
		const int made = swr_alloc_set_opts2(&resampler, &stereo, AV_SAMPLE_FMT_FLT, codec->sample_rate, &in, codec->sample_fmt,
			codec->sample_rate, 0, nullptr);
		av_channel_layout_uninit(&in);
		return made >= 0 && swr_init(resampler) >= 0;
	}

	bool openFile(const QString& wav, int sampleRate)
	{
		output.setFileName(wav);
		output.setDirectWriteFallback(false);
		if (!output.open(QIODevice::WriteOnly))
		{
			error = output.errorString();
			return false;
		}
		SF_INFO info{};
		info.samplerate = sampleRate;
		info.channels = 2;
		info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
		file = sf_open_fd(output.handle(), SFM_WRITE, &info, false);
		if (file == nullptr) { error = QString::fromUtf8(sf_strerror(nullptr)); }
		return file != nullptr;
	}

	//! Close the WAV and publish it only after the full extraction succeeds.
	bool commit()
	{
		if (sf_close(file) != 0)
		{
			file = nullptr;
			error = QString::fromUtf8(sf_strerror(nullptr));
			return false;
		}
		file = nullptr;
		if (!output.commit())
		{
			error = output.errorString();
			return false;
		}
		return true;
	}

	//! Record a resampler error @a code: the decode stops and the WAV is never published.
	bool failConversion(int code)
	{
		char text[AV_ERROR_MAX_STRING_SIZE] = {};
		av_strerror(code, text, sizeof text);
		convertFailed = true;
		error = QString::fromUtf8(text);
		return false;
	}

	//! Convert @a count input frames (none flushes what the resampler holds) and write them; false once a conversion or write fails.
	bool write(const uint8_t** input, int count)
	{
		if (writeFailed || convertFailed) { return false; }
		const int room = swr_get_out_samples(resampler, count);
		if (room < 0) { return failConversion(room); }
		if (room == 0) { return true; }
		buffer.resize(static_cast<std::size_t>(room) * 2);
		auto* out = reinterpret_cast<uint8_t*>(buffer.data());
		const int got = swr_convert(resampler, &out, room, input, count);
		if (got < 0) { return failConversion(got); }
		if (got == 0) { return true; }
		const sf_count_t written = sf_writef_float(file, buffer.data(), static_cast<sf_count_t>(got));
		if (written != got)
		{
			writeFailed = true;
			error = QObject::tr("only %1 of %2 frames were written").arg(written).arg(got);
			return false;
		}
		frames += written;
		return true;
	}
};

//! The file's length in seconds, or 0 when it does not say.
double lengthOf(const video::MediaStream& media)
{
	return media.format->duration > 0 ? static_cast<double>(media.format->duration) / AV_TIME_BASE : 0.0;
}

//! Tell @a control how far @a frame is into the file; false when it asks the decode to stop.
bool reportFrame(const video::MediaStream& media, const AVFrame* frame, double length, VideoExtractControl* control)
{
	if (control == nullptr) { return true; }
	if (length > 0.0 && frame->pts != AV_NOPTS_VALUE)
	{
		control->progress.store(static_cast<float>(std::clamp(media.secondsOf(frame->pts) / length, 0.0, 1.0)));
	}
	return !control->cancel.load();
}

//! The frame and packet a decode runs through; freed on every path out of extract().
struct DecodeBuffers
{
	AVFrame* frame = av_frame_alloc();
	AVPacket* packet = av_packet_alloc();

	DecodeBuffers() = default;
	DecodeBuffers(const DecodeBuffers&) = delete;
	DecodeBuffers& operator=(const DecodeBuffers&) = delete;
	~DecodeBuffers()
	{
		av_frame_free(&frame);
		av_packet_free(&packet);
	}

	bool ok() const { return frame != nullptr && packet != nullptr; }
};

//! Decode @a media's frames into @a sink via @a frame and @a packet; false on cancellation or a failed WAV write.
bool decodeAll(video::MediaStream& media, WavSink& sink, AVFrame* frame, AVPacket* packet, VideoExtractControl* control)
{
	const double length = lengthOf(media);
	bool whole = true;
	while (media.receive(frame, packet))
	{
		if (!sink.write(const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples)) { whole = false; break; }
		if (!reportFrame(media, frame, length, control)) { whole = false; break; }
	}
	// cluster new-p14-360-port: receive() also stops on a demux read error, which is not a clean end of
	// file - the WAV would be a truncated copy published as the whole extraction. It stays unpublished.
	if (media.readError != 0) { whole = false; }
	if (!sink.write(nullptr, 0)) { whole = false; }
	return whole;
}

//! The error text of a cancelled extraction.
QString cancelledText() { return QObject::tr("the extraction was cancelled"); }

//! Why a decode stopped early: the sink's own failure flag, a demux read error, or a cancellation.
QString decodeFailureText(const WavSink& sink, const QString& wav, const video::MediaStream& media)
{
	if (sink.convertFailed) { return QObject::tr("the video's audio could not be converted (%1)").arg(sink.error); }
	if (sink.writeFailed) { return QObject::tr("cannot write '%1': %2").arg(wav, sink.error); }
	if (media.readError != 0) { return QObject::tr("cannot read the video's audio (%1)").arg(video::errorText(media.readError)); }
	return cancelledText();
}

//! The commit point (cluster new-p15-235): a cancel that arrived after the last per-frame check, or during the final
//! flush, still stops the extraction here - the uncommitted WAV is dropped with the sink and the destination is left as
//! it was. Once sink.commit() has published the WAV a cancel cannot be honoured: the file is already in place.
QString publish(WavSink& sink, const QString& wav, VideoExtractControl* control)
{
	if (control != nullptr && control->afterDecode) { control->afterDecode(); }
	if (control != nullptr && control->cancel.load()) { return cancelledText(); }
	if (sink.frames <= 0) { return QObject::tr("no audio decoded from the video"); }
	if (!sink.commit()) { return QObject::tr("cannot write '%1': %2").arg(wav, sink.error); }
	return QString();
}

//! Write @a video's audio to @a wav; the error text, or empty on success.
QString extract(const QString& video, const QString& wav, VideoAudio* out, VideoExtractControl* control)
{
	// cluster new-p8-66: an 'out' that names the video itself replaces the file being read when the WAV commits -
	// a symlink, a hard link or a "./" spelling all name the same file. Refused before a sink is opened, so the
	// source is untouched; every caller (the direct run and the background worker) comes through here.
	if (BounceInPlace::namesTheSameFile(video, wav)) { return QObject::tr("'%1' would overwrite its own source").arg(wav); }
	const DecodeBuffers buffers;  // before the file is opened, so a failed allocation leaves nothing behind
	if (!buffers.ok()) { return QObject::tr("the video's audio cannot be decoded: out of memory"); }
	video::MediaStream media;
	QString why;
	if (!media.open(video, AVMEDIA_TYPE_AUDIO, &why)) { return QObject::tr("cannot read the video's audio (%1)").arg(why); }
	if (media.codec->sample_rate <= 0) { return QObject::tr("the video's audio has no sample rate"); }
	WavSink sink;
	if (!sink.openResampler(media.codec)) { return QObject::tr("the video's audio cannot be converted to stereo"); }
	if (!sink.openFile(wav, media.codec->sample_rate)) { return QObject::tr("cannot write '%1': %2").arg(wav, sink.error); }
	if (!decodeAll(media, sink, buffers.frame, buffers.packet, control))
	{
		return decodeFailureText(sink, wav, media);
	}
	const QString problem = publish(sink, wav, control);
	if (problem.isEmpty()) { *out = VideoAudio{wav, media.codec->sample_rate, sink.frames}; }
	return problem;
}

} // namespace

bool extractVideoAudio(const QString& video, const QString& wav, VideoAudio* out, QString* error, VideoExtractControl* control)
{
	*error = extract(video, wav, out, control);
	releaseClaim(wav);  // the WAV is on disk by now, or nothing was written: either way the name is free again
	return error->isEmpty();
}

#else // no FFmpeg

bool extractVideoAudio(const QString&, const QString& wav, VideoAudio*, QString* error, VideoExtractControl*)
{
	*error = VideoDecoder::unavailableReason();
	releaseClaim(wav);
	return false;
}

#endif // ZENE_HAVE_FFMPEG

bool extractVideoAudio(const QString& video, const QString& wav, VideoAudio* out, QString* error)
{
	return extractVideoAudio(video, wav, out, error, nullptr);
}

QString firstFreeAudioPath(const QDir& dir, const QString& stem, int maxNames)
{
	QMutexLocker lock(&PathClaimMutex);
	const QString path = firstUnclaimedAudioName(dir, stem, maxNames);
	if (!path.isEmpty()) { PathsInFlight.insert(claimKey(path)); }
	return path;
}

} // namespace lmms
