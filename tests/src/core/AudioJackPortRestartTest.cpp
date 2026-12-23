/*
 * AudioJackPortRestartTest.cpp - JACK port arrays are replaced on client restart, and a MIDI client
 * is freed only once no process callback is inside it any more
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * LMMS is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QLineEdit>
#include <QWidget>

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioInputPath.h"
#include "AudioJack.h"
#include "Engine.h"
#include "MidiJack.h"

namespace lmms
{

namespace
{

//! The read hold (MidiJack::setReadHoldForTesting): set when the callback entered the client's
//! JackMidiRead(), cleared when it may leave, then "ended" once it has.
std::atomic<bool> t_inRead{false};
std::atomic<bool> t_releaseRead{false};
std::atomic<bool> t_readEnded{false};

void holdJackMidiRead()
{
	t_inRead.store(true, std::memory_order_release);
	while (!t_releaseRead.load(std::memory_order_acquire)) { std::this_thread::yield(); }
	t_readEnded.store(true, std::memory_order_release);
}

/*! Cluster new-p9-570: keeps every JackMidiRead() inside the client until release(), so a test can
 *  hold the PRODUCTION process callback inside the MIDI client it took while a removal runs. Clears
 *  the seam again however the test leaves. */
class HeldMidiRead
{
public:
	HeldMidiRead()
	{
		t_inRead.store(false);
		t_releaseRead.store(false);
		t_readEnded.store(false);
		MidiJack::setReadHoldForTesting(&holdJackMidiRead);
	}
	~HeldMidiRead() { MidiJack::setReadHoldForTesting(nullptr); }

	HeldMidiRead(const HeldMidiRead&) = delete;
	HeldMidiRead& operator=(const HeldMidiRead&) = delete;

	bool inRead() const { return t_inRead.load(std::memory_order_acquire); }
	bool readEnded() const { return t_readEnded.load(std::memory_order_acquire); }
	void release() { t_releaseRead.store(true, std::memory_order_release); }
};

} // namespace

/*! Cluster new-p9-570: an AudioJack whose removal wait is visible. AudioDevice::onStopWait() runs
 *  on each iteration of the wait for an open callback - here the removal's wait - so the test sees
 *  the wait begin without a clock. */
class WaitingAudioJack : public AudioJack
{
public:
	WaitingAudioJack(bool& opened, AudioEngine* engine) : AudioJack(opened, engine) {}

	void onStopWait() override { removalIsWaiting.store(true); }

	//! No output channels: the process callback's output-port loop stays empty (there are no ports).
	void useNoOutputChannels() { setChannels(0); }

	std::atomic<bool> removalIsWaiting{false};
};

class AudioJackPortRestartTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		// Cluster 4598: a server name nobody runs and no autostart, so every jack_client_open in
		// this test fails at once whatever JACK setup the host has: no server, no timing.
		qputenv("JACK_DEFAULT_SERVER",
			QByteArray("zene-4598-no-server-") + QByteArray::number(QCoreApplication::applicationPid()));
		qputenv("JACK_NO_START_SERVER", "1");
		Engine::init(true);
		QVERIFY(Engine::audioEngine() != nullptr);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void newClientStateDropsPortsFromTheDeadClient()
	{
		// These are the stale vectors left when JACK shuts a client down. The
		// sentinels stand for pointers owned by that dead client.
		std::vector<jack_port_t*> outputPorts(2,
			reinterpret_cast<jack_port_t*>(std::uintptr_t{1}));
		std::vector<jack_port_t*> inputPorts(2,
			reinterpret_cast<jack_port_t*>(std::uintptr_t{2}));
		std::vector<jack_default_audio_sample_t*> outputBuffers(2,
			reinterpret_cast<jack_default_audio_sample_t*>(std::uintptr_t{3}));

		AudioJack::clearPortState(outputPorts, inputPorts, outputBuffers);

		QVERIFY(outputPorts.empty());
		QVERIFY(inputPorts.empty());
		QVERIFY(outputBuffers.empty());
	}

	// Contract check, not a regression proof: the setup widget opens its own JACK
	// client in its constructor and closes it before returning (AudioJack.cpp:508,
	// :565-569), so repeated open and close must construct and destroy cleanly.
	// JackNoStartServer never spawns a server, so the outcome is the same whether
	// or not a JACK server is already running on the machine: no timing, no sleeps.
	void setupWidgetOpensAndClosesItsClientEachTime()
	{
		QWidget parent;
		for (int open = 0; open < 3; ++open)
		{
			auto* widget = new AudioJack::setupWidget(&parent);
			QVERIFY(widget->findChild<QLineEdit*>() != nullptr);
			delete widget;
		}
	}

	// Cluster 4598: JACK dropping the client (shutdownCallback, what jack_on_shutdown runs) closes
	// the capture the client held, and the restart's reopen (initJackClient, which fails with no
	// server) leaves it closed - not the dead device's four channels.
	void shutdownClosesCaptureAndAFailedRestartKeepsItClosed()
	{
		bool opened = true;
		AudioJack jack(opened, Engine::audioEngine());
		QVERIFY2(!opened, "a JACK server accepted the client despite the unreachable server name");
		publishFourChannelCapture();

		AudioJack::shutdownCallback(&jack);

		QVERIFY(jack.jackClient() == nullptr);
		QVERIFY(!AudioInputPath::live().open);
		QVERIFY(!AudioInputPath::live().reason.isEmpty());
		QCOMPARE(AudioInputPath::recordableChannelCount(), AudioInputPath::DefaultChannels);

		QVERIFY(!jack.initJackClient());
		QVERIFY(!AudioInputPath::live().open);
		QCOMPARE(AudioInputPath::recordableChannelCount(), AudioInputPath::DefaultChannels);
	}

	// Cluster 4598: capture already reads closed when the restart is requested (zombified, which
	// queues restartAfterZombified), so the reopen never starts from a stale open state.
	void captureReadsClosedWhenTheRestartIsRequested()
	{
		bool opened = true;
		AudioJack jack(opened, Engine::audioEngine());
		QVERIFY2(!opened, "a JACK server accepted the client despite the unreachable server name");
		publishFourChannelCapture();

		int requests = 0;
		bool openWhenRequested = true;
		connect(&jack, &AudioJack::zombified, this, [&] {
			++requests;
			openWhenRequested = AudioInputPath::live().open;
		}, Qt::DirectConnection);

		AudioJack::shutdownCallback(&jack);

		QCOMPARE(requests, 1);
		QVERIFY(!openWhenRequested);
	}

	// Cluster new-p9-570: the process callback opens its CallbackScope first and takes the MIDI
	// client after that, for both MIDI steps. A removal that clears the slot while such a callback
	// is in flight must wait for it, or MidiJack's destructor frees a client the callback is still
	// inside. Handshakes only, no clock: the test waits for the callback to be open, then for the
	// removal to be waiting (the fix) or to have returned (without it).
	void removalWaitsForTheCallbackInFlight()
	{
		bool opened = true;
		WaitingAudioJack jack(opened, Engine::audioEngine());
		QVERIFY2(!opened, "a JACK server accepted the client despite the unreachable server name");
		MidiJack client;  // no server: no JACK client, no ports, no thread
		jack.m_midiClient.store(&client);

		std::atomic<bool> callbackOpen{false};
		std::atomic<bool> releaseCallback{false};
		std::thread callback([&] {
			// The body of AudioJack::processCallback, which holds this scope from its first line.
			const AudioDevice::CallbackScope scope(jack);
			callbackOpen.store(true);
			while (!releaseCallback.load()) { std::this_thread::yield(); }
		});
		while (!callbackOpen.load()) { std::this_thread::yield(); }

		std::atomic<bool> removalReturned{false};
		std::thread remover([&] {
			jack.removeMidiClient();
			removalReturned.store(true);
		});
		while (!jack.removalIsWaiting.load() && !removalReturned.load()) { std::this_thread::yield(); }
		const bool waited = jack.removalIsWaiting.load();
		const bool returnedWhileHeld = removalReturned.load();

		releaseCallback.store(true);
		remover.join();
		callback.join();

		QVERIFY2(waited, "removeMidiClient returned without waiting for the callback that took the client");
		QVERIFY2(!returnedWhileHeld, "removeMidiClient returned while the callback was still in its body");
		QVERIFY(removalReturned.load());
		QVERIFY(jack.m_midiClient.load() == nullptr);
	}

	// Cluster new-p9-570: a removal with no client published has no callback that could hold one, so
	// it returns at once - even while a callback body is open. The wait is only for a client that
	// was published, not for every teardown.
	void removalWithoutAClientDoesNotWait()
	{
		bool opened = true;
		WaitingAudioJack jack(opened, Engine::audioEngine());
		QVERIFY(!opened);
		const AudioDevice::CallbackScope scope(jack);

		jack.removeMidiClient();

		QVERIFY2(!jack.removalIsWaiting.load(), "removeMidiClient waited although no client was published");
		QVERIFY(jack.m_midiClient.load() == nullptr);
	}

	// Cluster new-p9-570: the case the removal has to survive - the PRODUCTION process callback
	// takes the MIDI client and its JackMidiRead() runs inside that client, held there by the read
	// seam. A removal that runs while the callback is inside the use must wait until the use ends;
	// it can only wait while the callback's scope is open, so this also fails if the scope ever
	// stops covering the acquisition. Handshakes only: the seam reports the use, onStopWait reports
	// the removal's wait, and the test releases the use either way.
	void removalWaitsForTheMidiClientUseOfTheProcessCallback()
	{
		bool opened = true;
		WaitingAudioJack jack(opened, Engine::audioEngine());
		QVERIFY2(!opened, "a JACK server accepted the client despite the unreachable server name");
		jack.useNoOutputChannels();
		MidiJack client;  // no server: no ports; the read holds before the closed gate
		client.stopInput();
		jack.m_midiClient.store(&client);

		HeldMidiRead held;
		std::thread callback([&jack] { runOneProcessCallback(jack); });
		while (!held.inRead()) { std::this_thread::yield(); }

		std::atomic<bool> removalReturned{false};
		std::atomic<bool> readEndedWhenRemovalReturned{false};
		std::thread remover([&] {
			jack.removeMidiClient();
			readEndedWhenRemovalReturned.store(held.readEnded(), std::memory_order_release);
			removalReturned.store(true, std::memory_order_release);
		});
		while (!jack.removalIsWaiting.load() && !removalReturned.load()) { std::this_thread::yield(); }
		const bool waited = jack.removalIsWaiting.load();
		const bool returnedWhileHeld = removalReturned.load();

		held.release();
		remover.join();
		callback.join();

		QVERIFY2(waited, "removeMidiClient returned without waiting for the callback's MIDI client use");
		QVERIFY2(!returnedWhileHeld, "removeMidiClient returned while the callback was inside the client it took");
		QVERIFY2(readEndedWhenRemovalReturned.load(), "removeMidiClient returned before the callback's MIDI use ended");
		QVERIFY(removalReturned.load());
		QVERIFY(held.readEnded());
		QVERIFY(jack.m_midiClient.load() == nullptr);
	}

private:
	//! One production process period: the test is a friend of AudioJack, so it drives it here.
	static void runOneProcessCallback(AudioJack& jack) { jack.processCallback(64); }

	//! What startProcessingImpl publishes for a running client: four capture channels open.
	static void publishFourChannelCapture()
	{
		AudioInputPath::Plan plan;
		plan.channels = 4;
		plan.left = 0;
		plan.right = 1;
		AudioInputPath::publishOpen(plan, 4, 48000, QStringLiteral("float"));
		QVERIFY(AudioInputPath::live().open);
		QCOMPARE(AudioInputPath::recordableChannelCount(), 4);
	}
};

} // namespace lmms

QTEST_MAIN(lmms::AudioJackPortRestartTest)
#include "AudioJackPortRestartTest.moc"
