/*
 * ControlCommandsMidiTest.cpp - midi.test_inject / midi.test_sent, the two ends of the test MIDI client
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

#include <QJsonArray>

#include "AudioEngine.h"
#include "ControlCommandDef.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "MidiTest.h"

namespace lmms
{

using namespace control;

namespace
{

//! The running client when it is the test one; else null with @a error saying how to get it.
MidiTest* testClient(ControlResult* error)
{
	auto* client = Engine::audioEngine() != nullptr ? dynamic_cast<MidiTest*>(Engine::audioEngine()->midiClient()) : nullptr;
	if (client == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("this instance does not run the test MIDI client: "
			"start it with audioengine/mididev set to \"%1\"").arg(MidiTest::name()));
	}
	return client;
}

ControlResult inject(const QJsonObject& args)
{
	ControlResult error;
	MidiTest* client = testClient(&error);
	if (client == nullptr) { return error; }
	const QString port = args.value(QStringLiteral("port")).toString(client->readablePorts().constFirst());
	QByteArray bytes;
	const QJsonArray given = args.value(QStringLiteral("bytes")).toArray();
	for (const QJsonValue& byte : given)
	{
		const int value = byte.toInt(-1);
		if (value < 0 || value > 255) { return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("a byte is 0 to 255")); }
		bytes.append(static_cast<char>(value));
	}
	const int delivered = client->inject(port, bytes);
	if (delivered < 1)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'port' is one of %1, and 'bytes' whole messages, each "
			"with its status byte (no SysEx)").arg(client->readablePorts().join(QStringLiteral(", "))));
	}
	return ControlResult::success({{QStringLiteral("port"), port}, {QStringLiteral("messages"), delivered}});
}

ControlResult sent(const QJsonObject& args)
{
	ControlResult error;
	MidiTest* client = testClient(&error);
	if (client == nullptr) { return error; }
	const QString port = args.value(QStringLiteral("port")).toString();
	QJsonArray messages;
	for (const MidiTest::Sent& message : client->sentAfter(static_cast<std::uint32_t>(args.value(QStringLiteral("after")).toInt(0))))
	{
		if (!port.isEmpty() && message.port != port) { continue; }
		QJsonArray bytes;
		for (const char byte : message.bytes) { bytes.append(static_cast<int>(static_cast<unsigned char>(byte))); }
		messages.append(QJsonObject{{QStringLiteral("number"), static_cast<double>(message.number)},
			{QStringLiteral("port"), message.port}, {QStringLiteral("bytes"), bytes}});
	}
	return ControlResult::success({{QStringLiteral("messages"), messages}, {QStringLiteral("count"), messages.size()},
		{QStringLiteral("sent"), static_cast<double>(client->sentCount())}});
}

} // namespace

void registerMidiTestCommands(ControlRegistry& registry)
{
	const QJsonObject bytes{{QStringLiteral("type"), QStringLiteral("array")},
		{QStringLiteral("items"), integerProperty(0, 255)}};
	defineCommandWithSchema(registry, QStringLiteral("midi.test_inject"), QStringLiteral("For tests, with the test MIDI client only "
		"(audioengine/mididev \"%1\"; refused under any other): deliver `bytes` - one or more whole MIDI messages, each with its status "
		"byte, no SysEx - as if the device on input `port` (midi.device_list `readable`; default the first) had sent them. MIDI learn, "
		"the retrospective capture, the clock and every engine port subscribed to that input see them as they see a device's. "
		"`messages` says how many there were.").arg(MidiTest::name()),
		objectSchema({{QStringLiteral("port"), stringProperty()}, {QStringLiteral("bytes"), bytes}}, {QStringLiteral("bytes")}), false, inject);
	defineCommandWithSchema(registry, QStringLiteral("midi.test_sent"), QStringLiteral("For tests, with the test MIDI client only: the "
		"messages the engine sent, oldest first, each with its `number` (1 is the first), output `port` and `bytes`. `after` leaves out "
		"those up to that number and `port` those of other outputs; `sent` counts every message, and the last %1 are kept.")
		.arg(MidiTest::KeptMessages),
		objectSchema({{QStringLiteral("port"), stringProperty()}, {QStringLiteral("after"), integerProperty()}}), false, sent);
}

} // namespace lmms
