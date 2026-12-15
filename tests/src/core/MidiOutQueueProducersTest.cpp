/* Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later. */

/*! cluster new-p14-167-port: the realtime MIDI output queue has two producers. The note path pushes from
 *  the render thread (InstrumentTrack -> MidiPort::processOutEvent -> MidiAlsaSeq::enqueueOutEvent) and a
 *  bank/program change pushes from the main thread (MidiPort::sendOutputPatch, same client path). push()
 *  used to read the producer position and write it back, so two producers claimed the same slot: one of
 *  the two accepted events was overwritten and never reached the consumer, and the consumer could copy a
 *  slot the other producer was still writing. Both accepted events must arrive, intact.
 *
 *  The push hook holds the first producer exactly in that window, so the loss is deterministic - no
 *  sleep, no clock and no hope-for-a-race - and the oracle is the two events themselves. */

#include "MidiOutQueue.h"

#include <QtTest>
#include <atomic>
#include <thread>

#include <QSemaphore>

using lmms::MidiEvent;
using lmms::MidiOutQueue;
using lmms::TimePos;

namespace
{
//! Holds the first producer between its read of the producer position and its claim of the slot. The
//! timeout only bounds a failure; nothing waits on it.
struct TwoProducerHold
{
	QSemaphore entered;
	QSemaphore release;
	std::atomic<bool> holdNext{true};
	std::atomic<bool> timedOut{false};

	void hook()
	{
		if (!holdNext.exchange(false)) { return; }
		entered.release();
		if (!release.tryAcquire(1, 10000)) { timedOut.store(true); }
	}
};
TwoProducerHold* g_twoProducerHold = nullptr;

void holdFirstPushHook()
{
	if (g_twoProducerHold != nullptr) { g_twoProducerHold->hook(); }
}
} // namespace

class MidiOutQueueProducersTest : public QObject
{
	Q_OBJECT

private slots:
	void twoProducersKeepEveryAcceptedEvent()
	{
		MidiOutQueue queue;
		TwoProducerHold hold;
		g_twoProducerHold = &hold;
		queue.setPushHookForTesting(&holdFirstPushHook);
		const MidiEvent audio(lmms::MidiNoteOn, 0, 70, 100);
		const MidiEvent patch(lmms::MidiNoteOn, 0, 71, 101);
		bool audioAccepted = false;
		std::thread audioPath([&] { audioAccepted = queue.push(audio, TimePos(), nullptr); });
		const bool reached = hold.entered.tryAcquire(1, 10000);
		const bool patchAccepted = reached && queue.push(patch, TimePos(), nullptr);
		hold.release.release();
		audioPath.join();
		queue.setPushHookForTesting(nullptr);
		g_twoProducerHold = nullptr;

		QVERIFY2(reached, "the audio path's producer never reached the queue");
		QVERIFY2(!hold.timedOut.load(), "the held producer was never released");
		QVERIFY2(audioAccepted, "the audio path's push was refused by a queue that was not full");
		QVERIFY2(patchAccepted, "the main thread's push was refused by a queue that was not full");
		MidiOutQueue::Command delivered[2];
		int count = 0;
		while (count < 2 && queue.pop(delivered[count])) { ++count; }
		QVERIFY2(count == 2, "a producer's accepted event was overwritten and never reached the consumer");
		const auto has = [&delivered](int key, int velocity) {
			for (const auto& command : delivered)
			{
				if (command.event.key() == key && command.event.velocity() == velocity) { return true; }
			}
			return false;
		};
		QVERIFY2(has(70, 100), "the audio thread's event did not arrive intact");
		QVERIFY2(has(71, 101), "the main thread's event did not arrive intact");
		QCOMPARE(static_cast<qulonglong>(queue.overflowCount()), 0ull);
	}

	//! Round 3, the reviewer's stale-claim case: a producer that read its position before another producer
	//! claimed it, and whose event the consumer then delivered, must re-read the claim position instead of
	//! measuring the distance from the position it no longer owns - that unsigned difference wraps and
	//! refuses an event although the queue is empty. Held at the push hook, the case is deterministic: the
	//! held push is accepted, its event is delivered intact, and no refusal is counted.
	void aStaleClaimPositionIsRetriedNotRefused()
	{
		MidiOutQueue queue;
		TwoProducerHold hold;
		g_twoProducerHold = &hold;
		queue.setPushHookForTesting(&holdFirstPushHook);
		const MidiEvent held(lmms::MidiNoteOn, 0, 72, 96);
		const MidiEvent other(lmms::MidiNoteOn, 0, 73, 97);
		bool heldAccepted = false;
		std::thread audioPath([&] { heldAccepted = queue.push(held, TimePos(), nullptr); });
		const bool reached = hold.entered.tryAcquire(1, 10000);
		const bool otherAccepted = reached && queue.push(other, TimePos(), nullptr);
		MidiOutQueue::Command command;
		const bool otherDelivered = otherAccepted && queue.pop(command);
		const int otherKey = otherDelivered ? command.event.key() : -1;
		hold.release.release();
		audioPath.join();
		queue.setPushHookForTesting(nullptr);
		g_twoProducerHold = nullptr;

		QVERIFY2(reached, "the stalled producer never reached the queue");
		QVERIFY2(!hold.timedOut.load(), "the stalled producer was never released");
		QVERIFY2(otherDelivered, "the second producer's event was not delivered while the first was held");
		QCOMPARE(otherKey, 73);
		QVERIFY2(heldAccepted,
			"the held push was refused although the queue had room: its claim position was stale");
		QCOMPARE(static_cast<qulonglong>(queue.overflowCount()), 0ull);
		QVERIFY2(queue.pop(command), "the held producer's event never arrived");
		QCOMPARE(int(command.event.key()), 72);
		QCOMPARE(int(command.event.velocity()), 96);
	}
};

QTEST_GUILESS_MAIN(MidiOutQueueProducersTest)
#include "MidiOutQueueProducersTest.moc"
