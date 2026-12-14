/*
 * ScriptMidiOut.h - the MIDI output of the Lua `zene.midiOut()` object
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

#ifndef LMMS_SCRIPT_MIDI_OUT_H
#define LMMS_SCRIPT_MIDI_OUT_H

#include <QString>
#include <QtGlobal>

#include <functional>

namespace lmms
{

class MidiClient;
class MidiPort;

/*! \brief Sends the notes a Lua script emits through `zene.midiOut()` to the engine's MIDI client.
 *
 * A script's noteOn/noteOff is queued as a ScriptCommand and reaches ScriptEngine::applyCommand() on the apply
 * side (the thread that calls processCommands(), never the audio thread). That is where send() runs: it uses
 * MidiClient::sendFromNonAudioThread(), the mutex-serialized path the MIDI clock's capture sender uses, so a
 * script is never a second producer of whatever the audio thread feeds through processOutEvent().
 *
 * The notes leave on one output port the script owns (portName()). A client that cannot carry the note (a raw
 * client such as MidiDummy refuses note messages) is counted in refusedCount(), not hidden.
 */
class ScriptMidiOut
{
public:
	enum class Result { Sent, NoClient, Refused, OutOfRange };

	/*! Apply side only, never the audio thread. Sends one note on the script's own output port.
	 *  channel 0..15, key 0..127, velocity 0..127; anything else is OutOfRange and nothing is sent. */
	static Result send(int channel, int key, int velocity, bool noteOn);

	/*! send(), and \a report is called with one line when the note is OutOfRange (the only refusal a script
	 *  can fix by changing its arguments). Every other outcome is silent here and visible in the counters. */
	static Result sendReporting(int channel, int key, int velocity, bool noteOn,
		const std::function<void(const QString&)>& report);

	//! The name of the script's output port, as a user sees it in a port menu.
	static QString portName();

	//! The current output port; nullptr before the first send.
	static MidiPort* port();

	//! Notes the client accepted.
	static quint64 sentCount();

	//! OutOfRange + client refusals + NoClient.
	static quint64 refusedCount();

	//! Test seam: when non-null, used instead of Engine::audioEngine()->midiClient(). nullptr restores the engine's.
	static void setClientForTest(MidiClient* client);
};

} // namespace lmms

#endif // LMMS_SCRIPT_MIDI_OUT_H
