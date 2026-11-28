/*
 * ControlCommandsSampleWaveform.cpp - sample.peaks, sample.read, sample.release (Q050-523, Rune E7)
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

/*! The waveform lane a front end draws an arrangement and a sample editor from (docs/WAVEFORM-LANE.md):
 *  - sample.peaks: min/max per bucket over a SOURCE frame range of a clip's buffer or a file, at any zoom;
 *    narrow ranges are scanned, wide ones answered from a peak pyramid built once on a worker;
 *  - sample.read: the float32 PCM of a frame range;
 *  - sample.release: drops a handle file an `encoding:"file"` reply made.
 *  All three are read-only: nothing in the project changes and nothing is journalled. */

#include <functional>

#include <QElapsedTimer>
#include <QJsonArray>

#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlSampleWaveform.h"
#include "ControlVocabulary.h"
#include "WaveformHandles.h"

namespace lmms
{

using namespace control;
using namespace control::waveform_wire;
using namespace waveform;

namespace
{

constexpr int PyramidWaitHintMs = 50;

std::int64_t frameArg(const QJsonObject& args, const char* name, std::int64_t fallback)
{
	const QJsonValue value = args.value(QLatin1String(name));
	return value.isDouble() ? static_cast<std::int64_t>(value.toDouble()) : fallback;
}

ControlResult emptyRange(const WaveSource& source)
{
	return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("the range holds no frames of the "
		"source, which has frames [0, %1)").arg(source.frames));
}

void insertRange(QJsonObject* result, const Range& range)
{
	result->insert(QStringLiteral("start_frame"), static_cast<double>(range.start));
	result->insert(QStringLiteral("end_frame"), static_cast<double>(range.end));
	result->insert(QStringLiteral("range_frames"), static_cast<double>(range.length()));
}

void insertShape(QJsonObject* result, Channels channels, int count, const char* countName)
{
	result->insert(QLatin1String(countName), count);
	result->insert(QStringLiteral("channels"), channels == Channels::Mix ? 1 : 2);
	result->insert(QStringLiteral("channel_order"), channels == Channels::Mix ? QStringLiteral("mix") : QStringLiteral("left,right"));
}

QJsonObject pyramidJson(const PeakPyramid& pyramid)
{
	QJsonArray levels;
	for (const std::int64_t frames : LevelFrames) { levels.append(static_cast<double>(frames)); }
	return {{QStringLiteral("levels"), levels}, {QStringLiteral("bytes"), static_cast<double>(pyramid.bytes())},
		{QStringLiteral("build_ms"), pyramid.buildMs()}};
}

//! The pyramid path: answers from the cache, or says a worker is building it (`status` "building", `task`).
bool peaksFromPyramid(const WaveSource& source, const Range& range, int buckets, std::vector<FramePeak>* peaks,
	QJsonObject* result, ControlResult* error)
{
	const WaveformPyramids::Lookup found = WaveformPyramids::instance().lookup(source.key, source.identity, source.factory(), source.title);
	if (!found.failure.isEmpty())
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("no peak pyramid: %1").arg(found.failure));
		return false;
	}
	if (!found.pyramid)
	{
		result->insert(QStringLiteral("status"), QStringLiteral("building"));
		result->insert(QStringLiteral("task"), found.task);
		result->insert(QStringLiteral("retry_ms"), PyramidWaitHintMs);
		return true;
	}
	QString why;
	const std::unique_ptr<FrameSource> reader = source.open(&why);
	if (reader == nullptr || !found.pyramid->peaks(*reader, range, buckets, peaks))
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, reader ? reader->error() : why);
		return false;
	}
	result->insert(QStringLiteral("method"), QStringLiteral("pyramid"));
	result->insert(QStringLiteral("pyramid"), pyramidJson(*found.pyramid));
	return true;
}

bool peaksFromScan(const WaveSource& source, const Range& range, int buckets, std::vector<FramePeak>* peaks,
	QJsonObject* result, ControlResult* error)
{
	QString why;
	const std::unique_ptr<FrameSource> reader = source.open(&why);
	if (reader == nullptr || !peaksByScan(*reader, range, buckets, peaks))
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, reader ? reader->error() : why);
		return false;
	}
	result->insert(QStringLiteral("method"), QStringLiteral("scan"));
	return true;
}

/*! Scan the frames, or ask the pyramid. A range up to DirectScanFrames is scanned unless a pyramid is already
 *  built AND its buckets are at least two finest entries wide: narrower buckets would be read frame by frame
 *  inside the pyramid as well, at its per-bucket overhead. */
bool scanned(const WaveSource& source, const Range& range, int buckets)
{
	if (range.length() > DirectScanFrames) { return false; }
	if (range.length() / buckets < 2 * LevelFrames[0]) { return true; }
	return WaveformPyramids::instance().peek(source.key, source.identity) == nullptr;
}

