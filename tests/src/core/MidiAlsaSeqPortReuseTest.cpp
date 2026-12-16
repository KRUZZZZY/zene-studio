/*
 * MidiAlsaSeqPortReuseTest.cpp - queued ALSA output after a port removal (new-p15-114)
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 */

#include <QtTest>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <vector>

#include "lmmsconfig.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "MidiEvent.h"
#include "MidiPort.h"
#include "TimePos.h"

#ifdef LMMS_HAVE_ALSA
#include <poll.h>

#include "MidiAlsaSeq.h"
#endif

using namespace lmms;

namespace
{

#ifdef LMMS_HAVE_ALSA

//! One event as snd_seq_event_output received it.
struct RecordedEvent
{
	int sourcePort = -1;
	int key = 0;
	int velocity = 0;
};

struct FakeSequencer
{
	std::mutex mutex;
	std::condition_variable changed;
	std::vector<RecordedEvent> events;
	// Live ALSA port ids in this fake kernel. create hands out the smallest
	// free id (so a freed id is reused, as the real sequencer does); delete
	// frees the id. output with a dead source port is an error, as the
	// kernel would answer.
	std::vector<int> livePorts;
	int outputCalls = 0;
	int outputErrors = 0;
};

FakeSequencer& fakeSequencer()
{
	static FakeSequencer sequencer;
	return sequencer;
}

unsigned char* fakeSeqStorage()
{
	static unsigned char storage[64] = {};
	return storage;
}

void resetFakeSequencer()
{
	FakeSequencer& sequencer = fakeSequencer();
	std::lock_guard<std::mutex> lock(sequencer.mutex);
	sequencer.events.clear();
	sequencer.livePorts.clear();
	sequencer.outputCalls = 0;
	sequencer.outputErrors = 0;
}

int createFakePort()
{
	FakeSequencer& sequencer = fakeSequencer();
	std::lock_guard<std::mutex> lock(sequencer.mutex);
	for (int candidate = 0;; ++candidate)
	{
		bool taken = false;
		for (const int live : sequencer.livePorts)
		{
			if (live == candidate) { taken = true; break; }
		}
		if (!taken)
		{
			sequencer.livePorts.push_back(candidate);
			return candidate;
		}
	}
}

void deleteFakePort(int port)
{
	FakeSequencer& sequencer = fakeSequencer();
	std::lock_guard<std::mutex> lock(sequencer.mutex);
	for (auto it = sequencer.livePorts.begin(); it != sequencer.livePorts.end(); ++it)
	{
		if (*it == port) { sequencer.livePorts.erase(it); break; }
	}
}

bool isFakePortLive(int port)
{
	FakeSequencer& sequencer = fakeSequencer();
	std::lock_guard<std::mutex> lock(sequencer.mutex);
	for (const int live : sequencer.livePorts)
	{
		if (live == port) { return true; }
	}
	return false;
}

std::vector<RecordedEvent> takeFakeEvents()
{
	FakeSequencer& sequencer = fakeSequencer();
	std::lock_guard<std::mutex> lock(sequencer.mutex);
	return sequencer.events;
}

int fakeOutputCalls()
{
	FakeSequencer& sequencer = fakeSequencer();
	std::lock_guard<std::mutex> lock(sequencer.mutex);
	return sequencer.outputCalls;
}

int fakeOutputErrors()
{
	FakeSequencer& sequencer = fakeSequencer();
	std::lock_guard<std::mutex> lock(sequencer.mutex);
	return sequencer.outputErrors;
}

bool waitForFakeEvents(int count)
{
	FakeSequencer& sequencer = fakeSequencer();
	std::unique_lock<std::mutex> lock(sequencer.mutex);
	return sequencer.changed.wait_for(lock, std::chrono::seconds(15),
		[&sequencer, count] { return static_cast<int>(sequencer.events.size()) >= count; });
}

bool waitForFakeOutputCalls(int count)
{
	FakeSequencer& sequencer = fakeSequencer();
	std::unique_lock<std::mutex> lock(sequencer.mutex);
	return sequencer.changed.wait_for(lock, std::chrono::seconds(15),
		[&sequencer, count] { return sequencer.outputCalls >= count
			|| sequencer.outputErrors > 0; });
}

//! The worker's rendezvous with the test thread inside the lookup-to-submit
//! window. The hook (on the worker thread) reports whether the sequencer
//! mutex was free in that window: free means a removal on another thread
//! CAN complete there (the bug); held by the worker itself means it cannot
//! (the fix). Either way the report is exact, not timed.
struct LookupGate
{
	std::mutex mutex;
	std::condition_variable changed;
	enum class State { None, WindowOpen, MutexHeld, RemovalDone };
	State state = State::None;
};

LookupGate& lookupGate()
{
	static LookupGate gate;
	return gate;
}

MidiAlsaSeq* g_hookClient = nullptr;
std::atomic<bool> g_hookArmed{false};

void setGateState(LookupGate::State state)
{
	LookupGate& gate = lookupGate();
	{
		std::lock_guard<std::mutex> lock(gate.mutex);
		gate.state = state;
	}
	gate.changed.notify_all();
}

LookupGate::State waitForHookReport()
{
	LookupGate& gate = lookupGate();
	std::unique_lock<std::mutex> lock(gate.mutex);
	const bool reported = gate.changed.wait_for(lock, std::chrono::seconds(15),
		[&gate] { return gate.state != LookupGate::State::None; });
	return reported ? gate.state : LookupGate::State::None;
}

//! Runs on the sequencer worker thread, right after the source port id was
//! read and before the event is submitted (the product's test seam). Once
//! per arming. If the mutex is free, another thread's removePort() could
//! complete here, so the hook holds the window open for the test thread to
//! do exactly that; if the worker holds the mutex, the window is closed
//! and the hook simply lets the submission proceed.
void afterPortLookupHook()
{
	if (!g_hookArmed.exchange(false, std::memory_order_acq_rel)) { return; }
	MidiAlsaSeq* client = g_hookClient;
	if (client == nullptr) { return; }
	QMutex& mutex = client->seqMutexForTesting();
	if (mutex.tryLock())
	{
		mutex.unlock();
		setGateState(LookupGate::State::WindowOpen);
		LookupGate& gate = lookupGate();
		std::unique_lock<std::mutex> lock(gate.mutex);
		gate.changed.wait_for(lock, std::chrono::seconds(15),
			[&gate] { return gate.state == LookupGate::State::RemovalDone; });
	}
	else
	{
		setGateState(LookupGate::State::MutexHeld);
	}
}

void armLookupHook(MidiAlsaSeq* client)
{
	LookupGate& gate = lookupGate();
	{
		std::lock_guard<std::mutex> lock(gate.mutex);
		gate.state = LookupGate::State::None;
	}
	g_hookClient = client;
	g_hookArmed.store(true, std::memory_order_release);
	client->setAfterPortLookupHookForTesting(&afterPortLookupHook);
}

void disarmLookupHook(MidiAlsaSeq* client)
{
	g_hookArmed.store(false, std::memory_order_release);
	if (client != nullptr) { client->setAfterPortLookupHookForTesting(nullptr); }
	g_hookClient = nullptr;
}

#endif // LMMS_HAVE_ALSA

} // namespace

