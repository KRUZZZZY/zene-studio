/*
 * ZeneRackState.h - the Zene Rack component-state text format (Q050-267.2)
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * THE FORMAT. One `key=value` line per stage value, under a magic/version
 * header and the chain descriptor line:
 *
 *   ZENERACK-STATE 1
 *   chain=Amplifier > BassBooster > WaveShaper
 *   gain=<plain>
 *   bass=<plain>
 *   drive=<plain>
 *
 * Values are written with %.9g (so a saved plain value round-trips exactly)
 * and read with strtod, which also accepts the six-decimal %f spelling a
 * stage-1 bundle wrote. Parsing is all-or-nothing: parseStateText applies
 * nothing, and the caller applies the values only when the header, the exact
 * chain descriptor and every stage line are present and well-formed. All of
 * this runs off the audio thread, where the host drives setState.
 */

#pragma once

#include "pluginterfaces/base/ibstream.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lmms::vst3 {

using namespace Steinberg;

//! The state-format identity. The version only ever moves with a format
//! change a reader must refuse, never for a value-spelling change.
static const char kStateMagic[] = "ZENERACK-STATE";
static constexpr int32 kStateVersion = 1;

inline double clampPlainValue (double value, double minimum, double maximum)
{
	return value < minimum ? minimum : (value > maximum ? maximum : value);
}

//! The value text after \a key at the start of a state line, or nullptr.
inline const char* stateLineValue (const char* text, const char* key)
{
	const std::size_t keyLength = std::strlen (key);
	const char* cursor = text;
	while (cursor != nullptr && *cursor != '\0')
	{
		if (std::strncmp (cursor, key, keyLength) == 0)
		{
			return cursor + keyLength;
		}
		cursor = std::strchr (cursor, '\n');
		if (cursor != nullptr)
		{
			++cursor;
		}
	}
	return nullptr;
}

inline bool parseStateNumber (const char* text, const char* key, double& value)
{
	const char* start = stateLineValue (text, key);
	if (start == nullptr)
	{
		return false;
	}
	char* end = nullptr;
	const double parsed = std::strtod (start, &end);
	if (end == start || !std::isfinite (parsed))
	{
		return false;
	}
	while (*end == ' ' || *end == '\t' || *end == '\r')
	{
		++end;
	}
	if (*end != '\n' && *end != '\0')
	{
		return false;
	}
	value = parsed;
	return true;
}

//! Parse the whole state text against \a chainDescriptor (the one supported
//! chain, in order). Nothing is applied here.
inline bool parseStateText (const char* text, const char* chainDescriptor,
                            double& gain, double& bass, double& drive)
{
	char header[64];
	std::snprintf (header, sizeof (header), "%s %d\n", kStateMagic, kStateVersion);
	if (std::strncmp (text, header, std::strlen (header)) != 0)
	{
		return false;
	}
	const char* chain = stateLineValue (text, "chain=");
	if (chain == nullptr)
	{
		return false;
	}
	const char* chainEnd = std::strchr (chain, '\n');
	const std::size_t chainLength = chainEnd != nullptr
	                                ? static_cast<std::size_t> (chainEnd - chain)
	                                : std::strlen (chain);
	if (chainLength != std::strlen (chainDescriptor)
	    || std::strncmp (chain, chainDescriptor, chainLength) != 0)
	{
		return false;
	}
	return parseStateNumber (text, "gain=", gain)
	       && parseStateNumber (text, "bass=", bass)
	       && parseStateNumber (text, "drive=", drive);
}

//! Drain the stream into \a buffer (always NUL-terminated on return). State
//! longer than the buffer is refused rather than truncated.
inline bool copyStateText (IBStream* stream, char* buffer, int32 capacity, int32& length)
{
	length = 0;
	while (length < capacity - 1)
	{
		int32 bytes = 0;
		if (stream->read (buffer + length, capacity - 1 - length, &bytes) != kResultOk
		    || bytes <= 0)
		{
			break;
		}
		length += bytes;
	}
	buffer[length] = '\0';
	if (length >= capacity - 1)
	{
		char extra = '\0';
		int32 bytes = 0;
		if (stream->read (&extra, 1, &bytes) == kResultOk && bytes > 0)
		{
			return false;
		}
	}
	return length > 0;
}

} // namespace lmms::vst3
