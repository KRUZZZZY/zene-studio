/*
 * ControlRenderOptions.h - the options of one render its export preset need not state: bit rate, compression, loop
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio, derived from LMMS (https://lmms.io)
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

#ifndef LMMS_CONTROL_RENDER_OPTIONS_H
#define LMMS_CONTROL_RENDER_OPTIONS_H

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "lmms_export.h"

namespace lmms
{

class OutputSettings;

/*! What the export dialog offers beside the preset's rate, depth and stereo mode. render.render, render.queue_add and
 *  render.stems take these as arguments and pass them to the render child; an option the file format has no use for is
 *  refused by name, never dropped. There is no VBR switch because no encoder here has one: MP3 is written at a constant
 *  bit rate, and Ogg Vorbis takes the bit rate as its quality. */
struct ControlRenderOptions
{
	static constexpr int DefaultBitRate = 160;     //!< the command line's own (src/core/main.cpp)
	static constexpr int DefaultCompression = 5;   //!< OutputSettings' 5/8
	static constexpr int MaxCompression = 8;
	static constexpr int MaxLoopRepeats = 1000;

	int bitRate = 0;            //!< kbit/s, mp3 and ogg; 0: not stated
	int compressionLevel = -1;  //!< FLAC, 0 (fastest) to 8 (smallest); -1: not stated
	int loopRepeats = 1;        //!< how often the looped section, or the range rendered, is played
	bool asLoop = false;        //!< no bar for the tail after the end
};

//! The rules for a bit rate and a compression level, stated or not, in a file of @a format ("" when that is not known
//! yet, as in a preset that names none); the refusal, or an empty string.
LMMS_EXPORT QString controlEncoderRefusal(const ControlRenderOptions& options, const QString& format);

//! Reads `bit_rate`, `compression_level`, `loop_repeats` and `as_loop` of @a args over what @a options holds (the
//! applied preset's), for a render to @a format; the refusal, or an empty string. What the preset states and @a format
//! has no use for is put aside: a preset is applied to renders of any format.
LMMS_EXPORT QString controlReadRenderOptions(const QJsonObject& args, const QString& format, ControlRenderOptions* options);

//! The render child's flags for @a options; none for what is not stated, so such a render's command line is unchanged.
LMMS_EXPORT QStringList controlRenderOptionArguments(const ControlRenderOptions& options);

//! Adds the encoder options' schemas to a command's argument schema properties.
LMMS_EXPORT void controlAddEncoderProperties(QJsonObject* properties);
//! The schema of `loop_repeats`.
LMMS_EXPORT QJsonObject controlLoopRepeatsProperty();

//! What a render to @a format is encoded with: `bit_rate` and `compression_level`, null where the format has none.
LMMS_EXPORT void controlInsertEncoderJson(QJsonObject* result, const ControlRenderOptions& options, const QString& format);

/*! The render child's half: reads `--compression <0-8>` or `--loop-repeats <n>` at @a argv[*i] and moves @a i to its
 *  value. False when the argument is neither; @a error is filled when its value is missing or unusable. */
LMMS_EXPORT bool readRenderOptionFlag(int argc, char** argv, int* i, OutputSettings* settings, int* loopRepeats, QString* error);

} // namespace lmms

#endif // LMMS_CONTROL_RENDER_OPTIONS_H
