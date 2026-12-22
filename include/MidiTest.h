/*
 * MidiTest.h - a MIDI client with no device behind it: input is injected and output is kept, for tests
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

#ifndef LMMS_MIDI_TEST_H
#define LMMS_MIDI_TEST_H

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include "MidiClient.h"
#include "MidiWinMMOutRouting.h"
#include "lmms_export.h"

namespace lmms
{

/*! What a machine without a MIDI device (or a rule against touching one) proves the MIDI paths with. It is a client with
 *  named ports, like ALSA's sequencer, WinMM and Core MIDI, but the ports are this object's own: nothing is opened, and
 *  nothing outside the process sees or sends an event. Chosen only by name (`audioengine/mididev`); the client that is
 *  tried when none is configured is never this one, and the settings dialog does not offer it.
 *
 *  Threads: the control thread owns the ports' subscriptions and injects; the audio thread and the MIDI clock's sender
 *  call processOutEvent(), which reads a published routing snapshot and writes a fixed ring - no lock, no allocation. */
class LMMS_EXPORT MidiTest : public MidiClient
{
public:
	//! How many sent messages are kept; older ones are gone.
	static constexpr std::uint32_t KeptMessages = 1024;

	struct Sent
	{
		std::uint32_t number = 0;  //!< 1 for the first message this client sent
		QString port;
		QByteArray bytes;
	};

	static QString name() { return QStringLiteral("Test (in-process, no device)"); }

	QStringList readablePorts() const override { return {QStringLiteral("Test keyboard"), QStringLiteral("Test surface")}; }
	QStringList writablePorts() const override { return {QStringLiteral("Test synth"), QStringLiteral("Test surface")}; }
	QString sourcePortName(const MidiEvent& event) const override;

	void processOutEvent(const MidiEvent& event, const TimePos& time, const MidiPort* port) override;
	void applyPortMode(MidiPort* port) override;
	void removePort(MidiPort* port) override;
	void subscribeReadablePort(MidiPort* port, const QString& dest, bool subscribe = true) override;
	void subscribeWritablePort(MidiPort* port, const QString& dest, bool subscribe = true) override;

	/*! Delivers @a bytes - whole messages, each with its status byte - as if the device on input @a port had sent them:
	 *  to MIDI learn, the retrospective capture and every engine port subscribed to it. How many messages were delivered;
	 *  -1, and nothing delivered, when @a port is no input of this client or @a bytes is not whole messages. */
	int inject(const QString& port, const QByteArray& bytes);

	//! The messages sent after number @a after, oldest first; those the ring no longer has are missing.
	std::vector<Sent> sentAfter(std::uint32_t after) const;
	//! How many messages were sent, kept or not.
	std::uint32_t sentCount() const noexcept { return m_sent.load(std::memory_order_acquire); }

private:
	//! The length of the message @a status begins, or 0 for one this client does not carry (a SysEx, a data byte).
	static int messageLength(unsigned char status);
	void deliver(int port, const unsigned char* message);
	void publishRouting();

	QMap<QString, QList<MidiPort*>> m_inputSubs;
	QMap<QString, QList<const MidiPort*>> m_outputSubs;
	MidiWinMMOutRouting m_routing;
	//! number << 32 | output port << 24 | the message's three bytes: one word, so a reader never sees half of one.
	std::array<std::atomic<std::uint64_t>, KeptMessages> m_ring{};
	std::atomic<std::uint32_t> m_sent{0};
};

} // namespace lmms

#endif // LMMS_MIDI_TEST_H
