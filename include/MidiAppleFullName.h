/*
 * MidiAppleFullName.h - platform-neutral formatting of a CoreMIDI "device:endpoint" name
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio - an LMMS-derived DAW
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

#ifndef LMMS_MIDI_APPLE_FULL_NAME_H
#define LMMS_MIDI_APPLE_FULL_NAME_H

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lmms
{

// Formats the "device:endpoint" name that the CoreMIDI client uses for a port
// (MidiApple::getFullName). It is the expression that code has always used, kept
// here rather than in the Apple-only translation unit so the portable MIDI test
// suite can reach it: MidiApple.cpp is compiled only under LMMS_BUILD_APPLE.
//
// Either half may be missing: MidiApple's getName() returns nullptr when CoreMIDI
// cannot produce the name property, which is what a removed endpoint or device does.
// A missing half formats as an empty string, never as a null pointer handed to "%s"
// (undefined behaviour, and the buffer was sized as if it were empty, so the text was
// truncated as well).
//
// The result is a malloc-owned NUL-terminated buffer the caller releases with
// std::free(); it is null only if the allocation fails. The two arguments are read,
// never owned or freed.
inline char * midiAppleFullName( const char * deviceName, const char * endPointName )
{
	const char * const device = deviceName == nullptr ? "" : deviceName;
	const char * const endpoint = endPointName == nullptr ? "" : endPointName;
	const std::size_t size = std::strlen( device ) + std::strlen( endpoint ) + 2;
	char * fullName = (char *) std::malloc( size );
	if( fullName == nullptr )
	{
		return nullptr;
	}
	std::snprintf( fullName, size, "%s:%s", device, endpoint );
	return fullName;
}

} // namespace lmms

#endif // LMMS_MIDI_APPLE_FULL_NAME_H