ControlResult peaksHandler(const QJsonObject& args)
{
	QElapsedTimer timer;
	timer.start();
	WaveSource source;
	ControlResult error;
	if (!resolveWaveSource(args, &source, &error)) { return error; }
	const Range range = clampRange(source.frames, frameArg(args, "start_frame", source.defaultRange.start),
		frameArg(args, "end_frame", source.defaultRange.end));
	if (range.empty()) { return emptyRange(source); }
	const int requested = args.value(QStringLiteral("buckets")).toInt();
	const int buckets = bucketCount(range, requested);
	const Channels channels = channelsArg(args, Channels::Mix);
	QJsonObject result = source.facts;
	insertRange(&result, range);
	insertShape(&result, channels, buckets, "buckets");
	result.insert(QStringLiteral("requested_buckets"), requested);
	result.insert(QStringLiteral("frames_per_bucket"), static_cast<double>(range.length()) / buckets);
	result.insert(QStringLiteral("one_bucket_per_frame"), buckets < requested);
	std::vector<FramePeak> peaks;
	const bool computed = scanned(source, range, buckets) ? peaksFromScan(source, range, buckets, &peaks, &result, &error)
		: peaksFromPyramid(source, range, buckets, &peaks, &result, &error);
	if (!computed) { return error; }
	if (!result.contains(QStringLiteral("status")))
	{
		result.insert(QStringLiteral("status"), QStringLiteral("ready"));
		if (!encodeValues(flattenPeaks(peaks, channels), encodingArg(args), &result, &error)) { return error; }
	}
	result.insert(QStringLiteral("elapsed_ms"), static_cast<double>(timer.nsecsElapsed()) / 1.0e6);
	return ControlResult::success(result);
}

std::int64_t readCap(Encoding encoding)
{
	switch (encoding)
	{
	case Encoding::Json: return ReadFramesJson;
	case Encoding::Base64: return ReadFramesBase64;
	case Encoding::File:
	case Encoding::Auto: break;
	}
	return ReadFramesFile;
}

ControlResult readHandler(const QJsonObject& args)
{
	QElapsedTimer timer;
	timer.start();
	const Encoding encoding = encodingArg(args);
	const std::int64_t wanted = frameArg(args, "frames", 0);
	if (wanted > readCap(encoding))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("at most %1 frames per sample.read in "
			"encoding '%2': read the range in pages, or ask for encoding 'file' (%3 frames)")
			.arg(readCap(encoding)).arg(encodingName(encoding)).arg(ReadFramesFile));
	}
	WaveSource source;
	ControlResult error;
	if (!resolveWaveSource(args, &source, &error)) { return error; }
	const std::int64_t start = frameArg(args, "start_frame", 0);
	const Range range = clampRange(source.frames, start, start + wanted);
	if (range.empty()) { return emptyRange(source); }
	const Channels channels = channelsArg(args, Channels::Split);
	QString why;
	const std::unique_ptr<FrameSource> reader = source.open(&why);
	std::vector<float> stereo(static_cast<std::size_t>(range.length() * 2));
	if (reader == nullptr || !reader->read(range.start, range.length(), stereo.data()))
	{
		return ControlResult::failure(ControlErrorKind::Refused, reader ? reader->error() : why);
	}
	QJsonObject result = source.facts;
	insertRange(&result, range);
	insertShape(&result, channels, static_cast<int>(range.length()), "read_frames");
	if (!encodeValues(pcmForChannels(stereo, channels), encoding, &result, &error)) { return error; }
	result.insert(QStringLiteral("elapsed_ms"), static_cast<double>(timer.nsecsElapsed()) / 1.0e6);
	return ControlResult::success(result);
}

ControlResult releaseHandler(const QJsonObject& args)
{
	const QString handle = args.value(QStringLiteral("handle")).toString();
	QString why;
	if (!HandleStore::wellFormed(handle))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a handle: a handle is 32 lowercase hex digits").arg(handle));
	}
	if (!HandleStore::instance().release(handle, &why)) { return ControlResult::failure(ControlErrorKind::NotFound, why); }
	return ControlResult::success({{QStringLiteral("handle"), handle}, {QStringLiteral("released"), true},
		{QStringLiteral("held"), HandleStore::instance().count()},
		{QStringLiteral("held_bytes"), static_cast<double>(HandleStore::instance().bytes())}});
}

QJsonObject sourceArgs(QJsonObject extra)
{
	extra.insert(QStringLiteral("clip"), stringProperty());
	extra.insert(QStringLiteral("path"), stringProperty());
	extra.insert(QStringLiteral("channels"), enumProperty({QStringLiteral("mix"), QStringLiteral("split")}));
	extra.insert(QStringLiteral("encoding"), enumProperty({QStringLiteral("auto"), QStringLiteral("json"), QStringLiteral("base64"),
		QStringLiteral("file")}));
	extra.insert(QStringLiteral("start_frame"), integerProperty());
	return extra;
}

