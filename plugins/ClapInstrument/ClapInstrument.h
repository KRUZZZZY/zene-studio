/*
 * ClapInstrument.h - native CLAP instrument host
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

#ifndef LMMS_CLAP_INSTRUMENT_H
#define LMMS_CLAP_INSTRUMENT_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include <QDomDocument>
#include <QDomElement>

#include "AudioPlugin.h"
#include "ClapHost.h"
#include "InstrumentOutputBuses.h"
#include "PluginNativeEditor.h"
#include "ClapParameter.h"

class QTimer;

namespace lmms
{

class AudioEngine;

namespace gui
{
class PluginView;
}

/**
 * A CLAP instrument on one InstrumentTrack (feature row 79, board task #669).
 *
 * Shape (the VST3 instrument lane's, plugins/Vst3Instrument/Vst3Instrument.h):
 *  - `AudioPluginExt<Instrument, ...>` provides the transport, the AudioPorts
 *    router and the "MIDI-based instrument" contract (include/AudioPlugin.h),
 *    so this class only translates.
 *  - The instrument declares NO audio input port - a generator's own shape,
 *    which clap.note-ports + clap.audio-ports describe - and a dynamic number
 *    of output channels; the host substitutes silence for any input bus a
 *    plug-in asks for but the track does not provide.
 *  - Notes arrive through Instrument::handleMidiEvent(), which the track calls
 *    from its existing path (src/tracks/InstrumentTrack.cpp), and are handed
 *    to the CLAP host's lock-free note queue. The queue is drained into the
 *    plug-in's input event list with the sample offset LMMS already computed,
 *    so a note at frame N affects exactly frame N.
 *  - `IsMidiBased` is what tells the engine this instrument is driven by MIDI
 *    events rather than by NotePlayHandles (include/Instrument.h);
 *    `IsSingleStreamed` says it renders one stream for all of its notes.
 *
 * The lifecycle discipline is the CLAP effect host's, unchanged: load() while
 * deactivated, prepare()/release() on the main thread only, process() and the
 * note/parameter setters on the audio thread only, a restart request from the
 * plug-in recorded by an atomic and serviced by reprepare() on the GUI thread,
 * and the plug-in's own state (clap.state) carried in the .mmp.
 */
inline constexpr AudioPortsSettings ClapInstrumentAudioPortsSettings{
	.kind = AudioDataKind::F32,
	.interleaved = false,
	.inputs = DynamicChannelCount,
	.outputs = DynamicChannelCount,
	.inplace = false,
	.buffered = false};

class ClapInstrument : public AudioPluginExt<Instrument, ClapInstrumentAudioPortsSettings>
{
	Q_OBJECT
public:
	ClapInstrument(InstrumentTrack* parent, const Descriptor::SubPluginFeatures::Key* key);
	~ClapInstrument() override;
	QString unavailableReason() const override { return m_plugin.isLoaded() ? QString() : QStringLiteral("the CLAP module or plug-in was not found or could not be loaded"); }

	auto clapPlugin() -> clap::HostedPlugin* { return &m_plugin; }

	//! R4.3/R4.4: the plug-in's own editor, embedded in its own window (PluginNativeEditor).
	bool openNativeEditor(QString* error) override;
	void closeNativeEditor() override;
	bool nativeEditorOpen() const override;

	auto paramModels() const -> const std::vector<ClapParamModel*>& { return m_params.models(); }
	auto modelForParam(std::uint32_t id) -> ClapParamModel*;

	//! GUI thread: re-create the processing setup, e.g. after a sample rate
	//! change, or as the user's retry of a failed prepare. Not real-time safe,
	//! never call from the audio thread.
	void reprepare();

	//! Set from the audio thread when the plug-in is not prepared; polled on
	//! the GUI thread, which then calls reprepare(). Never set again after a
	//! prepare failed: that waits for a changed configuration or reprepare().
	auto needsReprepare() const -> bool
	{
		return m_needsReprepare.load(std::memory_order_relaxed);
	}

