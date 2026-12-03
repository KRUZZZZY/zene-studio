/*
 * Vst3Effect.h - native VST3 effect host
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

#ifndef LMMS_VST3_EFFECT_H
#define LMMS_VST3_EFFECT_H

#include <memory>
#include <vector>

#include "AudioPlugin.h"
#include "Vst3ClientHost.h"
#include "Vst3Host.h"
#include "PluginNativeEditor.h"

namespace lmms
{

class Vst3EffectControls;

//! VST3 effects are always fed through the non-interleaved multi-channel
//! transport of AudioPorts, with a dynamic number of channels on both sides.
inline constexpr AudioPortsSettings Vst3EffectAudioPortsSettings{
	.kind = AudioDataKind::F32,
	.interleaved = false,
	.inputs = DynamicChannelCount,
	.outputs = DynamicChannelCount,
	.inplace = false,
	.buffered = false};

class Vst3Effect : public AudioPluginExt<Effect, Vst3EffectAudioPortsSettings>
{
	Q_OBJECT
public:
	Vst3Effect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~Vst3Effect() override;
	QString unavailableReason() const override { return m_plugin.isLoaded() ? QString() : QStringLiteral("the VST3 module or class was not found or could not be loaded"); }

	auto controls() -> EffectControls* override;

	auto vst3Controls() -> Vst3EffectControls* { return m_controls.get(); }
	auto plugin() -> vst3::HostedPlugin* { return &m_plugin; }

	// ---- out-of-process hosting (Q050-265.1) ------------------------------
	//! Whether this INSTANCE runs its audio in a client process of its own.
	//! Persisted as the `separateprocess` attribute of the effect's element, so
	//! the choice travels with the project exactly as the plug-in's own state does.
	auto isolated() const -> bool { return m_isolated; }
	//! The invokable convention of include/OutOfProcessHosting.h, so `oop.set_mode`,
	//! `oop.restart` and `oop.get_state` drive and read this instance unchanged.
	Q_INVOKABLE QString hostingState() const;
	Q_INVOKABLE qint64 hostingProcessId() const;
	//! Chooses the mode; returns whether it CHANGED (a refused start changes nothing).
	Q_INVOKABLE bool setHostingMode(bool separate);
	//! Re-hosts the instance in a fresh client process, restoring its state.
	Q_INVOKABLE void reloadPlugin();
	//! The client's own account (pid, state, latency, the parameter values the
	//! isolated instance ended up with) as a compact JSON object, for
	//! `oop.get_state`'s read-back. Empty when the instance is in-process.
	Q_INVOKABLE QString hostingReport() const;

	//! GUI thread: stops the client and starts a fresh one with the current
	//! geometry and the plug-in's state. The restart path of `oop.restart`.
	auto restartClient() -> bool;

	//! R4.4: the plug-in's own editor, in its own window (PluginNativeEditor + Vst3EditorSession).
	bool openNativeEditor(QString* error) override;
	void closeNativeEditor() override;
	bool nativeEditorOpen() const override;

	//! GUI thread: re-create the processing setup, e.g. after a sample rate
	//! change. Not real-time safe, never call from the audio thread.
	void reprepare();

	//! GUI thread: re-read the plug-in's latency and let the owning chain re-align when the plug-in
	//! reported kLatencyChanged. The callback that hears the report may run on the plug-in's own
	//! thread, including the audio thread, so it only raises the flag this polls (BUGS 11.34, as
	//! Vst3Instrument does). Not real-time safe, never call from the audio thread.
	void refreshLatencyIfChanged();

#ifdef LMMS_TESTING
	//! Test-only pause point after admission closes, so wrapper processing can be driven during re-prepare.
	using ReprepareTestHook = void (*)(void*);
	void setReprepareTestHook(ReprepareTestHook hook, void* context) noexcept
	{
		m_reprepareTestHook = hook;
		m_reprepareTestContext = context;
	}

	//! Test-only bus layout (cluster new-p8-263). The wet/dry mix is decided by the plug-in's own
	//! buses, and the SDK's test effect declares one stereo port pair with no auxiliary input, so a
	//! test that needs the layout of a plug-in with a side-chain (a mono main port, the key bus at
	//! flattened channel 1) reports it here. Only the layout the effect reads is substituted; the
	//! plug-in call and the wet/dry mix stay the product's own.
	void setBusLayoutForTest(const vst3::BusLayout& layout) noexcept
	{
		m_busLayoutForTest = layout;
		m_hasBusLayoutForTest = true;
	}
#endif

	//! BUGS 11.34: the latency the plug-in reported after its last successful prepare, so the
	//! effect chain's delay compensation sees it (read on the control thread).
	int latencyFrames() const override { return m_latencyFrames.load(std::memory_order_relaxed); }
	//! E6: the tail the plug-in declared after its last prepare, so silence does not cut it.
	int tailFrames() const override { return m_tailFrames.load(std::memory_order_relaxed); }

	//! Set from the audio thread when the plug-in is not prepared, polled by
	//! Vst3EffectControls on the GUI thread.
	auto needsReprepare() const -> bool
	{
		return m_needsReprepare.load(std::memory_order_relaxed);
	}

protected:
	auto processImpl(PlanarBufferView<const float, DynamicChannelCount> in,
		PlanarBufferView<float, DynamicChannelCount> out) -> lmms::ProcessStatus override;

private:
	//! The bus layout the effect reads: the plug-in's own, or the one a test reported (LMMS_TESTING).
	//! Audio thread: a flag test and a reference, never an allocation.
	auto busLayout() const -> const vst3::BusLayout&
	{
#ifdef LMMS_TESTING
		if (m_hasBusLayoutForTest) { return m_busLayoutForTest; }
#endif
		return m_plugin.busLayout();
	}

	//! GUI thread: starts a client for the current geometry and state; false and
	//! *why set when it could not be started (the instance then stays where it was).
	auto startClient() -> bool;

	vst3::AudioProcessGate m_processGate;
	vst3::HostedPlugin m_plugin;
	//! The client half of this instance. Declared after m_plugin: it is stopped
	//! (and its segments freed) before the plug-in it mirrors goes away.
	vst3::ClientHost m_client;
	bool m_isolated = false;
	QString m_modulePath;
	QString m_classId;
	//! One normalized value per host parameter, written on the audio thread
	//! before each isolated period; sized when a client starts, so the audio
	//! thread only ever reads it.
	std::vector<float> m_clientParameters;
	gui::PluginNativeEditor m_editor;
	std::unique_ptr<Vst3EffectControls> m_controls;
#ifdef LMMS_TESTING
	ReprepareTestHook m_reprepareTestHook = nullptr;
	void* m_reprepareTestContext = nullptr;
	vst3::BusLayout m_busLayoutForTest{};
	bool m_hasBusLayoutForTest = false;
#endif
	//! Set from the audio thread when the plug-in is not prepared, polled by
	//! Vst3EffectControls on the GUI thread which then calls reprepare().
	std::atomic<bool> m_needsReprepare{false};
	//! Set whenever the plug-in reports kLatencyChanged - from any thread, so cacheLatency() (which
	//! walks the chain and may log) waits for refreshLatencyIfChanged() on the GUI thread.
	std::atomic<bool> m_latencyChanged{false};
	std::atomic<int> m_latencyFrames{0};
	std::atomic<int> m_tailFrames{0};

	//! GUI thread: read the plug-in's latency and tail, and let the owning chain re-align.
	void cacheLatency();
};

} // namespace lmms

#endif // LMMS_VST3_EFFECT_H
