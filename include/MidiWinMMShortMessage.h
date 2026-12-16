/*
 * MidiWinMMShortMessage.h - platform-neutral packing of a WinMM short MIDI message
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

#ifndef LMMS_MIDI_WINMM_SHORT_MESSAGE_H
#define LMMS_MIDI_WINMM_SHORT_MESSAGE_H

#include <cstdint>

#include "MidiEvent.h"

namespace lmms
{

// Packs a MidiEvent into the 32-bit word that midiOutShortMsg() expects. Only for an event that
// has a short-message form at all (see winmmHasShortMessageForm() below).
// Byte 0 = status (type + channel for a channel message, the type alone for a system message).
// Bytes 1 and 2 are the two 7-bit data bytes:
// for most messages byte 1 = param(0) and byte 2 = param(1), each masked to 8 bits.
// For MidiPitchBend the 14-bit value from pitchBend() is split low 7 bits into
// byte 1, then high 7 bits into byte 2.
inline std::uint32_t winmmShortMessage(const MidiEvent& event) noexcept
{
	const std::uint32_t type = static_cast<std::uint32_t>(event.type());
	// A system message has no channel nibble to put in its status: 0xF0-0xFF are their own
	// statuses, and adding the channel field (which a MidiSysEx event does not define) would
	// turn a SysEx start into an undefined 0xF5 and hide it from winmmHasShortMessageForm().
	const std::uint32_t status = type < 0xF0u
		? static_cast<std::uint32_t>(event.type() + event.channel()) : type;
	if (event.type() == MidiPitchBend)
	{
		const std::uint32_t bend = static_cast<std::uint32_t>(event.pitchBend()) & 0x3FFFu;
		return status | ((bend & 0x7Fu) << 8) | (((bend >> 7) & 0x7Fu) << 16);
	}
	return status | ((static_cast<std::uint32_t>(event.param(0)) & 0xFFu) << 8)
	              | ((static_cast<std::uint32_t>(event.param(1)) & 0xFFu) << 16);
}

//! Whether @a message - a word packed for midiOutShortMsg() - is a short message WinMM can send.
/*!
 * The SysEx delimiters have no short-message form. Microsoft documents midiOutShortMsg() as
 * sending a short message: a status byte and two optional data bytes in a DWORD
 * (https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-midioutshortmsg), and
 * midiOutLongMsg() as the call that sends a system-exclusive message, from a buffer prepared with
 * midiOutPrepareHeader()
 * (https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-midioutlongmsg). 0xF0
 * opens a variable-length message whose payload a DWORD cannot hold and 0xF7 ends one.
 *
 * Packed as a short message, a MidiSysEx event became a 0xF0 start whose two data bytes were the
 * payload LENGTH (MidiEvent keeps the length in the union that param(0) and param(1) read), so
 * the payload was lost and a receiver that saw the truncated start waited for an EOX the driver
 * could never send (cluster new-p15-126). The output refuses such a word instead; the caller
 * that wants SysEx on WinMM needs the long-message path this client does not carry.
 */
inline bool winmmHasShortMessageForm(std::uint32_t message) noexcept
{
	const std::uint32_t status = message & 0xFFu;
	return status != static_cast<std::uint32_t>(MidiSysEx)
		&& status != static_cast<std::uint32_t>(MidiEOX);
}

} // namespace lmms

#endif // LMMS_MIDI_WINMM_SHORT_MESSAGE_H