	//! BUG 11: the plug-in is loaded but refused the engine's sample rate or block size, so it makes no
	//! sound. Not unavailableReason(): the plug-in is the one the project asked for and keeps its own
	//! state on save; it is only not running.
	auto prepareFailed() const -> bool { return m_prepareFailed.load(std::memory_order_relaxed); }
	//! GUI thread: why the last prepare failed; empty when it did not.
	auto prepareError() const -> QString { return m_prepareError; }

	//! The plug-in's own state, written under <clapinstrument>, next to the key.
	void saveSettings(QDomDocument& doc, QDomElement& element) override;
	void loadSettings(const QDomElement& element) override;
	auto nodeName() const -> QString override { return QStringLiteral("clapinstrument"); }

	//! The track's MIDI path. Lock free and allocation free: it only fills a
	//! POD and pushes it into the host's bounded note queue.
	bool handleMidiEvent(const MidiEvent& event, const TimePos& time = TimePos(),
		f_cnt_t offset = 0) override;

	//! 0.5.0 MX-114: the plug-in's output ports past the main one, routable to mixer channels.
	auto outputBuses() -> InstrumentOutputBuses* override { return &m_outputBuses; }
	//! 0.5.0 MX-120: a parameter the plug-in modulates per key or note id takes per-note values.
	auto perNoteTarget(const AutomatableModel* parameter) const -> std::int64_t override;
	void modulateNote(std::int64_t target, int channel, int key, float offset, float normalized) override;

signals:
	//! W6: the plug-in rescanned its parameters and the models were rebuilt; the view redraws its knobs.
	void parametersChanged();

	//! BUG 6: the plug-in changed its clap.audio-ports layout while running and reprepare() re-read
	//! it; the view refreshes the audio-output channel count it shows.
	void outputLayoutChanged();

	//! BUG 11: a prepare failed or a later one succeeded; the view shows or clears the failure.
	void prepareStateChanged();

protected:
	auto processImpl(PlanarBufferView<const float, DynamicChannelCount> in,
		PlanarBufferView<float, DynamicChannelCount> out) -> lmms::ProcessStatus override;

	auto instantiateView(QWidget* parent) -> gui::PluginView* override;

private slots:
	//! GUI thread: pull plug-in side parameter changes into the models and
	//! service the audio thread's re-prepare request.
	void poll();

private:
	//! GUI thread: prepare for the engine's current configuration and record the outcome (BUG 11).
	void prepareForEngine(AudioEngine* engine);
	//! GUI thread: true when poll() should try again - the plug-in asked for a restart, the audio thread
	//! found it unprepared and no prepare failed, or the engine's configuration differs from the failed one.
	auto retryDue() const -> bool;

	/*! MX-157 (BUGS 11.34), GUI thread: the plug-in's latency after its last prepare, reported to the
	 *  track's delay compensation (Instrument::reportLatency). CLAP lets a plug-in change its latency only
	 *  inside activate() - it asks for that with request_restart, which poll() answers with reprepare() -
	 *  so every prepare is when a new value is read. */
	void cacheLatency();

	clap::HostedPlugin m_plugin;
	gui::PluginNativeEditor m_editor;
	//! Every CLAP parameter as a model, in the plug-in's plain values, following its rescans (W6).
	ClapParamModelList m_params;
	QTimer* m_pollTimer = nullptr;
	std::atomic<bool> m_needsReprepare{false};
	//! BUG 11: written on the GUI thread, read by the audio thread (it stops requesting retries).
	std::atomic<bool> m_prepareFailed{false};
	QString m_prepareError;           //!< GUI thread only
	double m_failedSampleRate = 0.0;  //!< GUI thread only: the configuration that failed
	int m_failedFrames = 0;
	InstrumentOutputBuses m_outputBuses;  //!< MX-114, its layout follows the plug-in's output ports
};

} // namespace lmms

#endif // LMMS_CLAP_INSTRUMENT_H
