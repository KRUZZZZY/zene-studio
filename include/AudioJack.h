/*
 * AudioJack.h - support for JACK-transport
 *
 * Copyright (c) 2005-2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_AUDIO_JACK_H
#define LMMS_AUDIO_JACK_H

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_JACK
#ifndef LMMS_HAVE_WEAKJACK
#include <jack/jack.h>
#else
#include <weak_libjack.h>
#endif

#include <atomic>
#include <vector>
#ifdef AUDIO_BUS_HANDLE_SUPPORT
#include <QMap>
#endif

#include "AudioDevice.h"
#include "AudioDeviceSetupWidget.h"
#ifdef AUDIO_BUS_HANDLE_SUPPORT
#include "AudioBusHandle.h"
#endif

class QLineEdit;
class QMenu;
class QToolButton;

namespace lmms
{

class MidiJack;


class AudioJack : public QObject, public AudioDevice
{
	Q_OBJECT
public:
	AudioJack(bool& successful, AudioEngine* audioEngine);
	~AudioJack() override;

	//! R2.2: JACK's own latency ranges for the first capture and playback port (the max).
	f_cnt_t inputLatencyFrames() const override;
	f_cnt_t outputLatencyFrames() const override;
	//! Cluster 4599: the block one capture push carries is the SERVER's buffer size
	//! (jack_get_buffer_size), not the engine's configured buffer that the base class reports.
	f_cnt_t captureBlockFrames() const override;
	//! 0.5.0 F1 (MX-040): JACK opens as many output ports as the interface's I/O setup asks for.
	bool supportsMultichannelOutput() const override { return true; }
	//! Q050-074.2: the server's rate and period (jack_get_buffer_size) and the first ports' latency
	//! ranges; JACK does not report how many periods it queues, so the buffer is unavailable. Xruns are
	//! the server's xrun notifications (xrunCallback).
	DeviceTiming deviceTiming() const override;

	// this is to allow the jack midi connection to use the same jack client connection
	// the jack callback is handled here, we call the midi client so that it can read
	// it's midi data during the callback
	AudioJack* addMidiClient(MidiJack* midiClient);
	/*! Cluster new-p9-570: clears the slot and waits until the process callback that already took
	 *  the client has finished its body, so the caller - MidiJack's destructor - may free it. Call
	 *  it on the control thread only; the callback itself never waits here. */
	void removeMidiClient();
	jack_client_t* jackClient() { return m_client; };

#ifdef LMMS_TESTING
	/*! cluster new-p9-275: addMidiClient() publishes only into an open client, which a test with
	 *  no JACK server does not have. Opening that gate lets the test observe the real publication
	 *  store; nothing reaches libjack, because the client published there registers no ports
	 *  (MidiJack::useStandInForNextConstruction). */
	void acceptMidiClientForTesting( bool accept ) { m_acceptMidiClientForTesting = accept; }
	//! cluster new-p9-275: the client published to this device, or null.
	MidiJack* midiClientForTesting() const { return m_midiClient.load(); }
#endif

	inline static QString name()
	{
		return QT_TRANSLATE_NOOP("AudioDeviceSetupWidget", "JACK (JACK Audio Connection Kit)");
	}

	class setupWidget : public gui::AudioDeviceSetupWidget
	{
	public:
		setupWidget(QWidget* parent);
		void saveSettings() override;

	private:
		std::vector<std::string> getAudioPortNames(JackPortFlags portFlags) const;
		std::vector<std::string> getAudioInputNames() const;
		std::vector<std::string> getAudioOutputNames() const;
		static QMenu* buildMenu(QToolButton* toolButton, const std::vector<std::string>& names, const QString& filteredLMMSClientName);

	private:
		QLineEdit* m_clientName;
		// Because we do not have access to a JackAudio driver instance we have to be our own client to display inputs and outputs...
		jack_client_t* m_client;

		std::vector<QToolButton*> m_outputDevices;
		std::vector<QToolButton*> m_inputDevices;
	};

private slots:
	void restartAfterZombified();

private:
	friend class AudioJackPortRestartTest;
	friend class AudioDeviceDiagnosticsTest;

	static void clearPortState(std::vector<jack_port_t*>& outputPorts,
		std::vector<jack_port_t*>& inputPorts,
		std::vector<jack_default_audio_sample_t*>& tempOutputBuffers);
	bool initJackClient();
	void resizeInputBuffer(jack_nframes_t nframes);
	//! Cluster 4599: the server renegotiated the period, so the engine's cached round trip is stale.
	//! Posts the refresh to the control thread - never called from the process callback.
	void queueRecordingLatencyRefresh();

	void startProcessingImpl() override;
	void stopProcessingImpl() override;

	void attemptToConnect(size_t index, const char *lmms_port_type, const char *source_port, const char *destination_port);
	void attemptToReconnectOutput(size_t outputIndex, const QString& targetPort);
	void attemptToReconnectInput(size_t inputIndex, const QString& sourcePort);

	void registerPort(AudioBusHandle* port) override;
	void unregisterPort(AudioBusHandle* port) override;
	void renamePort(AudioBusHandle* port) override;

	int processCallback(jack_nframes_t nframes);

	static int staticProcessCallback(jack_nframes_t nframes, void* udata);
	static void shutdownCallback(void* _udata);
	//! Q050-074.2: JACK's xrun notification - one relaxed add, on whichever thread JACK calls it.
	static int xrunCallback(void* udata);

	jack_client_t* m_client;

	bool m_active;

	std::atomic<MidiJack*> m_midiClient;
	//! cluster new-p9-275: the gate addMidiClient() publishes behind. LMMS_TESTING opens it for a
	//! test that has no open client, so the publication store itself is observable.
	bool publishesMidiClients() const
	{
#ifdef LMMS_TESTING
		return m_client != nullptr || m_acceptMidiClientForTesting;
#else
		return m_client != nullptr;
#endif
	}
#ifdef LMMS_TESTING
	bool m_acceptMidiClientForTesting = false;
#endif
	std::vector<jack_port_t*> m_outputPorts;
	std::vector<jack_port_t*> m_inputPorts;
	//! One pointer per output port, sized when the ports are registered (0.5.0 F1: N outputs).
	std::vector<jack_default_audio_sample_t*> m_tempOutBufs;
	//! 0.5.0 F1: the input ports - the capture plan's count (AudioInputPath), no longer the outputs'.
	int m_inputChannels = DEFAULT_CHANNELS;
	//! Every input port interleaved - the block AudioDevice::publishCaptured takes (R2.3).
	//! Sized in the buffer-size callback, outside the process thread.
	std::vector<float> m_captureWide;

#ifdef AUDIO_BUS_HANDLE_SUPPORT
	struct StereoPort
	{
		jack_port_t* ports[2];
	};

	using JackPortMap = QMap<AudioBusHandle*, StereoPort>;
	JackPortMap m_portMap;
#endif

signals:
	void zombified();
};

} // namespace lmms

#endif // LMMS_HAVE_JACK

#endif // LMMS_AUDIO_JACK_H
