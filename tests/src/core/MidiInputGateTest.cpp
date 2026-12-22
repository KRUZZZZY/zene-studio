/* Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later. */

/*! Q050-488: JACK, WinMM and CoreMIDI call a client's input code on a thread the client
 *  cannot join; MidiInputGate is what stopInput() waits on there. The dispatch thread
 *  below plays that foreign callback thread, held at a known point by a semaphore, so
 *  this mocks the blocking case on every platform. The real WinMM and CoreMIDI callbacks
 *  are not driven here; see docs/050-features/Q050-488.md. */

#include <QtTest>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include <QSemaphore>

#include "AllocationProbe.h"
#include "MidiInputGate.h"
#include "lmmsconfig.h"

#ifdef LMMS_HAVE_JACK
#include "AudioJack.h"
#include "Engine.h"
#include "MidiJack.h"
#endif

using lmms::MidiInputGate;

#ifdef LMMS_HAVE_JACK
namespace
{

//! cluster new-p9-275: what the client's ports were at the moment it became visible to
//! AudioJack's process callback, and how often that step ran.
struct PublicationRecord
{
	jack_port_t* input = nullptr;
	jack_port_t* output = nullptr;
	int calls = 0;
};

void recordPublication(void* context, jack_port_t* input, jack_port_t* output)
{
	auto* const record = static_cast<PublicationRecord*>(context);
	record->input = input;
	record->output = output;
	++record->calls;
}

} // namespace
#endif

class MidiInputGateTest : public QObject
{
	Q_OBJECT

private slots:
	//! close() is the point after which the owner may go: it must outlast the dispatch inside.
	void closeWaitsForTheDispatchInside()
	{
		MidiInputGate gate;
		QSemaphore entered;
		QSemaphore release;
		std::thread callback([&] {
			const MidiInputGate::Scope dispatch(gate);
			QVERIFY(static_cast<bool>(dispatch));
			entered.release();
			release.acquire();
		});
		QVERIFY(entered.tryAcquire(1, 5000));

		std::atomic<bool> closed{false};
		std::thread closer([&] { gate.close(); closed = true; });
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		const bool closedDuringDispatch = closed.load();
		release.release();
		callback.join();
		closer.join();
		QVERIFY2(!closedDuringDispatch, "close() returned while a dispatch was inside");
		QVERIFY(closed.load());
	}

	void closedGateRefusesAndCloseIsIdempotent()
	{
		MidiInputGate gate;
		QVERIFY(gate.enter());
		gate.leave();
		gate.close();
		gate.close();
		QVERIFY(!gate.enter());
		QVERIFY(!gate.enter());
		const MidiInputGate::Scope dispatch(gate);
		QVERIFY(!dispatch);
		gate.close(); // a refused entry left nothing inside, or this would never return
	}

	//! No callback runs after close() returns, whatever the interleaving; WinMM may call
	//! from one thread per device, so several callers run at once.
	void noDispatchStartsAfterClose()
	{
		for (int round = 0; round < 50; ++round)
		{
			MidiInputGate gate;
			std::atomic<bool> closed{false};
			std::atomic<int> dispatchedAfterClose{0};
			std::atomic<bool> running{true};
			std::vector<std::thread> callbacks;
			for (int i = 0; i < 4; ++i)
			{
				callbacks.emplace_back([&] {
					while (running.load())
					{
						const MidiInputGate::Scope dispatch(gate);
						if (dispatch && closed.load()) { ++dispatchedAfterClose; }
					}
				});
			}
			std::this_thread::sleep_for(std::chrono::microseconds(200));
			gate.close();
			closed = true;
			std::this_thread::sleep_for(std::chrono::microseconds(200));
			running = false;
			for (auto& callback : callbacks) { callback.join(); }
			QCOMPARE(dispatchedAfterClose.load(), 0);
		}
	}

