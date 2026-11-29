/*
 * Vestige.h - instrument VeSTige for hosting VST-plugins
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#ifndef _VESTIGE_H
#define _VESTIGE_H


#include <QMutex>
#include <atomic>
#include <cstdint>

#include "AudioPlugin.h"
#include "InstrumentView.h"
#include "MidiHandoffQueue.h"
#include "RemotePluginAudioPorts.h"
#include "SubWindow.h"


class QGridLayout;
class QMdiSubWindow;
class QPushButton;
class QScrollArea;

namespace lmms
{

class FloatModel;
class VstPlugin;

namespace gui
{
class ManageVestigeInstrumentView;
class PixmapButton;
class VestigeInstrumentView;
class VstPluginKnob;
} // namespace gui


//! A VST's channel counts are only known once the plugin reports them, so both
//! directions stay dynamic; the shared buffer is planar float (#589).
inline constexpr auto VestigeSettings = AudioPortsSettings {
	.kind = AudioDataKind::F32,
	.interleaved = false
};

class VestigeAudioPorts final
	: public RemotePluginAudioPorts<VestigeSettings>
{
public:
	using RemotePluginAudioPorts<VestigeSettings>::RemotePluginAudioPorts;

	auto channelName(ch_cnt_t channel, bool isOutput) const -> QString override
	{
		// TODO: Support custom channel names here
		return isOutput
			? tr("VST Out %1").arg(channel + 1)
			: tr("VST In %1").arg(channel + 1);
	}
};

class VestigeInstrument
	: public AudioPlugin<Instrument, VestigeSettings, VestigeAudioPorts>
{
	Q_OBJECT
public:
	VestigeInstrument( InstrumentTrack * _instrument_track );
	~VestigeInstrument() override;
	QString unavailableReason() const override
	{
		QMutexLocker locker(&m_pluginMutex);
		return (m_plugin == nullptr && !m_pluginDLL.isEmpty())
			? QStringLiteral("the VST plug-in binary was not found or could not be loaded") : QString();
	}

	void saveSettings(QDomDocument& _doc, QDomElement& _parent) override;
	void loadSettings(const QDomElement& _this) override;

	QString nodeName() const override;

	void loadFile(const QString& _file) override;

	bool handleMidiEvent(const MidiEvent& event, const TimePos& time, f_cnt_t offset = 0) override;

	gui::PluginView* instantiateView(QWidget* _parent) override;

protected slots:
	void setParameter( lmms::Model * action );
	void handleConfigChange( QString cls, QString attr, QString value );
	void reloadPlugin();

private:
	auto processImpl(PlanarBufferView<const float> in, PlanarBufferView<float> out) -> ProcessStatus override;

	auto processLock() -> bool override;
	void processUnlock() override;

	void closePlugin();
	//! Drops the queued MIDI and the cuts owed for refused events. The caller holds m_pluginMutex.
	void discardPendingMidi();
	//! The single producer entry of the MIDI hand-off: drops the event unless a plug-in is published. Realtime-safe.
	void produceMidi(const HandoffMidiEvent& event);
	//! GUI thread: stops the producers, waits for the ones in flight, then discards pending MIDI. The caller holds
	//! m_pluginMutex.
	void closeMidiGate();
	//! The caller holds m_pluginMutex and the plug-in is loaded: discards pending MIDI (backstop), opens the gate.
	void publishLoadedPlugin();


	VstPlugin * m_plugin;
	mutable QMutex m_pluginMutex;

	//! MIDI from any thread (processInEvent() runs on the GUI, the MIDI input and the audio thread), waiting
	//! for the next processed period. handleMidiEvent() only pushes here; processImpl() forwards it under
	//! processLock(), so the audio thread never waits for the plugin mutex to queue an event.
	MidiHandoffQueue<256> m_midiHandoff;
	//! Channels whose events the full queue refused; sent all-notes-off once the queue has drained.
	MidiChannelOverflow m_midiOverflow;
	//! Open only while a successfully loaded plug-in is published; MIDI produced while it is closed is dropped.
	std::atomic<bool> m_midiAccepting{false};
	//! Producers count themselves in flight, so that closing the gate can wait for them.
	std::atomic<std::uint32_t> m_midiProducersInFlight{0};

	QString m_pluginDLL;
	gui::SubWindow* m_subWindow;
	QScrollArea * m_scrollArea;
	FloatModel ** knobFModel;
	QObject * p_subWindow;
	int paramCount;


	friend class gui::VestigeInstrumentView;
	friend class gui::ManageVestigeInstrumentView;

} ;


namespace gui
{

class ManageVestigeInstrumentView : public InstrumentViewFixedSize
{
	Q_OBJECT
public:
	ManageVestigeInstrumentView( VestigeInstrument * _instrument, QWidget * _parent, VestigeInstrument * _vi2 );
	~ManageVestigeInstrumentView() override;

protected slots:
	void syncPlugin();
	void displayAutomatedOnly();
	void setParameter( lmms::Model * action );
	void closeWindow();

protected:
	virtual void dragEnterEvent( QDragEnterEvent * _dee );
	virtual void dropEvent( QDropEvent * _de );
	virtual void paintEvent( QPaintEvent * _pe );

private:
	VestigeInstrument * m_vi;

	QWidget *widget;
	QGridLayout * l;
	QPushButton * m_syncButton;
	QPushButton * m_displayAutomatedOnly;
	QPushButton * m_closeButton;
	std::vector<VstPluginKnob*> m_vstKnobs;
};


class VestigeInstrumentView : public InstrumentViewFixedSize
{
	Q_OBJECT
public:
	VestigeInstrumentView( VestigeInstrument * _instrument, QWidget * _parent );
	virtual ~VestigeInstrumentView() = default;


protected slots:
	void updateMenu();
	void openPlugin();
	void managePlugin();
	void openPreset();
	void savePreset();
	void nextProgram();
	void previousProgram();
	void selPreset();
	void toggleGUI();
	void noteOffAll();


protected:
	virtual void dragEnterEvent( QDragEnterEvent * _dee );
	virtual void dropEvent( QDropEvent * _de );
	virtual void paintEvent( QPaintEvent * _pe );


private:
	virtual void modelChanged();


	VestigeInstrument * m_vi;

	int lastPosInMenu;

	PixmapButton * m_openPluginButton;
	PixmapButton * m_openPresetButton;
	QPushButton* m_rolLPresetButton;
	QPushButton* m_rolRPresetButton;
	QPushButton * m_selPresetButton;
	QPushButton * m_toggleGUIButton;
	PixmapButton * m_managePluginButton;
	PixmapButton * m_savePresetButton;

	VestigeInstrument* m_instrument2;
	QWidget * _parent2;

} ;


} // namespace gui

} // namespace lmms

#endif
