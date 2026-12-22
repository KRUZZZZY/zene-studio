/*
 * MidiTest.cpp - a MIDI client with no device behind it (see the header)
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

#include "MidiTest.h"

#include <algorithm>
#include <utility>

#include "MidiClock.h"
#include "MidiLearn.h"
#include "MidiPort.h"
#include "MidiWinMMShortMessage.h"
#include "TimePos.h"

namespace lmms
{

namespace
{

//! Input @a index as an event's source: an address that lives as long as the program.
const void* sourceOf(int index)
{
	static constexpr std::array<int, 2> inputs{0, 1};
	return &inputs[static_cast<std::size_t>(index)];
}

MidiEvent eventOf(const unsigned char* message, const void* source)
{
	const auto type = static_cast<MidiEventTypes>(message[0] & 0xF0);
	const int channel = message[0] & 0x0F;
	if (type == MidiPitchBend) { return MidiEvent(type, channel, message[1] | (message[2] << 7), 0, source); }
	const bool one = type == MidiProgramChange || type == MidiChannelPressure;
	return MidiEvent(type, channel, message[1], one ? 0 : message[2], source);
}

} // namespace

QString MidiTest::sourcePortName(const MidiEvent& event) const
{
	const QStringList ports = readablePorts();
	for (int i = 0; i < ports.size(); ++i)
	{
		if (event.sourcePort() == sourceOf(i)) { return ports.at(i); }
	}
	return MidiClient::sourcePortName(event);
}

void MidiTest::processOutEvent(const MidiEvent& event, const TimePos&, const MidiPort* port)
{
	if (event.sysExData() != nullptr) { return; }
	const std::uint64_t message = winmmShortMessage(event) & 0xFFFFFFu;
	m_routing.forEachDevice(port, [this, message](const MidiWinMMOutRoute& route) {
		const std::uint32_t number = m_sent.fetch_add(1, std::memory_order_acq_rel) + 1;
		m_ring[number % KeptMessages].store(std::uint64_t{number} << 32 | std::uint64_t{route.device} << 24 | message,
			std::memory_order_release);
	});
}

void MidiTest::applyPortMode(MidiPort* port)
{
	if (!port->isInputEnabled())
	{
		for (QList<MidiPort*>& ports : m_inputSubs) { ports.removeAll(port); }
	}
	if (port->isOutputEnabled()) { return; }
	for (QList<const MidiPort*>& ports : m_outputSubs) { ports.removeAll(port); }
	publishRouting();
}

void MidiTest::removePort(MidiPort* port)
{
	for (QList<MidiPort*>& ports : m_inputSubs) { ports.removeAll(port); }
	for (QList<const MidiPort*>& ports : m_outputSubs) { ports.removeAll(port); }
	publishRouting();
	MidiClient::removePort(port);
}

void MidiTest::subscribeReadablePort(MidiPort* port, const QString& dest, bool subscribe)
{
	if (subscribe && !port->isInputEnabled()) { return; }
	m_inputSubs[dest].removeAll(port);
	if (subscribe) { m_inputSubs[dest].push_back(port); }
}

void MidiTest::subscribeWritablePort(MidiPort* port, const QString& dest, bool subscribe)
{
	if (subscribe && !port->isOutputEnabled()) { return; }
	m_outputSubs[dest].removeAll(port);
	if (subscribe) { m_outputSubs[dest].push_back(port); }
	publishRouting();
}

void MidiTest::publishRouting()
{
	std::vector<std::pair<QString, std::uintptr_t>> outputs;
	const QStringList ports = writablePorts();
	for (int i = 0; i < ports.size(); ++i) { outputs.emplace_back(ports.at(i), static_cast<std::uintptr_t>(i)); }
	m_routing.publish(MidiWinMMOutRouting::buildRoutes(outputs, m_outputSubs));
}

int MidiTest::messageLength(unsigned char status)
{
	if (status < 0x80) { return 0; }
	if (status >= 0xF8) { return 1; }                    // system real-time: the clock and its transport
	if (status >= 0xF0) { return status == 0xF2 ? 3 : 0; }  // of the system-common ones, the song position
	const int type = status & 0xF0;
	return type == MidiProgramChange || type == MidiChannelPressure ? 2 : 3;
}

int MidiTest::inject(const QString& port, const QByteArray& bytes)
{
	const int input = static_cast<int>(readablePorts().indexOf(port));
	if (input < 0) { return -1; }
	const auto* data = reinterpret_cast<const unsigned char*>(bytes.constData());
	std::vector<const unsigned char*> messages;
	for (int at = 0; at < bytes.size();)
	{
		const int length = messageLength(data[at]);
		const bool whole = length > 0 && at + length <= bytes.size()
			&& std::none_of(data + at + 1, data + at + length, [](unsigned char byte) { return byte >= 0x80; });
		if (!whole) { return -1; }
		messages.push_back(data + at);
		at += length;
	}
	for (const unsigned char* message : messages) { deliver(input, message); }
	return static_cast<int>(messages.size());
}

void MidiTest::deliver(int port, const unsigned char* message)
{
	const QString name = readablePorts().at(port);
	if (message[0] >= 0xF0)
	{
		const quint32 position = message[0] == 0xF2 ? static_cast<quint32>(message[1] | (message[2] << 7)) : 0;
		MidiClock::instance()->handleInputMessage(midiClockMessageOfByte(message[0]), position, MidiClock::nowNs(), name);
		return;
	}
	const MidiEvent event = eventOf(message, sourceOf(port));
	// The order of every named-port client (MidiAlsaSeq::run): learn and the capture see it first, then its subscribers.
	MidiLearn::instance()->handleMidiEvent(event);
	if (m_retroCapture.isArmed()) { m_retroCapture.capture(event, RetroMidiCapture::publishedTick()); }
	const QList<MidiPort*> subscribers = m_inputSubs.value(name);  // a copy: a subscriber may unsubscribe itself
	for (MidiPort* subscriber : subscribers) { subscriber->processInEvent(event); }
}

std::vector<MidiTest::Sent> MidiTest::sentAfter(std::uint32_t after) const
{
	const std::uint32_t last = sentCount();
	const std::uint32_t oldest = last > KeptMessages ? last - KeptMessages : 0;
	const QStringList ports = writablePorts();
	std::vector<Sent> sent;
	for (std::uint32_t number = std::max(after, oldest) + 1; number <= last; ++number)
	{
		const std::uint64_t word = m_ring[number % KeptMessages].load(std::memory_order_acquire);
		if (word >> 32 != number) { continue; }  // being written, or already overwritten
		QByteArray bytes;
		const auto status = static_cast<unsigned char>(word & 0xFF);
		for (int i = 0; i < std::max(1, messageLength(status)); ++i) { bytes.append(static_cast<char>(word >> (8 * i) & 0xFF)); }
		sent.push_back({number, ports.value(static_cast<int>(word >> 24 & 0xFF)), bytes});
	}
	return sent;
}

} // namespace lmms
