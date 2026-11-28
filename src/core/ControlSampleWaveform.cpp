/*
 * ControlSampleWaveform.cpp - what sample.peaks and sample.read share (Q050-523, Rune E7)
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

#include "ControlSampleWaveform.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>

#include "ControlEdit.h"
#include "ControlVocabulary.h"
#include "PathUtil.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "WaveformHandles.h"

namespace lmms::control::waveform_wire
{

using waveform::BufferSource;
using waveform::FileSource;
using waveform::FrameSource;

namespace
{

QJsonObject windowJson(const SampleWindow& window)
{
	return {{QStringLiteral("source_in"), static_cast<double>(window.sourceIn)},
		{QStringLiteral("source_out"), static_cast<double>(window.sourceOut)}};
}

//! How the clip's timeline maps to the source frames this reply is about (docs/WAVEFORM-LANE.md).
QJsonObject clipFacts(const ClipRef& ref, const SampleClip& clip)
{
	const QString stored = clip.sampleFile();
	return {{QStringLiteral("source"), QStringLiteral("clip")}, {QStringLiteral("clip"), clipId(ref.id)},
		{QStringLiteral("path"), stored.isEmpty() ? stored : PathUtil::toAbsolute(stored)},
		{QStringLiteral("clip_start_frame"), clip.sample().startFrame()},
		{QStringLiteral("reversed"), clip.sample().reversed()},
		{QStringLiteral("window"), windowJson(clip.sampleWindow())},
		{QStringLiteral("audible"), windowJson(clip.audibleWindow())},
		{QStringLiteral("position_ticks"), clip.startPosition().getTicks()},
		{QStringLiteral("start_time_offset_ticks"), clip.startTimeOffset().getTicks()},
		{QStringLiteral("frames_per_tick"), static_cast<double>(clip.clipFramesPerTick())},
		{QStringLiteral("lead_frames"), static_cast<double>(clip.leadFrames())},
		{QStringLiteral("warped"), !clip.warpMarkers().empty()}};
}

bool resolveClipSource(const QString& id, WaveSource* source, ControlResult* error)
{
	ClipRef ref;
	if (!resolveClip(id, &ref, error)) { return false; }
	const auto* clip = dynamic_cast<const SampleClip*>(ref.clip);
	if (clip == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("%1 is not an audio clip").arg(id));
		return false;
	}
	source->buffer = clip->sample().buffer();
	if (!source->buffer || source->buffer->empty() || source->buffer->sampleRate() <= 0)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("%1 holds no audio").arg(id));
		return false;
	}
	source->identity = source->buffer;
	source->key = QStringLiteral("buffer:%1").arg(reinterpret_cast<quintptr>(source->buffer.get()), 0, 16);
	source->title = QObject::tr("Waveform overview of %1").arg(clip->name().isEmpty() ? id : clip->name());
	source->frames = static_cast<std::int64_t>(source->buffer->size());
	source->sampleRate = static_cast<int>(source->buffer->sampleRate());
	source->sourceChannels = source->buffer->channels();
	const SampleWindow audible = clip->audibleWindow();
	source->defaultRange = {static_cast<std::int64_t>(audible.sourceIn), static_cast<std::int64_t>(audible.sourceOut)};
	source->facts = clipFacts(ref, *clip);
	return true;
}

bool resolvePathSource(const QString& given, WaveSource* source, ControlResult* error)
{
	const QFileInfo info(PathUtil::toAbsolute(given));
	if (!info.exists() || !info.isFile())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("there is no file at '%1'").arg(given));
		return false;
	}
	FileSource probe(info.canonicalFilePath());
	if (!probe.open())
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, probe.error());
		return false;
	}
	source->path = info.canonicalFilePath();
	// The file's identity is its bytes as of now: a rewritten file is a new key, and the old pyramid ages out.
	source->key = QStringLiteral("file:%1|%2|%3").arg(source->path).arg(info.lastModified().toMSecsSinceEpoch()).arg(info.size());
	source->title = QObject::tr("Waveform overview of %1").arg(info.fileName());
	source->frames = probe.frames();
	source->sampleRate = probe.sampleRate();
	source->sourceChannels = probe.channels();
	source->defaultRange = {0, probe.frames()};
	source->facts = {{QStringLiteral("source"), QStringLiteral("path")}, {QStringLiteral("path"), source->path}};
	return true;
}

} // namespace

std::unique_ptr<FrameSource> WaveSource::open(QString* error) const
{
	if (buffer) { return std::make_unique<BufferSource>(buffer); }
	auto file = std::make_unique<FileSource>(path);
	if (file->open()) { return file; }
	*error = file->error();
	return nullptr;
}

waveform::WaveformPyramids::SourceFactory WaveSource::factory() const
{
	// Copies, not references: the factory runs later, on the worker, after this request has returned.
	return [buffer = buffer, path = path](QString* error) -> std::unique_ptr<FrameSource> {
		if (buffer) { return std::make_unique<BufferSource>(buffer); }
		auto file = std::make_unique<FileSource>(path);
		if (file->open()) { return file; }
		*error = file->error();
		return nullptr;
	};
}

bool resolveWaveSource(const QJsonObject& args, WaveSource* source, ControlResult* error)
{
	const bool byClip = args.contains(QStringLiteral("clip"));
	if (byClip == args.contains(QStringLiteral("path")))
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("give exactly one of 'clip' and 'path'"));
		return false;
	}
	const bool resolved = byClip ? resolveClipSource(args.value(QStringLiteral("clip")).toString(), source, error)
		: resolvePathSource(args.value(QStringLiteral("path")).toString(), source, error);
	if (!resolved) { return false; }
	source->facts.insert(QStringLiteral("sample_rate"), source->sampleRate);
	source->facts.insert(QStringLiteral("frames"), static_cast<double>(source->frames));
	source->facts.insert(QStringLiteral("source_channels"), source->sourceChannels);
	return true;
}

waveform::Channels channelsArg(const QJsonObject& args, waveform::Channels fallback)
{
	const QString name = args.value(QStringLiteral("channels")).toString();
	if (name == QLatin1String("mix")) { return waveform::Channels::Mix; }
	if (name == QLatin1String("split")) { return waveform::Channels::Split; }
	return fallback;
}

Encoding encodingArg(const QJsonObject& args)
{
	const QString name = args.value(QStringLiteral("encoding")).toString();
	if (name == QLatin1String("json")) { return Encoding::Json; }
	if (name == QLatin1String("base64")) { return Encoding::Base64; }
	if (name == QLatin1String("file")) { return Encoding::File; }
	return Encoding::Auto;
}

QString encodingName(Encoding encoding)
{
	switch (encoding)
	{
	case Encoding::Json: return QStringLiteral("json");
	case Encoding::Base64: return QStringLiteral("base64");
	case Encoding::File: return QStringLiteral("file");
	case Encoding::Auto: break;
	}
	return QStringLiteral("auto");
}

Encoding resolveEncoding(Encoding requested, std::int64_t bytes)
{
	if (requested != Encoding::Auto) { return requested; }
	return bytes <= InlineBytes ? Encoding::Base64 : Encoding::File;
}

bool encodeValues(const std::vector<float>& values, Encoding encoding, QJsonObject* result, ControlResult* error)
{
	const QByteArray bytes = waveform::toFloat32LE(values);
	const Encoding used = resolveEncoding(encoding, bytes.size());
	result->insert(QStringLiteral("format"), QStringLiteral("f32le"));
	result->insert(QStringLiteral("encoding"), encodingName(used));
	result->insert(QStringLiteral("bytes"), static_cast<double>(bytes.size()));
	if (used == Encoding::Json)
	{
		QJsonArray array;
		for (const float value : values) { array.append(static_cast<double>(value)); }
		result->insert(QStringLiteral("values"), array);
		return true;
	}
	if (used == Encoding::Base64)
	{
		result->insert(QStringLiteral("base64"), QString::fromLatin1(bytes.toBase64()));
		return true;
	}
	waveform::HandleStore::Handle handle;
	QString why;
	if (!waveform::HandleStore::instance().write(bytes, &handle, &why))
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, why);
		return false;
	}
	result->insert(QStringLiteral("handle"), handle.id);
	result->insert(QStringLiteral("handle_path"), handle.path);
	return true;
}

QJsonObject payloadSchemaProperties()
{
	return {{QStringLiteral("format"), enumProperty({QStringLiteral("f32le")})},
		{QStringLiteral("encoding"), enumProperty({QStringLiteral("json"), QStringLiteral("base64"), QStringLiteral("file")})},
		{QStringLiteral("bytes"), integerProperty()}, {QStringLiteral("values"), arrayProperty()},
		{QStringLiteral("base64"), stringProperty()}, {QStringLiteral("handle"), stringProperty()},
		{QStringLiteral("handle_path"), stringProperty()}, {QStringLiteral("path"), stringProperty()}, {QStringLiteral("source"), enumProperty({QStringLiteral("clip"), QStringLiteral("path")})},
		{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("sample_rate"), integerProperty()},
		{QStringLiteral("frames"), integerProperty()}, {QStringLiteral("source_channels"), integerProperty()},
		{QStringLiteral("start_frame"), integerProperty()}, {QStringLiteral("clip_start_frame"), integerProperty()},
		{QStringLiteral("reversed"), booleanProperty()},
		{QStringLiteral("window"), objectProperty()}, {QStringLiteral("audible"), objectProperty()},
		{QStringLiteral("position_ticks"), integerProperty()}, {QStringLiteral("start_time_offset_ticks"), integerProperty()},
		{QStringLiteral("frames_per_tick"), numberProperty()}, {QStringLiteral("lead_frames"), integerProperty()},
		{QStringLiteral("warped"), booleanProperty()}};
}

} // namespace lmms::control::waveform_wire