	//! The JACK process callback enters this gate, so it must stay realtime-safe.
	void enterAndLeaveDoNotAllocate()
	{
		MidiInputGate gate;
		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		for (int i = 0; i < 1000; ++i)
		{
			const MidiInputGate::Scope dispatch(gate);
		}
		lmms::test::tlCountAllocations = false;
		QCOMPARE(lmms::test::tlAllocationCount, std::uint64_t{0});
		QCOMPARE(lmms::test::tlFreeCount, std::uint64_t{0});
	}

#ifdef LMMS_HAVE_JACK
	//! The JACK client's wiring. No server is needed: the port is null without a client,
	//! so a JackMidiRead() past a closed gate would hand JACK a null port. Duplicate stop too.
	void jackReadAfterStopInputTouchesNothing()
	{
		lmms::Engine::init(true);
		auto engineGuard = qScopeGuard([] { lmms::Engine::destroy(); });
		lmms::MidiJack client;
		client.stopInput();
		client.stopInput();
		client.JackMidiRead(64);
		QVERIFY2(client.inputReadsForTesting() == 0, "JackMidiRead went past a closed gate");
	}

	//! cluster new-p9-275: AudioJack's process callback reaches this client from the moment it
	//! holds the pointer, and jack_port_register() can fail, so a read can arrive with no input
	//! port. The stand-in holds that state on any box - a JACK server running on the host would
	//! otherwise register a real port - so the read must dispatch nothing rather than hand
	//! jack_port_get_buffer() a null port; the read counter sits immediately before that call.
	void jackReadWithoutAnInputPortTouchesNothing()
	{
		lmms::Engine::init(true);
		auto engineGuard = qScopeGuard([] { lmms::Engine::destroy(); });
		lmms::MidiJack::useStandInForNextConstruction(nullptr, nullptr, nullptr);
		lmms::MidiJack client;
		client.JackMidiRead(64);
		QVERIFY2(client.inputReadsForTesting() == 0,
			"JackMidiRead dispatched with no input port");
	}

	//! cluster new-p9-275: the shared-audio order, through a real AudioJack. Its process callback
	//! reads these ports from the moment the client is published, so both must exist at that
	//! point. The stand-ins hold what jack_port_register() would have returned, the probe runs
	//! inside the publication step, and the device reports the store it received. Publishing
	//! first leaves the probe with nulls and this fails.
	void publishesToAudioJackOnlyAfterBothPortsExist()
	{
		// The device construction is the only JACK work here; point it at a server name nobody
		// runs, so this holds whatever JACK setup the host has (AudioJackPortRestartTest's
		// convention). The client under test opens nothing at all: its ports are stood in for.
		const QByteArray savedServer = qgetenv("JACK_DEFAULT_SERVER");
		qputenv("JACK_DEFAULT_SERVER", QByteArray("zene-np9275-no-server-")
			+ QByteArray::number(QCoreApplication::applicationPid()));
		qputenv("JACK_NO_START_SERVER", "1");
		auto serverGuard = qScopeGuard([savedServer] {
			if (savedServer.isNull()) { qunsetenv("JACK_DEFAULT_SERVER"); }
			else { qputenv("JACK_DEFAULT_SERVER", savedServer); }
		});

		int inputPort = 0;
		int outputPort = 0;
		auto* const standInInput = reinterpret_cast<jack_port_t*>(&inputPort);
		auto* const standInOutput = reinterpret_cast<jack_port_t*>(&outputPort);
		PublicationRecord record;
		lmms::Engine::init(true);
		auto engineGuard = qScopeGuard([] { lmms::Engine::destroy(); });

		bool opened = true;
		lmms::AudioJack audioJack(opened, lmms::Engine::audioEngine());
		QVERIFY2(!opened, "a JACK server accepted the client despite the unreachable server name");
		audioJack.acceptMidiClientForTesting(true);
		auto deviceGuard = qScopeGuard([&audioJack] { audioJack.acceptMidiClientForTesting(false); });

		lmms::MidiJack::setPublicationProbeForTesting(&recordPublication, &record);
		auto probeGuard = qScopeGuard([] { lmms::MidiJack::setPublicationProbeForTesting(nullptr, nullptr); });
		lmms::MidiJack::useStandInForNextConstruction(standInInput, standInOutput, &audioJack);
		lmms::MidiJack client;

		QCOMPARE(audioJack.midiClientForTesting(), &client);
		QCOMPARE(record.calls, 1);
		QVERIFY2(record.input == standInInput,
			"the client was published before \"MIDI in\" was registered");
		QVERIFY2(record.output == standInOutput,
			"the client was published before \"MIDI out\" was registered");
	}
#endif
};

QTEST_GUILESS_MAIN(MidiInputGateTest)
#include "MidiInputGateTest.moc"
