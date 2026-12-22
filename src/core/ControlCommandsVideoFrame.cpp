/*
 * ControlCommandsVideoFrame.cpp - video.frame: the video track's picture at one song position, for a preview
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

/*! Rune engine lane 3 (D19): a front end in another process shows the video without a decoder of its own. One call is one
 *  frame, written as a PNG to a folder of this instance that goes with it; the newest KeptFrames stay, so a preview that
 *  follows the play head does not fill the disk, and each has a name of its own, so a picture cache never shows an old one.
 *  The decoder stays open between calls: a play head that moves on decodes forward instead of opening the file again. Runs on
 *  the interface thread, never on the audio thread. A preview at a modest rate, not smooth playback. */

#include <algorithm>
#include <memory>

#include <QDir>
#include <QFile>
#include <QImage>
#include <QQueue>
#include <QTemporaryDir>

#include "ControlCommandDef.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Song.h"
#include "VideoCommands.h"
#include "VideoDecoder.h"
#include "VideoReference.h"

namespace lmms
{

using namespace control;

namespace
{

constexpr int KeptFrames = 8;
constexpr int DefaultWidth = 480;
constexpr int MinWidth = 16;
constexpr int MaxWidth = 1920;

//! The open decoder and the frames on disk; the folder and everything in it go when the instance ends.
class FramePreview
{
public:
	//! The picture of @a clip at @a seconds of it, at most @a width wide; null, with @a why, when there is none.
	QImage picture(const VideoAttachment& clip, double seconds, int width, QString* why)
	{
		if (m_decoder == nullptr || m_path != clip.path)
		{
			m_decoder = std::make_unique<VideoDecoder>();
			m_path = clip.path;
			if (!m_decoder->open(clip.path, why))
			{
				m_decoder.reset();
				return {};
			}
		}
		const VideoProbe& info = m_decoder->info();
		const int wide = std::min(width, std::max(info.width, 1));
		const int high = std::max(1, info.width > 0 ? static_cast<int>(static_cast<qint64>(info.height) * wide / info.width) : wide);
		const QImage frame = m_decoder->frameAt(seconds, QSize(wide, high));
		if (frame.isNull()) { *why = QStringLiteral("nothing decodes at %1 s of %2").arg(seconds).arg(clip.path); }
		return frame;
	}

	//! Where @a frame was written; empty when it could not be.
	QString write(const QImage& frame)
	{
		if (m_dir == nullptr) { m_dir = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/zene-video-frame-XXXXXX")); }
		if (!m_dir->isValid()) { return {}; }
		const QString file = m_dir->filePath(QStringLiteral("frame-%1.png").arg(++m_written));
		if (!frame.save(file, "PNG")) { return {}; }
		m_files.enqueue(file);
		while (m_files.size() > KeptFrames) { QFile::remove(m_files.dequeue()); }
		return file;
	}

private:
	std::unique_ptr<VideoDecoder> m_decoder;
	QString m_path;
	std::unique_ptr<QTemporaryDir> m_dir;
	QQueue<QString> m_files;
	quint64 m_written = 0;
};

//! The song tick asked for: `ticks`, `seconds` of the song, or - with neither - the play head.
ControlResult readPosition(const QJsonObject& args, tick_t* tick)
{
	Song* song = Engine::getSong();
	const bool byTicks = args.contains(QStringLiteral("ticks"));
	const bool bySeconds = args.contains(QStringLiteral("seconds"));
	if (byTicks && bySeconds) { return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("give 'ticks' or 'seconds', not both")); }
	const double seconds = args.value(QStringLiteral("seconds")).toDouble(0.0);
	*tick = byTicks ? static_cast<tick_t>(args.value(QStringLiteral("ticks")).toInt(-1))
		: bySeconds ? song->tempoMap().map().tickAtSeconds(std::max(seconds, 0.0), song->tempoModel().value())
		: static_cast<tick_t>(song->getPlayPos(Song::PlayMode::Song).getTicks());
	if (*tick < 0 || seconds < 0.0) { return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("a song position is not negative")); }
	return ControlResult::success({});
}

ControlResult videoFrame(const QJsonObject& args)
{
	if (!VideoDecoder::available()) { return ControlResult::failure(ControlErrorKind::Requires, VideoDecoder::unavailableReason()); }
	tick_t tick = 0;
	const ControlResult position = readPosition(args, &tick);
	if (!position.ok) { return position; }
	const VideoReference& video = VideoReference::instance();
	const VideoAttachment* clip = video.clipAt(tick);
	QJsonObject result{{QStringLiteral("ticks"), static_cast<qint64>(tick)}, {QStringLiteral("seconds"), Engine::getSong()->secondsAtTick(tick)},
		{QStringLiteral("clip"), QString()}, {QStringLiteral("file"), QString()}};
	if (clip == nullptr) { return ControlResult::success(result); }  // before, after and between the clips there is no picture

	static FramePreview preview;
	const double seconds = video.secondsAt(tick, *clip);
	QString why;
	const QImage frame = preview.picture(*clip, seconds, args.value(QStringLiteral("max_width")).toInt(DefaultWidth), &why);
	if (frame.isNull()) { return ControlResult::failure(ControlErrorKind::Refused, why); }
	const QString file = preview.write(frame);
	if (file.isEmpty()) { return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("the frame could not be written to %1").arg(QDir::tempPath())); }
	result.insert(QStringLiteral("clip"), clip->id);
	result.insert(QStringLiteral("clip_seconds"), seconds);
	result.insert(QStringLiteral("file"), file);
	result.insert(QStringLiteral("width"), frame.width());
	result.insert(QStringLiteral("height"), frame.height());
	return ControlResult::success(result);
}

} // namespace

void registerVideoFrameCommand(ControlRegistry& registry)
{
	defineCommandWithSchema(registry, QStringLiteral("video.frame"), QStringLiteral("One picture of the project's video, for a preview that "
		"follows the play head: the frame at song position `ticks` or `seconds` (the play head when neither is given), at most `max_width` "
		"pixels wide (%1; never larger than the video), written as a PNG. `file` is its path - each call a new name, the last %2 are kept, "
		"and all go when the instance ends - with `clip`, `clip_seconds`, `width` and `height`. Outside every clip `clip` and `file` are "
		"empty: there is no picture. For many frames use video.render_frames. The project is not changed.").arg(DefaultWidth).arg(KeptFrames),
		objectSchema({{QStringLiteral("ticks"), tickProperty()}, {QStringLiteral("seconds"), numberProperty()},
			{QStringLiteral("max_width"), integerProperty(MinWidth, MaxWidth)}}), false, videoFrame);
}

} // namespace lmms
