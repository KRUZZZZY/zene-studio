/*
 * ClapEffect.h - native CLAP effect host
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

#ifndef LMMS_CLAP_EFFECT_H
#define LMMS_CLAP_EFFECT_H

#include <memory>

#include "AudioPlugin.h"
#include "ClapHost.h"
#include "PluginNativeEditor.h"

namespace lmms
{

class ClapEffectControls;

//! CLAP effects are always fed through the non-interleaved multi-channel
//! transport of AudioPorts, with a dynamic number of channels on both sides.
inline constexpr AudioPortsSettings ClapEffectAudioPortsSettings{
	.kind = AudioDataKind::F32,
	.interleaved = false,
	.inputs = DynamicChannelCount,
	.outputs = DynamicChannelCount,
	.inplace = false,
	.buffered = false};

class ClapEffect : public AudioPluginExt<Effect, ClapEffectAudioPortsSettings>
{
public:
	ClapEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~ClapEffect() override;
	QString unavailableReason() const override { return m_plugin.isLoaded() ? QString() : QStringLiteral("the CLAP module or plug-in was not found or could not be loaded"); }

	auto controls() -> EffectControls* override;

	auto clapControls() -> ClapEffectControls* { return m_controls.get(); }
	auto plugin() -> clap::HostedPlugin* { return &m_plugin; }

	//! R4.3/R4.4: the plug-in's own editor, embedded in its own window (PluginNativeEditor).
	bool openNativeEditor(QString* error) override;
	void closeNativeEditor() override;
	bool nativeEditorOpen() const override;

	//! GUI thread: re-create the processing setup, e.g. after a sample rate
	//! change or a restart request from the plug-in.
	void reprepare();

	//! GUI thread: why the plug-in is loaded but not prepared to process audio (its prepare() error, e.g. a
	//! refused clap_plugin.activate()), or empty when it is prepared. unavailableReason() stays empty for
	//! such a plug-in: it is present and keeps its live state, it just cannot run (cluster new-p17-248).
	auto prepareError() const -> const QString& { return m_prepareError; }

	//! BUGS 11.34: the latency the plug-in reported after its last successful prepare, so the
	//! effect chain's delay compensation sees it (read on the control thread).
	int latencyFrames() const override { return m_latencyFrames.load(std::memory_order_relaxed); }
	//! E6: the tail the plug-in declared after its last prepare, so silence does not cut it.
	int tailFrames() const override { return m_tailFrames.load(std::memory_order_relaxed); }

	//! GUI thread: the same latency read, when the plug-in reported that its latency changed
	//! (clap_host_latency.changed). The host's callback only records the report - it may run on the
	//! plug-in's own thread, and reading the plug-in plus walking the chain is not real-time safe - so
	//! this is where the cached value and the chain's compensation follow it.
	void refreshLatencyIfChanged();

	//! Set from the audio thread when the plug-in is not prepared, polled by
	//! ClapEffectControls on the GUI thread.
	auto needsReprepare() const -> bool
	{
		return m_needsReprepare.load(std::memory_order_relaxed);
	}

protected:
	auto processImpl(PlanarBufferView<const float, DynamicChannelCount> in,
		PlanarBufferView<float, DynamicChannelCount> out) -> lmms::ProcessStatus override;

private:
	clap::HostedPlugin m_plugin;
	gui::PluginNativeEditor m_editor;
	std::unique_ptr<ClapEffectControls> m_controls;
	//! Set from the audio thread when the plug-in is not prepared, polled by
	//! ClapEffectControls on the GUI thread which then calls reprepare().
	std::atomic<bool> m_needsReprepare{false};
	std::atomic<int> m_latencyFrames{0};
	std::atomic<int> m_tailFrames{0};
	//! GUI thread only: the last prepare attempt's error, empty after a successful one.
	QString m_prepareError;

	//! GUI thread: prepare the plug-in for the engine's rate and period, recording the outcome in
	//! m_prepareError. The caller holds the audio thread off when the chain may be running.
	void prepareForEngine();

	//! The plug-in's port layout as this effect's channel counts; remembers the revision applied.
	void applyLayout();
	std::uint32_t m_appliedLayout = 0;

	//! GUI thread: read the plug-in's latency and tail, and let the owning chain re-align.
	void cacheLatency();
};

} // namespace lmms

#endif // LMMS_CLAP_EFFECT_H
