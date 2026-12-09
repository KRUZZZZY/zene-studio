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
 * Values are written with %.9g (so a saved plain value round-trips exactly),
 * with the decimal separator canonicalised to '.' - the format has no other
 * commas - so a state saved under a comma-decimal numeric locale is byte
 * identical to one saved under a decimal-point locale. Values are read by a
 * locale-independent parser (never strtod, whose decimal point follows the
 * host's LC_NUMERIC) that accepts '.' or ',' as the decimal separator, so
 * state saved by a stage-1 bundle - %.9g or six-decimal %f spelling, under
 * either locale - recalls identically everywhere. Parsing is
 * all-or-nothing: parseStateText applies nothing, and the caller applies
 * the values only when the header, the exact chain descriptor and every
 * stage line are present and well-formed. All of this runs off the audio
 * thread, where the host drives setState.
 */

#pragma once

#include "pluginterfaces/base/ibstream.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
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

inline bool isStateDigit (char character)
{
	return character >= '0' && character <= '9';
}

//! Consume the mantissa at \a cursor: integer digits, then an optional '.'
//! or ',' decimal separator and fraction digits. Either separator is
//! accepted in any locale, which is what makes state saved under a
//! comma-decimal locale readable under a decimal-point locale and back.
inline bool parseStateMantissa (const char*& cursor, double& mantissa,
                                int& fractionDigits, int& digitCount)
{
	mantissa = 0.0;
	fractionDigits = 0;
	digitCount = 0;
	while (isStateDigit (*cursor))
	{
		mantissa = mantissa * 10.0 + static_cast<double> (*cursor - '0');
		++digitCount;
		++cursor;
	}
	if (*cursor == '.' || *cursor == ',')
	{
		++cursor;
		while (isStateDigit (*cursor))
		{
			mantissa = mantissa * 10.0 + static_cast<double> (*cursor - '0');
			++fractionDigits;
			++digitCount;
			++cursor;
		}
	}
	return digitCount > 0;
}

//! Consume an optional exponent at \a cursor. A missing exponent is 0; a
//! present one needs at least one digit. The magnitude saturates far past
//! anything a finite double can hold, where the caller's finiteness check
//! refuses the value.
inline bool parseStateExponent (const char*& cursor, int& exponent)
{
	exponent = 0;
	if (*cursor != 'e' && *cursor != 'E')
	{
		return true;
	}
	++cursor;
	bool negative = false;
	if (*cursor == '+' || *cursor == '-')
	{
		negative = *cursor == '-';
		++cursor;
	}
	if (!isStateDigit (*cursor))
	{
		return false;
	}
	while (isStateDigit (*cursor))
	{
		if (exponent < 100000)
		{
			exponent = exponent * 10 + (*cursor - '0');
		}
		++cursor;
	}
	exponent = negative ? -exponent : exponent;
	return true;
}

inline bool atStateLineEnd (const char* cursor)
{
	while (*cursor == ' ' || *cursor == '\t' || *cursor == '\r')
	{
		++cursor;
	}
	return *cursor == '\n' || *cursor == '\0';
}

inline double scaleStateMantissa (double mantissa, int exponent, int fractionDigits,
                                  bool negative)
{
	const double scaled = mantissa == 0.0
	                          ? 0.0
	                          : mantissa * std::pow (10.0, static_cast<double> (exponent - fractionDigits));
	return negative ? -scaled : scaled;
}

inline bool parseStateNumber (const char* text, const char* key, double& value)
{
	const char* cursor = stateLineValue (text, key);
	if (cursor == nullptr)
	{
		return false;
	}
	bool negative = false;
	if (*cursor == '-' || *cursor == '+')
	{
		negative = *cursor == '-';
		++cursor;
	}
	double mantissa = 0.0;
	int fractionDigits = 0;
	int digitCount = 0;
	if (!parseStateMantissa (cursor, mantissa, fractionDigits, digitCount))
	{
		return false;
	}
	int exponent = 0;
	if (!parseStateExponent (cursor, exponent) || !atStateLineEnd (cursor))
	{
		return false;
	}
	const double parsed = scaleStateMantissa (mantissa, exponent, fractionDigits, negative);
	if (!std::isfinite (parsed))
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
