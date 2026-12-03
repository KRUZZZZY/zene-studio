/*
 * ScriptMidiOut.cpp - the MIDI output of the Lua `zene.midiOut()` object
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

#include "ScriptMidiOut.h"

#include <atomic>
#include <mutex>

#include "AudioEngine.h"
#include "Engine.h"
#include "MidiClient.h"
#include "MidiEvent.h"
#include "MidiEventProcessor.h"
#include "MidiPort.h"

namespace lmms
{

namespace
{

/*! The MidiEventProcessor a MidiPort insists on being given. The script's port is OUTPUT-only, so nothing should
 *  arrive on it; an incoming event is dropped (same as MidiClock's ClockPortProcessor). */
class ScriptPortProcessor : public MidiEventProcessor
{
public:
	void processInEvent(const MidiEvent&, const TimePos&, f_cnt_t) override {}
	void processOutEvent(const MidiEvent&, const TimePos&, f_cnt_t) override {}
};

const char* const ScriptPortName = "Zene Script MIDI Out";

// State shared by every send. Raw pointers, never freed at exit: the same choice MidiClock makes for its port
// (MidiClock::instance() is never destroyed). Static destruction order across translation units and the engine's
// own teardown is not ours to control, and a port deleted after its client died would be a second teardown path.
// A port outliving its client is safe anyway: ~MidiClient rebinds every remaining port to the process dummy client.
// They are deleted only when replaced (the engine got a new MIDI client).
std::mutex s_mutex;
MidiClient* s_clientOverride = nullptr;
MidiPort* s_port = nullptr;
ScriptPortProcessor* s_processor = nullptr;

std::atomic<quint64> s_sent{0};
std::atomic<quint64> s_refused{0};

bool inRange(int channel, int key, int velocity)
{
	return channel >= 0 && channel <= 15 && key >= 0 && key <= 127 && velocity >= 0 && velocity <= 127;
}

//! The override if one is set, else the engine's MIDI client (nullptr when there is no engine or no client).
MidiClient* resolveClient()
{
	if (s_clientOverride != nullptr) { return s_clientOverride; }
	AudioEngine* audio = Engine::audioEngine();
	return audio != nullptr ? audio->midiClient() : nullptr;
}

//! The script's port on \a client, replacing a port that belongs to another client. Caller holds s_mutex.
MidiPort* portFor(MidiClient* client)
{
	if (s_port != nullptr && s_port->midiClient() == client) { return s_port; }
	// Reconfiguration: a new MIDI client gets a fresh port and the old one gets nothing more.
	delete s_port;
	delete s_processor;
	s_processor = new ScriptPortProcessor();
	s_port = new MidiPort(QString::fromLatin1(ScriptPortName), client, s_processor, nullptr, MidiPort::Mode::Output);
	// MidiPort's constructor does not apply its name argument; setName() is what names the port on the client.
	s_port->setName(QString::fromLatin1(ScriptPortName));
	return s_port;
}

ScriptMidiOut::Result count(ScriptMidiOut::Result result)
{
	if (result == ScriptMidiOut::Result::Sent) { s_sent.fetch_add(1, std::memory_order_relaxed); }
	else { s_refused.fetch_add(1, std::memory_order_relaxed); }
	return result;
}

ScriptMidiOut::Result sendLocked(int channel, int key, int velocity, bool noteOn)
{
	std::lock_guard<std::mutex> lock(s_mutex);
	MidiClient* client = resolveClient();
	if (client == nullptr) { return ScriptMidiOut::Result::NoClient; }
	MidiPort* out = portFor(client);
	const MidiEvent event(noteOn ? MidiNoteOn : MidiNoteOff, static_cast<int8_t>(channel),
		static_cast<int16_t>(key), static_cast<int16_t>(velocity));
	return client->sendFromNonAudioThread(event, out) ? ScriptMidiOut::Result::Sent : ScriptMidiOut::Result::Refused;
}

} // namespace

ScriptMidiOut::Result ScriptMidiOut::send(int channel, int key, int velocity, bool noteOn)
{
	if (!inRange(channel, key, velocity)) { return count(Result::OutOfRange); }
	return count(sendLocked(channel, key, velocity, noteOn));
}

ScriptMidiOut::Result ScriptMidiOut::sendReporting(int channel, int key, int velocity, bool noteOn,
	const std::function<void(const QString&)>& report)
{
	const Result result = send(channel, key, velocity, noteOn);
	if (result == Result::OutOfRange)
	{
		report(QStringLiteral("MIDI out refused: ch%1 key%2 vel%3 is outside channel 0-15, key 0-127, velocity 0-127")
				.arg(channel)
				.arg(key)
				.arg(velocity));
	}
	return result;
}

QString ScriptMidiOut::portName()
{
	return QString::fromLatin1(ScriptPortName);
}

MidiPort* ScriptMidiOut::port()
{
	std::lock_guard<std::mutex> lock(s_mutex);
	return s_port;
}

quint64 ScriptMidiOut::sentCount()
{
	return s_sent.load(std::memory_order_relaxed);
}

quint64 ScriptMidiOut::refusedCount()
{
	return s_refused.load(std::memory_order_relaxed);
}

void ScriptMidiOut::setClientForTest(MidiClient* client)
{
	std::lock_guard<std::mutex> lock(s_mutex);
	s_clientOverride = client;
}

} // namespace lmms
