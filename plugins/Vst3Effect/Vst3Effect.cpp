/*
 * Vst3Effect.cpp - native VST3 effect host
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

#include "Vst3Effect.h"

#include "EffectChain.h"
#include "SidechainInputs.h"

#include <algorithm>
#include <exception>
#include <memory>

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "Engine.h"
#include "OutOfProcessHosting.h"
#include "HostedTrackChannels.h"
#include "LmmsCommonMacros.h"
#include "PluginInstantiationFailure.h"
#include "Song.h"
#include "Vst3EffectControls.h"
#include "Vst3SubPluginFeatures.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT vst3effect_plugin_descriptor =
{
	LMMS_STRINGIFY(PLUGIN_NAME),
	"VST3",
	QT_TRANSLATE_NOOP("PluginBrowser", "native VST3 effect host"),
	"LMMS contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	new Vst3SubPluginFeatures(Plugin::Type::Effect)
};

// The module entry point PluginFactory requires of every plug-in library (src/core/PluginFactory.cpp,
// loadPluginDescriptor). Without it the factory recorded this module as "not a plug-in", so no VST3
// effect could be added to a chain - only tests that construct the class directly ever ran one. A class
// that did not load answers nullptr, so the chain keeps a saved one as its placeholder (DummyEffect, which
// writes the saved state back) instead of a pass-through that would drop that state on the next save.
PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	try
	{
		auto effect = std::make_unique<Vst3Effect>(parent,
			static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
		return effect->plugin()->isLoaded() ? effect.release() : nullptr;
	}
	catch (const std::exception& error)
	{
		// A throw must not cross the extern "C" boundary.
		qCritical() << "VST3 effect could not be created:" << error.what();
		pluginload::noteInstantiationFailure(QStringLiteral("the VST3 effect could not be created: %1")
			.arg(QString::fromUtf8(error.what())));
		return nullptr;
	}
}

}

Vst3Effect::Vst3Effect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: AudioPluginExt<Effect, Vst3EffectAudioPortsSettings>(
			&vst3effect_plugin_descriptor, parent, key)
{
	const auto modulePath = key != nullptr ? key->attributes.value("file") : QString{};
	const auto classId = key != nullptr ? key->attributes.value("class") : QString{};
	m_modulePath = modulePath;
	m_classId = classId;

	QString error;
	if (!m_plugin.load(modulePath, classId, &error))
	{
		qWarning() << "VST3: could not load" << modulePath << classId << ":" << error;
		pluginload::noteInstantiationFailure(error);
	}
	else
	{
		const auto& layout = m_plugin.busLayout();
		// The transport is dynamic, but starting with the plug-in's own channel
		// counts means the common case never needs a re-configuration.
		const auto mainInputs = std::max<ch_cnt_t>(1, static_cast<ch_cnt_t>(layout.inputs));
		const auto mainOutputs = std::max<ch_cnt_t>(1, static_cast<ch_cnt_t>(layout.outputs));
		audioPorts().setAllChannelCounts(hostedTrackChannels(mainInputs, mainOutputs), mainInputs, mainOutputs);

		if (auto* engine = Engine::audioEngine())
		{
			// A refused preparation is reported, not left as a silent effect (cluster stress-2).
			if (!m_plugin.prepare(engine->outputSampleRate(), engine->framesPerPeriod(), &error))
			{
				qWarning() << "VST3:" << modulePath << classId << "could not be prepared:" << error;
			}
		}
		cacheLatency();
		// The report may come from any thread (the plug-in's processing thread included), so the
		// callback only raises a flag: cacheLatency() reads the plug-in and walks the chain, which may
		// log, and neither is real-time safe. Vst3EffectControls::poll() applies it on the GUI thread.
		m_plugin.setLatencyChangedCallback([this] { m_latencyChanged.store(true, std::memory_order_relaxed); });
	}

	// The controls must exist even for a failed load: the effect chain and the
	// .mmp serialization code expect a valid EffectControls instance.
	m_controls = std::make_unique<Vst3EffectControls>(this);
}

Vst3Effect::~Vst3Effect()
{
	// The flag the callback raises goes before the object it is raised on, exactly as Vst3Instrument's
	// destructor does: a plug-in torn down after this may still report kLatencyChanged.
	m_plugin.setLatencyChangedCallback(nullptr);
	// The client goes last: its destructor stops the process and frees the segments, and the audio
	// thread can no longer be inside processImpl() once this object is being destroyed.
}

auto Vst3Effect::hostingState() const -> QString
{
	if (!m_isolated) { return QStringLiteral("in-process"); }
	return m_client.isRunning() ? QStringLiteral("separate-process")
		: QStringLiteral("separate-process-exited");
}

auto Vst3Effect::hostingProcessId() const -> qint64
{
	return m_client.processId();
}

auto Vst3Effect::startClient() -> bool
{
	if (!m_plugin.isLoaded())
	{
		qWarning() << "VST3: the instance cannot be isolated: its plug-in did not load";
		return false;
	}
	auto* engine = Engine::audioEngine();
	if (engine == nullptr)
	{
		qWarning() << "VST3: the instance cannot be isolated without an audio engine";
		return false;
	}

	const auto inChannels = static_cast<int>(audioPorts().in().channelCount());
	const auto outChannels = static_cast<int>(audioPorts().out().channelCount());
	std::vector<std::uint32_t> ids;
	ids.reserve(m_plugin.parameters().size());
	for (const auto& descriptor : m_plugin.parameters()) { ids.push_back(descriptor.id); }

	// The state the client starts from is the state the project has: the local
	// instance is where loadSettings() puts it, so isolation never changes what a
	// user hears from a save/reload - only which process computes it.
	QByteArray componentState;
	QByteArray controllerState;
	if (!m_plugin.saveState(&componentState, &controllerState))
	{
		qWarning() << "VST3: the plug-in's state could not be read; the client starts with its defaults";
	}

	QString error;
	if (!m_client.start(m_modulePath, m_classId, engine->outputSampleRate(), engine->framesPerPeriod(),
			inChannels, std::max(1, outChannels), ids, componentState, controllerState,
			displayName(), &error))
	{
		qWarning() << "VST3: the isolated client could not be started:" << error;
		return false;
	}

	// Sized here (GUI thread) so the audio thread only ever reads it.
	m_clientParameters.assign(m_plugin.parameters().size(), 0.f);
	return true;
}

auto Vst3Effect::restartClient() -> bool
{
	if (!m_isolated) { return false; }
	m_processGate.beginReconfigure();
	const bool started = startClient();
	m_processGate.endReconfigure();
	cacheLatency();
	return started;
}

bool Vst3Effect::setHostingMode(bool separate)
{
	if (separate == m_isolated) { return false; }

	// The audio thread must not be inside processImpl() while the client's
	// segments are created, or freed: the admission gate re-prepare already uses.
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
	}
	m_processGate.endReconfigure();
	cacheLatency();
	return changed;
}

void Vst3Effect::reloadPlugin()
{
	if (!m_isolated)
	{
		reprepare();
		return;
	}
	restartClient();
}

auto Vst3Effect::hostingReport() const -> QString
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

void Vst3Effect::refreshLatencyIfChanged()
{
	if (!m_latencyChanged.exchange(false, std::memory_order_relaxed)) { return; }
	cacheLatency();
}

bool Vst3Effect::openNativeEditor(QString* error)
{
	m_plugin.setEditorScale(deviceOptions().editorScale);  // 0.5.0 MX-094, as ClapEffect does
	return m_editor.open(gui::PluginNativeEditor::Hooks{
		[this](void* parent, QString* why) { return m_plugin.openEditor(parent, why); },
		[this] { m_plugin.closeEditor(); },
		[this](int* width, int* height) { m_plugin.editorSize(width, height); }}, displayName(), error, gui::PluginNativeEditor::Owner{this, nullptr});
}

void Vst3Effect::closeNativeEditor()
{
	m_editor.close();
}

bool Vst3Effect::nativeEditorOpen() const
{
	return m_editor.isOpen();
}

auto Vst3Effect::controls() -> EffectControls* { return m_controls.get(); }

void Vst3Effect::reprepare()
{
	m_processGate.beginReconfigure();
#ifdef LMMS_TESTING
	if (m_reprepareTestHook != nullptr) { m_reprepareTestHook(m_reprepareTestContext); }
#endif
	if (auto* engine = Engine::audioEngine())
	{
		QString error;
		if (!m_plugin.prepare(engine->outputSampleRate(), engine->framesPerPeriod(), &error))
		{
			qWarning() << "VST3: re-prepare failed:" << error;
		}
	}
	m_needsReprepare.store(false, std::memory_order_relaxed);
	if (m_isolated)
	{
		// A sample-rate or block-size change invalidates the client's prepared
		// geometry: a fresh client is prepared for the new one, with the state.
		startClient();
	}
	cacheLatency();
	m_processGate.endReconfigure();
}

void Vst3Effect::cacheLatency()
{
	// The plug-in's unsigned report, bounded as an override is (DeviceOptions), so a garbage value can never wrap
	// into a negative delay (review r4 L20 #14).
	std::uint32_t latency = std::min<std::uint32_t>(m_plugin.latency(), DeviceOptions::MaxLatencyOverride);
	if (m_isolated)
	{
		// The isolated path hands the chain ONE PERIOD later than the plug-in
		// computes it (the double-buffered link), plus whatever the plug-in
		// reports itself. Reporting it is what keeps the rest of the chain in
		// time; a client that is not running still owns the same one period, so
		// a crash does not re-align (and audibly shift) everything around it.
		const int clientReported = m_client.latencyFrames();
		const int framesPerPeriod = Engine::audioEngine() != nullptr
			? static_cast<int>(Engine::audioEngine()->framesPerPeriod()) : 0;
		const std::uint32_t pipeline = static_cast<std::uint32_t>(
			clientReported > 0 ? clientReported : static_cast<int>(latency) + framesPerPeriod);
		latency = std::min<std::uint32_t>(pipeline, DeviceOptions::MaxLatencyOverride);
	}
	m_latencyFrames.store(m_plugin.isPrepared() ? static_cast<int>(latency) : 0, std::memory_order_relaxed);
	m_tailFrames.store(m_plugin.isPrepared() ? m_plugin.tail() : 0, std::memory_order_relaxed);
	if (EffectChain* chain = effectChain()) { chain->refreshLatency(); }
}

namespace
{

//! A plug-in that cannot run hands the chain its dry signal and silence past it, not whatever the output
//! buffer last held (round 6: a failed or unprepared plug-in replayed its last block, or muted the channel).
void passThrough(PlanarBufferView<const float, DynamicChannelCount> in,
	PlanarBufferView<float, DynamicChannelCount> out, int sideChainChannel)
{
	const auto dry = dryMixChannels(in.channels(), out.channels(), sideChainChannel);
	const auto frames = std::min(in.frames(), out.frames());
	for (ch_cnt_t c = 0; c < out.channels(); ++c)
	{
		std::fill_n(out.bufferPtr(c), out.frames(), 0.f);
		if (c < dry) { std::copy_n(in.bufferPtr(c), frames, out.bufferPtr(c)); }
	}
}

} // namespace

auto Vst3Effect::processImpl(PlanarBufferView<const float, DynamicChannelCount> in,
		PlanarBufferView<float, DynamicChannelCount> out) -> lmms::ProcessStatus
{
	if (!m_processGate.tryEnterAudioProcess())
	{
		passThrough(in, out, busLayout().sideChainChannel);
		return lmms::ProcessStatus::Continue;
	}

	if (!m_plugin.isPrepared())
	{
		// Either the plug-in failed to load or the sample rate changed. Do the
		// actual re-configuration on the GUI thread, this path only records it.
		m_needsReprepare.store(true, std::memory_order_relaxed);
		passThrough(in, out, busLayout().sideChainChannel);
		m_processGate.leaveAudioProcess();
		return lmms::ProcessStatus::Continue;
	}

	if (auto* song = Engine::getSong())
	{
		m_plugin.setTempo(song->getTempo());
		m_plugin.setTransportPlaying(song->isPlaying());
	}

	const auto frames = static_cast<int>(std::min(in.frames(), out.frames()));
	// E9: the plug-in's sidechain bus hears the mixer's sidechain send, when this channel has one.
	std::array<const float*, MaxHostedInputChannels> inputs{};
	const float* const* fed = sidechainInputs(in.data(), static_cast<int>(in.channels()), sidechainBuffer(),
		busLayout().sideChainChannel, inputs);
	if (m_isolated)
	{
		// The audio runs in the client process. Every parameter value is published
		// with the period (HostedPlugin::paramNormalized() is lock free and safe
		// from this thread), and the client answers one period behind; a client
		// that is gone leaves silence, never stale audio and never a crash here.
		const auto& descriptors = m_plugin.parameters();
		const auto count = std::min<std::size_t>(descriptors.size(), m_clientParameters.size());
		for (std::size_t index = 0; index < count; ++index)
		{
			m_clientParameters[index] = m_plugin.paramNormalized(descriptors[index].id);
		}
		auto* song = Engine::getSong();
		m_client.process(fed, out.data(), static_cast<int>(in.channels()), static_cast<int>(out.channels()), frames,
			m_clientParameters.data(), static_cast<int>(count), nullptr, 0,
			song != nullptr ? song->getTempo() : 0.0, song != nullptr && song->isPlaying());
	}
	else
	{
		m_plugin.process(fed, out.data(),
			static_cast<int>(in.channels()), static_cast<int>(out.channels()), frames);
	}

	// AudioPlugin's contract: processImpl is responsible for the wet/dry mix.
	// The plug-in wrote wet output into `out`, `in` still holds the dry signal.
	const auto wet = wetLevel();
	const auto dry = dryLevel();
	const auto mixChannels = dryMixChannels(in.channels(), out.channels(), busLayout().sideChainChannel);
	for (ch_cnt_t c = 0; c < mixChannels; ++c)
	{
		auto* outChannel = out.bufferPtr(c);
		const auto* inChannel = in.bufferPtr(c);
		for (int f = 0; f < frames; ++f)
		{
			outChannel[f] = dry * inChannel[f] + wet * outChannel[f];
		}
	}

	m_processGate.leaveAudioProcess();
	return lmms::ProcessStatus::Continue;
}

} // namespace lmms
