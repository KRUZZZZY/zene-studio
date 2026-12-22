/*
 * ControlSampleWaveform.h - what sample.peaks and sample.read share (Q050-523, Rune E7)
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

#ifndef LMMS_CONTROL_SAMPLE_WAVEFORM_H
#define LMMS_CONTROL_SAMPLE_WAVEFORM_H

#include <cstdint>
#include <memory>
#include <vector>

#include <QJsonObject>
#include <QString>

#include "ControlRegistry.h"
#include "WaveformPeaks.h"
#include "WaveformPyramids.h"

namespace lmms
{

class SampleBuffer;

namespace control::waveform_wire
{

//! Replies at most this many raw bytes inline when the caller leaves `encoding` to the engine ("auto"):
//! base64 up to 256 KiB (341 KiB of text), a handle file beyond it. Measured (docs/WAVEFORM-LANE.md): a
//! 1 MiB payload costs ~5 ms as base64 and ~0.7 ms as a file, and every peaks answer (128 KiB at most) stays inline.
constexpr std::int64_t InlineBytes = std::int64_t{256} * 1024;
/*! sample.read's frame cap per encoding, chosen so one call holds the control thread for milliseconds,
 *  not tens of them (measured: 2^19 stereo frames as base64 were a 5.6 MB reply and 58 ms p50):
 *  json 2^14 (a float costs up to ~17 bytes of text: under 600 KB), base64 2^17 (1 MiB raw, 1.4 MB of text,
 *  far under the server's 8 MiB reply cap), file 2^20 (8 MiB stereo, under the handle store's cap).
 *  A longer range is read in pages. */
constexpr std::int64_t ReadFramesJson = std::int64_t{1} << 14;
constexpr std::int64_t ReadFramesBase64 = std::int64_t{1} << 17;
constexpr std::int64_t ReadFramesFile = std::int64_t{1} << 20;

enum class Encoding
{
	Auto,
	Json,
	Base64,
	File
};

//! What a request reads from: a clip's decoded buffer, or a file by path.
struct WaveSource
{
	QString key;                                 //!< the pyramid cache key
	std::shared_ptr<const void> identity;        //!< the clip's buffer (empty for a file)
	std::shared_ptr<const SampleBuffer> buffer;  //!< clip mode
	QString path;                                //!< file mode: the absolute path
	QString title;                               //!< the task title for a pyramid build
	std::int64_t frames = 0;
	int sampleRate = 0;
	int sourceChannels = 0;
	waveform::Range defaultRange;  //!< the clip's audible source frames, or the whole file
	QJsonObject facts;             //!< the reply's description of the source and the clip→source mapping

	//! A reader for this thread. Null with @a error when the file cannot be opened.
	std::unique_ptr<waveform::FrameSource> open(QString* error) const;
	//! The same, for the pyramid worker.
	waveform::WaveformPyramids::SourceFactory factory() const;
};

//! Resolves `clip` or `path`; false with @a error (typed) for both/neither, an unknown clip, a MIDI
//! clip, a clip with no audio, a missing or unreadable file.
bool resolveWaveSource(const QJsonObject& args, WaveSource* source, ControlResult* error);
waveform::Channels channelsArg(const QJsonObject& args, waveform::Channels fallback);
Encoding encodingArg(const QJsonObject& args);
QString encodingName(Encoding encoding);
//! Auto resolved by size: inline base64 up to InlineBytes, a handle file beyond.
Encoding resolveEncoding(Encoding requested, std::int64_t bytes);

//! Writes @a values into @a result in @a encoding (`values` array, `base64` text, or `handle` + `path`),
//! with `format`, `encoding` and `bytes`. False with @a error when a handle file cannot be written.
bool encodeValues(const std::vector<float>& values, Encoding encoding, QJsonObject* result, ControlResult* error);
//! The result-schema properties encodeValues() and the source facts can write.
QJsonObject payloadSchemaProperties();

} // namespace control::waveform_wire

} // namespace lmms

#endif // LMMS_CONTROL_SAMPLE_WAVEFORM_H