#ifdef LMMS_HAVE_ALSA
// The fake ALSA sequencer for this binary (the interposition MidiOutTimingTest
// uses): every call MidiAlsaSeq makes is answered deterministically, port ids
// are recycled, and snd_seq_event_output records the submitted event or
// fails when the source port is gone.
extern "C" int snd_seq_open(snd_seq_t** handle, const char*, int, int)
{
	*handle = reinterpret_cast<snd_seq_t*>(fakeSeqStorage());
	return 0;
}
extern "C" int snd_seq_close(snd_seq_t*) { return 0; }
extern "C" int snd_seq_set_client_name(snd_seq_t*, const char*) { return 0; }
extern "C" int snd_seq_alloc_queue(snd_seq_t*) { return 0; }
extern "C" int snd_seq_free_queue(snd_seq_t*, int) { return 0; }
extern "C" int snd_seq_control_queue(snd_seq_t*, int, int, int, snd_seq_event_t*) { return 0; }
extern "C" int snd_seq_queue_tempo_malloc(snd_seq_queue_tempo_t** ptr)
{
	*ptr = static_cast<snd_seq_queue_tempo_t*>(std::calloc(1, 1024));
	return *ptr != nullptr ? 0 : -1;
}
extern "C" void snd_seq_queue_tempo_free(snd_seq_queue_tempo_t* ptr) { std::free(ptr); }
extern "C" int snd_seq_set_queue_tempo(snd_seq_t*, int, snd_seq_queue_tempo_t*) { return 0; }
extern "C" int snd_seq_queue_timer_malloc(snd_seq_queue_timer_t** ptr)
{
	*ptr = static_cast<snd_seq_queue_timer_t*>(std::calloc(1, 1024));
	return *ptr != nullptr ? 0 : -1;
}
extern "C" void snd_seq_queue_timer_free(snd_seq_queue_timer_t* ptr) { std::free(ptr); }
extern "C" int snd_seq_get_queue_timer(snd_seq_t*, int, snd_seq_queue_timer_t*) { return 0; }
extern "C" int snd_seq_set_queue_timer(snd_seq_t*, int, snd_seq_queue_timer_t*) { return 0; }
extern "C" int snd_seq_drain_output(snd_seq_t*) { return 0; }
extern "C" int snd_seq_event_output(snd_seq_t*, snd_seq_event_t* ev)
{
	FakeSequencer& sequencer = fakeSequencer();
	{
		std::lock_guard<std::mutex> lock(sequencer.mutex);
		++sequencer.outputCalls;
		bool live = false;
		for (const int port : sequencer.livePorts)
		{
			if (port == ev->source.port) { live = true; break; }
		}
		if (!live)
		{
			++sequencer.outputErrors;
			sequencer.changed.notify_all();
			return -2; // -ENOENT: no such port, as the kernel answers
		}
		RecordedEvent recorded;
		recorded.sourcePort = ev->source.port;
		recorded.key = ev->data.note.note;
		recorded.velocity = ev->data.note.velocity;
		sequencer.events.push_back(recorded);
	}
	sequencer.changed.notify_all();
	return 1;
}
extern "C" int snd_seq_poll_descriptors_count(snd_seq_t*, short) { return 1; }
extern "C" int snd_seq_poll_descriptors(snd_seq_t*, struct pollfd* fds, unsigned int, short)
{
	if (fds != nullptr) { fds[0] = {-1, POLLIN, 0}; }
	return 1;
}
extern "C" int snd_seq_event_input_pending(snd_seq_t*, int) { return 0; }
extern "C" int snd_seq_event_input(snd_seq_t*, snd_seq_event_t** ev)
{
	if (ev != nullptr) { *ev = nullptr; }
	return -1;
}
extern "C" int snd_seq_client_info_malloc(snd_seq_client_info_t** ptr)
{
	*ptr = static_cast<snd_seq_client_info_t*>(std::calloc(1, 1024));
	return *ptr != nullptr ? 0 : -1;
}
extern "C" void snd_seq_client_info_free(snd_seq_client_info_t* ptr) { std::free(ptr); }
extern "C" int snd_seq_query_next_client(snd_seq_t*, snd_seq_client_info_t*) { return -1; }
extern "C" int snd_seq_port_info_malloc(snd_seq_port_info_t** ptr)
{
	*ptr = static_cast<snd_seq_port_info_t*>(std::calloc(1, 1024));
	return *ptr != nullptr ? 0 : -1;
}
extern "C" void snd_seq_port_info_free(snd_seq_port_info_t* ptr) { std::free(ptr); }
extern "C" int snd_seq_query_next_port(snd_seq_t*, snd_seq_port_info_t*) { return -1; }
extern "C" int snd_seq_get_port_info(snd_seq_t*, int, snd_seq_port_info_t*) { return 0; }
extern "C" int snd_seq_set_port_info(snd_seq_t*, int, snd_seq_port_info_t*) { return 0; }
extern "C" int snd_seq_create_simple_port(snd_seq_t*, const char*, unsigned int, unsigned int)
{
	return createFakePort();
}
extern "C" int snd_seq_delete_simple_port(snd_seq_t*, int port)
{
	deleteFakePort(port);
	return 0;
}
#endif // LMMS_HAVE_ALSA

class MidiAlsaSeqPortReuseTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(Engine::audioEngine() != nullptr);
		Engine::audioEngine()->audioDev()->stopProcessing();
		QVERIFY(!Engine::audioEngine()->audioDev()->isRunning());
	}

	void cleanupTestCase()
	{
		disarmLookupHook(nullptr);
		Engine::destroy();
	}

#ifdef LMMS_HAVE_ALSA
	//! Drives one queued note-on through the lookup-to-submit window while
	//! this thread removes the note's port. With @a recreatePort the fake
	//! kernel hands the freed id to a new port, as ALSA may. Returns what
	//! the worker reported about the window and leaves the outcome in the
	//! fake recorder for the caller to assert on. Exactly one event is
	//! queued; the hook fires for it alone.
	LookupGate::State runRemovalScenario(bool recreatePort, int key)
	{
		resetFakeSequencer();
		MidiAlsaSeq client;
		if (!client.isRunning()) { return LookupGate::State::None; }
		MidiPort portA(QStringLiteral("new-p15-114 A"), &client, nullptr, nullptr, MidiPort::Mode::Output);
		const int idA = 0; // the fake hands out the smallest free id
		if (!isFakePortLive(idA)) { return LookupGate::State::None; }

		armLookupHook(&client);
		client.processOutEvent(MidiEvent(MidiNoteOn, 0, static_cast<qint16>(key), 100), TimePos(), &portA);
		const LookupGate::State reported = waitForHookReport();

		if (reported == LookupGate::State::WindowOpen)
		{
			// The removal really can complete inside the window. Do it,
			// then let the worker submit whatever it still holds.
			client.removePort(&portA);
			std::unique_ptr<MidiPort> portB;
			if (recreatePort)
			{
				portB = std::make_unique<MidiPort>(QStringLiteral("new-p15-114 B"),
					&client, nullptr, nullptr, MidiPort::Mode::Output);
				if (!isFakePortLive(idA)) { return LookupGate::State::None; } // the freed id, reused by B
			}
			setGateState(LookupGate::State::RemovalDone);
			if (!waitForFakeOutputCalls(1)) { return LookupGate::State::None; }
		}
		else if (reported == LookupGate::State::MutexHeld)
		{
			// The worker holds the sequencer mutex across the window, so
			// the removal serialized after the submission. The event has
			// left from the live port; removing now is the normal path.
			if (!waitForFakeEvents(1)) { return LookupGate::State::None; }
			client.removePort(&portA);
		}
		disarmLookupHook(&client);
		return reported;
	}

	//! The finding itself: the port is removed between the lookup and the
	//! submission and its id is reused by another port. The queued event
	//! must not be sent from that other port - with the window open it is
	//! (RED); with the mutex held across the window the submission already
	//! left from the live port before the removal could run (GREEN).
	void queuedEventIsNotSentFromAReusedPortId()
	{
		const LookupGate::State reported = runRemovalScenario(true, 60);
		QVERIFY(reported != LookupGate::State::None);
		QCOMPARE(fakeOutputErrors(), 0);
		if (reported == LookupGate::State::WindowOpen)
		{
			QVERIFY(takeFakeEvents().empty());
		}
		else
		{
			const std::vector<RecordedEvent> events = takeFakeEvents();
			QCOMPARE(static_cast<int>(events.size()), 1);
			QCOMPARE(events.front().sourcePort, 0);
			QCOMPARE(events.front().key, 60);
		}
	}

	//! The sibling shape when nothing reuses the id: the removal inside the
	//! window must not leave the worker submitting with a dead source port
	//! (the fake kernel answers ENOENT, as ALSA does).
	void queuedEventIsNotSubmittedToADeletedPort()
	{
		const LookupGate::State reported = runRemovalScenario(false, 62);
		QVERIFY(reported != LookupGate::State::None);
		QCOMPARE(fakeOutputErrors(), 0);
		if (reported == LookupGate::State::WindowOpen)
		{
			QVERIFY(takeFakeEvents().empty());
			QCOMPARE(fakeOutputCalls(), 0);
		}
		else
		{
			const std::vector<RecordedEvent> events = takeFakeEvents();
			QCOMPARE(static_cast<int>(events.size()), 1);
			QCOMPARE(events.front().sourcePort, 0);
			QCOMPARE(events.front().key, 62);
		}
	}

	//! Normal path, no race: with the hook disarmed a queued event is sent
	//! from its port exactly as before.
	void queuedEventIsSentFromItsOwnPort()
	{
		resetFakeSequencer();
		MidiAlsaSeq client;
		QVERIFY(client.isRunning());
		MidiPort port(QStringLiteral("new-p15-114 D"), &client, nullptr, nullptr, MidiPort::Mode::Output);

		client.processOutEvent(MidiEvent(MidiNoteOn, 0, 64, 100), TimePos(), &port);

		QVERIFY(waitForFakeEvents(1));
		const std::vector<RecordedEvent> events = takeFakeEvents();
		QCOMPARE(static_cast<int>(events.size()), 1);
		QCOMPARE(events.front().sourcePort, 0);
		QCOMPARE(events.front().key, 64);
		QCOMPARE(fakeOutputErrors(), 0);
	}
#endif // LMMS_HAVE_ALSA
};

QTEST_GUILESS_MAIN(MidiAlsaSeqPortReuseTest)
#include "MidiAlsaSeqPortReuseTest.moc"
