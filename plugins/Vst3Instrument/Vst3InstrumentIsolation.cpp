/*
 * Vst3InstrumentIsolation.cpp - the instrument's out-of-process half (Q050-265.1)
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! WHY THIS IS A SEPARATE TRANSLATION UNIT. The isolation half of the instrument
 *  host - the invokables `oop.*` drives, and the client that carries this
 *  instance's audio - is a self-contained seam: it starts and stops a process,
 *  moves a state chunk and a parameter id list into it, and reads a period back.
 *  Keeping it beside the host's own rendering code put
 *  `Vst3Instrument.cpp` over the 500-line file ratchet the rest of the tree
 *  keeps, and the seam is real rather than arithmetic: everything here is
 *  GUI-thread code that runs when the mode changes, plus one accessor the audio
 *  thread's branch reads. Nothing in this file is on the audio thread except
 *  `hostingState()`/`hostingProcessId()`, which are plain reads of an atomic flag
 *  and of the QProcess's pid.
 *
 *  The transport itself is include/Vst3ClientLink.h; the host side of it is
 *  plugins/Vst3Effect/Vst3ClientHost.cpp, shared with the effect host.
 */

#include "Vst3Instrument.h"

#include <algorithm>
#include <cstdint>
#include <vector>

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "AudioEngine.h"
#include "Engine.h"
#include "Song.h"
#include "Vst3ClientLink.h"