QJsonObject resultProperties(QJsonObject extra)
{
	QJsonObject properties = payloadSchemaProperties();
	for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) { properties.insert(it.key(), it.value()); }
	properties.insert(QStringLiteral("end_frame"), integerProperty());
	properties.insert(QStringLiteral("range_frames"), integerProperty());
	properties.insert(QStringLiteral("channels"), integerProperty(1, 2));
	properties.insert(QStringLiteral("channel_order"), enumProperty({QStringLiteral("mix"), QStringLiteral("left,right")}));
	properties.insert(QStringLiteral("elapsed_ms"), numberProperty());
	return properties;
}

void registerOne(ControlRegistry& registry, const QString& verb, const QString& description, QJsonObject args,
	QJsonArray required, QJsonObject result, std::function<ControlResult(const QJsonObject&)> handler)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("sample.") + verb;
	cmd.group = QStringLiteral("sample");
	cmd.verb = verb;
	cmd.description = description;
	cmd.argsSchema = objectSchema(std::move(args), std::move(required));
	cmd.resultSchema = objectSchema(std::move(result));
	cmd.mutating = false;
	cmd.handler = std::move(handler);
	registry.registerCommand(cmd);
}

} // namespace

void registerSampleWaveformCommands(ControlRegistry& registry)
{
	registerOne(registry, QStringLiteral("peaks"), QStringLiteral("Waveform peaks at any zoom: min/max per bucket over the "
		"SOURCE frame range [start_frame, end_frame) of an audio clip's buffer ('clip'; default range: the frames the clip "
		"sounds, 'audible') or a file ('path'; default: all of it). 'buckets' 1..8192; a range with fewer frames than buckets "
		"answers one bucket per frame ('one_bucket_per_frame'), never invented data. The range is clamped to the source and "
		"reported as applied, with the clip-to-source mapping (window, audible, reversed, position_ticks, frames_per_tick, "
		"lead_frames, warped). Values are float32 per bucket per channel (channels 'mix' = (L+R)/2, or 'split' = left, right), "
		"min then max: 'values' (encoding json), little-endian bytes as 'base64', or a 'handle' file (encoding file; free it "
		"with sample.release). Ranges up to 524288 frames are scanned; a wider one is answered from a peak pyramid built once "
		"on a worker: until it is built the reply is status 'building' with the task.list 'task'. Read only."),
		sourceArgs({{QStringLiteral("end_frame"), integerProperty()}, {QStringLiteral("buckets"), integerProperty(1, MaxBuckets)}}),
		QJsonArray{QStringLiteral("buckets")},
		resultProperties({{QStringLiteral("status"), enumProperty({QStringLiteral("ready"), QStringLiteral("building")})},
			{QStringLiteral("task"), integerProperty()}, {QStringLiteral("retry_ms"), integerProperty()},
			{QStringLiteral("buckets"), integerProperty(1, MaxBuckets)}, {QStringLiteral("requested_buckets"), integerProperty()},
			{QStringLiteral("frames_per_bucket"), numberProperty()}, {QStringLiteral("one_bucket_per_frame"), booleanProperty()},
			{QStringLiteral("method"), enumProperty({QStringLiteral("scan"), QStringLiteral("pyramid")})},
			{QStringLiteral("pyramid"), objectProperty()}}),
		peaksHandler);
	registerOne(registry, QStringLiteral("read"), QStringLiteral("The samples of a SOURCE frame range of an audio clip's buffer "
		"('clip') or a file ('path'): 'frames' frames from 'start_frame' (clamped to the source, reported as applied) as "
		"float32, interleaved per frame (channels 'split' = left, right; 'mix' = (L+R)/2). At most 16384 frames in encoding "
		"json, 131072 in base64, 1048576 in file; page through longer ranges. Encoding 'auto' (default) inlines base64 up to "
		"256 KiB and writes a handle file beyond (free it with sample.release). Read only."),
		sourceArgs({{QStringLiteral("frames"), integerProperty()}}), QJsonArray{QStringLiteral("start_frame"), QStringLiteral("frames")},
		resultProperties({{QStringLiteral("read_frames"), integerProperty()}}), readHandler);
	registerOne(registry, QStringLiteral("release"), QStringLiteral("Delete the handle file an encoding 'file' reply of "
		"sample.peaks or sample.read wrote. Handles also go when the store passes 32 files or 128 MiB (oldest first) and "
		"when the instance quits. Writes no project state."),
		{{QStringLiteral("handle"), stringProperty()}}, QJsonArray{QStringLiteral("handle")},
		{{QStringLiteral("handle"), stringProperty()}, {QStringLiteral("released"), booleanProperty()},
			{QStringLiteral("held"), integerProperty()}, {QStringLiteral("held_bytes"), integerProperty()}},
		releaseHandler);
}

} // namespace lmms
