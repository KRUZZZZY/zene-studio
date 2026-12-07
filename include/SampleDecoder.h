/*
 * SampleDecoder.h - Decodes audio files in various formats
 *
 * Copyright (c) 2023 saker <sakertooth@gmail.com>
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

#ifndef LMMS_SAMPLE_DECODER_H
#define LMMS_SAMPLE_DECODER_H

#include <QString>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms {
class SampleBuffer;

class SampleDecoder
{
public:
	struct Result
	{
		std::vector<SampleFrame> data;
		int sampleRate;
	};

	struct AudioType
	{
		std::string name;
		std::string extension;
	};

	//! A leading window of a file plus the file's full length (Q050-048).
	struct BoundedResult
	{
		//! At most ceil(maxSeconds * sampleRate) leading frames for decodeLimited().
		Result window;
		//! The whole file's length in frames: from the header where it carries one, else counted while
		//! discarding the rest in small chunks (memory stays bounded either way).
		std::int64_t totalFrames = 0;
	};

	static auto decode(const QString& audioFile) -> std::optional<Result>;
	//! Decodes the leading @a maxSeconds seconds and reports the full length.
	static auto decodeLimited(const QString& audioFile, double maxSeconds) -> std::optional<BoundedResult>;
	//! Decodes a leading window at the source rate, plus @a lookaheadFrames for filtering.
	static auto decodePrefix(const QString& audioFile, double maxSeconds, std::uint32_t lookaheadFrames = 0)
		-> std::optional<Result>;

#ifdef LMMS_TESTING
	struct DecodeCallCountsForTesting
	{
		std::uint64_t full = 0;
		std::uint64_t limited = 0;
	};
	static void resetDecodeCallCountsForTesting();
	static auto decodeCallCountsForTesting() -> DecodeCallCountsForTesting;

	//! Test seam: decodes @a audioFile with the Ogg Vorbis decoder alone - the fallback decoder that
	//! decode() reaches when libsndfile cannot read the file. Refuses (nullopt) without Ogg support.
	static auto decodeOggVorbisOnlyForTesting(const QString& audioFile) -> std::optional<Result>;
	//! Test seam: makes the next Ogg Vorbis read fail, so the decoder's read-error path can be driven
	//! deterministically (a corrupt file is not needed to reach it).
	static void failNextOggReadForTesting();
	//! Test seam: the number of times the Ogg Vorbis decoder's file-close callback ran. The callback
	//! is what libvorbisfile calls when the decoder state is released (ov_clear), so the count is the
	//! number of decoder states that were released.
	static void resetOggCloseCountForTesting();
	static auto oggCloseCountForTesting() -> int;
	//! Test seam: the largest frame count the Ogg Vorbis decoder has asked ov_read_float for since
	//! the last reset. ov_read_float takes an int, so one request must stay small (never the whole
	//! file's length, which does not fit an int for a very long file).
	static void resetOggLargestReadRequestForTesting();
	static auto oggLargestReadRequestForTesting() -> std::int64_t;
#endif

	static auto supportedAudioTypes() -> const std::vector<AudioType>&;
};

//! A leading window with the same path and failure handling as SampleBuffer::fromFile().
LMMS_EXPORT auto loadSampleBufferPrefix(const QString& path, double seconds, std::uint32_t lookaheadFrames)
	-> std::shared_ptr<const SampleBuffer>;
} // namespace lmms

#endif // LMMS_SAMPLE_DECODER_H