namespace lmms
{

auto Vst3Instrument::hostingState() const -> QString
{
	if (!m_isolated) { return QStringLiteral("in-process"); }
	return m_client.isRunning() ? QStringLiteral("separate-process")
		: QStringLiteral("separate-process-exited");
}

auto Vst3Instrument::hostingProcessId() const -> qint64
{
	return m_client.processId();
}

auto Vst3Instrument::startClient() -> bool
{
	if (!m_plugin.isLoaded()) { return false; }
	auto* engine = Engine::audioEngine();
	if (engine == nullptr) { return false; }

	const auto inChannels = static_cast<int>(audioPorts().in().channelCount());
	const auto outChannels = static_cast<int>(audioPorts().out().channelCount());
	std::vector<std::uint32_t> ids;
	ids.reserve(m_plugin.parameters().size());
	for (const auto& descriptor : m_plugin.parameters()) { ids.push_back(descriptor.id); }

	QByteArray componentState;
	QByteArray controllerState;
	if (!m_plugin.saveState(&componentState, &controllerState))
	{
		qWarning() << "VST3: the instrument's state could not be read; the client starts with its defaults";
	}

	QString error;
	if (!m_client.start(m_modulePath, m_classId, engine->outputSampleRate(), engine->framesPerPeriod(),
			inChannels, std::max(1, outChannels), ids, componentState, controllerState,
			displayName(), &error))
	{
		qWarning() << "VST3: the isolated client could not be started:" << error;
		return false;
	}

	// Sized on the GUI thread, inside the admission gate, so the audio thread
	// only ever reads them.
	m_clientParameters.assign(m_plugin.parameters().size(), 0.f);
	m_periodEvents.assign(vst3::link::kMaxMidiEventsPerSlot, vst3::link::MidiEvent{});
	m_clientOutputEvents.assign(vst3::link::kMaxMidiEventsPerSlot, vst3::link::MidiEvent{});
	m_pendingMidi.reset();
	return true;
}

auto Vst3Instrument::restartClient() -> bool
{
	if (!m_isolated) { return false; }
	m_processGate.beginReconfigure();
	const bool started = startClient();
	m_processGate.endReconfigure();
	cacheLatency();
	return started;
}

bool Vst3Instrument::setHostingMode(bool separate)
{
	if (separate == m_isolated) { return false; }

	// The audio thread must not be inside processImpl() while the client's
	// segments are created or freed: the admission gate re-prepare uses.
	m_processGate.beginReconfigure();
	bool changed = true;
	if (separate)
	{
		changed = startClient();
		m_isolated = changed;
	}
	else
	{
		m_client.stop();
		m_isolated = false;
		m_pendingMidi.reset();
	}
	m_processGate.endReconfigure();
	cacheLatency();
	return changed;
}

void Vst3Instrument::reloadPlugin()
{
	if (!m_isolated)
	{
		reprepare();
		return;
	}
	restartClient();
}

auto Vst3Instrument::drainPeriodEvents() -> int
{
	int events = 0;
	vst3::MidiEventIn midi;
	while (events < static_cast<int>(m_periodEvents.size()) && m_pendingMidi.pop(&midi))
	{
		vst3::link::MidiEvent& event = m_periodEvents[static_cast<std::size_t>(events)];
		event.type = midi.type;
		event.channel = midi.channel;
		event.data0 = midi.data0;
		event.data1 = midi.data1;
		event.frameOffset = midi.frameOffset;
		++events;
	}
	return events;
}

auto Vst3Instrument::snapshotClientParameters() -> int
{
	const auto& descriptors = m_plugin.parameters();
	const auto count = std::min<std::size_t>(descriptors.size(), m_clientParameters.size());
	for (std::size_t index = 0; index < count; ++index)
	{
		m_clientParameters[index] = m_plugin.paramNormalized(descriptors[index].id);
	}
	return static_cast<int>(count);
}

/*! The isolated half of forwardOutputEvents(): the client carried its plug-in's
 *  own output events with the period it answered, so they leave here with the
 *  frame offsets they had in the block being rendered - the same port, the same
 *  timing, and nothing forwarded twice (the transport hands a period's events
 *  over once). Audio thread: copies out of the slot, bounded by the buffer
 *  startClient() sized. */
void Vst3Instrument::forwardIsolatedOutputEvents()
{
	if (instrumentTrack() == nullptr) { return; }
	const int count = m_client.takeOutputEvents(m_clientOutputEvents.data(),
		static_cast<int>(m_clientOutputEvents.size()));
	for (int index = 0; index < count; ++index)
	{
		const vst3::link::MidiEvent& event = m_clientOutputEvents[static_cast<std::size_t>(index)];
		forwardEvent(event.type, event.channel, event.data0, event.data1, event.frameOffset);
	}
}

void Vst3Instrument::processIsolated(PlanarBufferView<const float, DynamicChannelCount> in,
	PlanarBufferView<float, DynamicChannelCount> out, int frames)
{
	// The notes, the parameter values and the transport ride with the period; the
	// client answers one period behind. A client that is gone leaves silence,
	// never a note that hangs and never a crash in this process.
	const int events = drainPeriodEvents();
	const int count = snapshotClientParameters();
	auto* song = Engine::getSong();
	m_client.process(in.channels() > 0 ? in.data() : nullptr, out.data(),
		static_cast<int>(in.channels()), static_cast<int>(out.channels()), frames,
		m_clientParameters.data(), count, m_periodEvents.data(), events,
		song != nullptr ? song->getTempo() : 0.0, song != nullptr && song->isPlaying());
	// A MIDI-generating plug-in (arpeggiator, sequencer) writes its notes into the
	// block the client answers; they are this period's notes out, not a later one's.
	forwardIsolatedOutputEvents();
}

auto Vst3Instrument::hostingReport() const -> QString
{
	QJsonObject report;
	report.insert(QStringLiteral("state"), hostingState());
	report.insert(QStringLiteral("process_id"), static_cast<double>(m_client.processId()));
	report.insert(QStringLiteral("latency_frames"), m_client.latencyFrames());
	report.insert(QStringLiteral("overruns"), static_cast<int>(m_client.overruns()));
	// Q050-265.1 round 3: the events the client's plug-in produced that did not fit a
	// period's slot - a lost note is visible here instead of silent (see the manual).
	report.insert(QStringLiteral("output_events_dropped"),
		static_cast<double>(m_client.outputEventsDropped()));
	report.insert(QStringLiteral("error"), m_client.lastError());

	std::vector<float> values;
	if (m_client.clientParameters(&values))
	{
		QJsonArray parameters;
		const auto& descriptors = m_plugin.parameters();
		for (std::size_t index = 0; index < values.size() && index < descriptors.size(); ++index)
		{
			QJsonObject parameter;
			parameter.insert(QStringLiteral("id"), static_cast<double>(descriptors[index].id));
			parameter.insert(QStringLiteral("value"), values[index]);
			parameters.append(parameter);
		}
		report.insert(QStringLiteral("parameters"), parameters);
	}
	return QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Compact));
}

} // namespace lmms
