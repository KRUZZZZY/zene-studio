/*
 * RetroMidiRingTest.cpp - invariants of the bounded, event-typed ring behind
 *                         retrospective MIDI capture (owner item 14)
 *
 * Copyright (c) 2026 LMMS developers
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

#include "RetroMidiRing.h"

#include <QtTest>

#include <atomic>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <thread>
#include <vector>

#include "Midi.h"
#include "AllocationProbe.h"

using lmms::RetroMidiEvent;
using lmms::RetroMidiRing;

namespace
{

qulonglong asNumber(std::size_t value) { return static_cast<qulonglong>(value); }

//! A deterministic event whose fields encode \a index, so a copied window can
//! be checked for content and order at once.
RetroMidiEvent testEvent(std::uint64_t index)
{
	RetroMidiEvent event{};
	event.tick = static_cast<std::uint32_t>(index);
	// The whole source identity, not one field of it: a copy that loses the
	// client or the backend must not compare equal (cluster new-p14-243).
	event.source.client = static_cast<std::uint16_t>(index % 5);
	event.source.port = static_cast<std::uint16_t>(index % 7);
	event.type = lmms::MidiNoteOn;
	event.channel = static_cast<std::uint8_t>(index % 16);
	event.param1 = static_cast<std::uint8_t>(index % 61);
	event.param2 = static_cast<std::uint8_t>((index * 7) % 128);
	return event;
}

bool sameEvent(const RetroMidiEvent& left, const RetroMidiEvent& right)
{
	return left.tick == right.tick && left.source == right.source && left.type == right.type
			&& left.channel == right.channel && left.param1 == right.param1
			&& left.param2 == right.param2 && left.flags == right.flags;
}

//! Bounded wait for a flag another thread sets: yields, never sleeps and never
//! consults a clock, so it bounds a hang instead of deciding the outcome.
bool waitForFlag(const std::atomic<bool>& flag)
{
	for (int spin = 0; spin < 2000000; ++spin)
	{
		if (flag.load(std::memory_order_acquire)) { return true; }
		std::this_thread::yield();
	}
	return flag.load(std::memory_order_acquire);
}

} // namespace


class RetroMidiRingTest : public QObject
{
	Q_OBJECT

private slots:
	//! cluster new-p10-333: push() runs on the MIDI thread, so every atomic it
	//! touches must be lock-free - where a 64-bit atomic is served with an
	//! internal lock, that lock lands on the MIDI thread. The header machine
	//! checks the premise after the class; this pins the check, and shows that
	//! it is a check and not a constant.
	void theProducerCountersAreLockFree()
	{
		QVERIFY(RetroMidiRing::producerCountersAreLockFree());
		QVERIFY(RetroMidiRing::atomicOfTypeIsLockFree<std::uint64_t>());
		QVERIFY(RetroMidiRing::atomicOfTypeIsLockFree<std::uint32_t>());
		QVERIFY(RetroMidiRing::atomicOfTypeIsLockFree<bool>());

		// A type this target cannot serve lock-free answers false: that is the
		// answer the header refuses to build with, so the check discriminates.
		struct NeedsALock { char bytes[64]; };
		QVERIFY(!RetroMidiRing::atomicOfTypeIsLockFree<NeedsALock>());
	}

	//! Capacity is rounded up to a power of two and never below the request.
	void Capacity_IsPowerOfTwoAndAtLeastRequested()
	{
		RetroMidiRing small{1000};
		QCOMPARE(asNumber(small.capacity()), asNumber(1024));
		QVERIFY(small.capacity() >= 1000);
		QVERIFY((small.capacity() & (small.capacity() - 1)) == 0);

		RetroMidiRing exact{1u << 16};
		QCOMPARE(asNumber(exact.capacity()), asNumber(1u << 16));

		RetroMidiRing degenerate{0};
		QCOMPARE(asNumber(degenerate.capacity()), asNumber(1));
	}

	// Past the largest power of two a size_t holds, `result <<= 1` wrapped to
	// zero and the loop never ended, so constructing the ring never returned.
	// SampleFrameRingBuffer, RetroAudioRing and RecordRingBuffer already refuse
	// such a value; this ring must refuse it too.
	//
	// The capacity is read through a volatile on purpose: as a literal the
	// compiler constant-folds the shift loop, and the folded result would be
	// caught by the std::make_unique allocation instead while the runtime path
	// still spins forever.
	void refusesACapacityThatCannotBeRoundedUp()
	{
		volatile std::size_t beyondLargestPowerOfTwo = (std::numeric_limits<std::size_t>::max() >> 1) + 2;
		QVERIFY_EXCEPTION_THROWN({ RetroMidiRing ring(beyondLargestPowerOfTwo); },
			std::length_error);
	}

	//! A fresh ring holds nothing and reports no loss.
	void Empty_OnConstruction()
	{
		RetroMidiRing ring{64};
		QCOMPARE(asNumber(ring.bufferedCount()), asNumber(0));
		QCOMPARE(asNumber(ring.overwrittenCount()), asNumber(0));
		QCOMPARE(asNumber(ring.pausedDropCount()), asNumber(0));

		RetroMidiEvent out = testEvent(999);
		QCOMPARE(asNumber(ring.copyOut(&out, 1)), asNumber(0));
		QCOMPARE(static_cast<unsigned>(out.tick), 999u);  // untouched
	}

	//! Signed transport ticks retain negative positions instead of converting
	//! through uint32_t and wrapping the signed ordering used by capture windows.
	void SignedTicks_RetainTheirValue()
	{
		static_assert(std::is_same_v<decltype(RetroMidiEvent::tick), lmms::tick_t>);
		RetroMidiRing ring{2};
		RetroMidiEvent event = testEvent(0);
		event.tick = static_cast<lmms::tick_t>(-1);
		QVERIFY(ring.push(event));
		RetroMidiEvent out{};
		QCOMPARE(asNumber(ring.copyOut(&out, 1)), asNumber(1));
		QCOMPARE(out.tick, static_cast<lmms::tick_t>(-1));
	}

	//! The slot is exactly the 16 bytes the capacity budget is written in.
	void Element_IsSixteenBytes()
	{
		QCOMPARE(sizeof(RetroMidiEvent), static_cast<std::size_t>(16));
	}

	//! Filling past capacity keeps the LAST N events, in arrival order.
	void Full_KeepsTheMostRecentWindowAndCountsTheRest()
	{
		constexpr std::size_t capacity = 64;
		RetroMidiRing ring{capacity};

		for (std::uint64_t i = 0; i < 100; ++i)
		{
			QVERIFY(ring.push(testEvent(i)));
		}

		QCOMPARE(asNumber(ring.bufferedCount()), asNumber(capacity));
		QCOMPARE(asNumber(ring.overwrittenCount()), asNumber(36));  // 100 - 64

		std::vector<RetroMidiEvent> out(capacity);
		QCOMPARE(asNumber(ring.copyOut(out.data(), out.size())), asNumber(capacity));
		for (std::size_t i = 0; i < capacity; ++i)
		{
			QVERIFY(sameEvent(out[i], testEvent(36 + i)));
		}
	}

	//! copyOut() is clamped by the caller's buffer and reports honestly.
	void CopyOut_IsClampedByTheBufferTheCallerOffers()
	{
		RetroMidiRing ring{64};
		for (std::uint64_t i = 0; i < 10; ++i) { QVERIFY(ring.push(testEvent(i))); }

		std::vector<RetroMidiEvent> out(4);
		QCOMPARE(asNumber(ring.copyOut(out.data(), out.size())), asNumber(4));
		for (std::size_t i = 0; i < out.size(); ++i) { QVERIFY(sameEvent(out[i], testEvent(i))); }

		QCOMPARE(asNumber(ring.copyOut(nullptr, 4)), asNumber(0));
		QCOMPARE(asNumber(ring.copyOut(out.data(), 0)), asNumber(0));
	}

	//! Many wraps do not disturb the order of the retained window.
	void WrapAround_PreservesArrivalOrder()
	{
		constexpr std::size_t capacity = 64;
		RetroMidiRing ring{capacity};

		std::vector<RetroMidiEvent> out(capacity);
		for (std::uint64_t round = 0; round < 20; ++round)
		{
			for (std::uint64_t i = 0; i < 50; ++i)
			{
				QVERIFY(ring.push(testEvent(round * 50 + i)));
			}

			const std::uint64_t pushed = round * 50 + 50;
			const std::size_t retained = pushed < capacity ? pushed : capacity;
			QCOMPARE(asNumber(ring.copyOut(out.data(), out.size())), asNumber(retained));
			// The retained window ends at the event just pushed.
			const std::uint64_t last = pushed - 1;
			for (std::size_t i = 0; i < retained; ++i)
			{
				QVERIFY(sameEvent(out[i], testEvent(last - retained + 1 + i)));
			}
		}
		QCOMPARE(asNumber(ring.overwrittenCount()), asNumber(20 * 50 - capacity));
	}

	//! A snapshot request stops the producer, is acknowledged by the next push,
	//! and the window the snapshot sees is the one from before the request.
	void Snapshot_PausesTheProducerAndCountsWhatItDropped()
	{
		RetroMidiRing ring{64};
		for (std::uint64_t i = 0; i < 8; ++i) { QVERIFY(ring.push(testEvent(i))); }

		ring.beginSnapshot();
		QVERIFY(!ring.writerIdle());  // the producer has not looked yet

		QVERIFY(!ring.push(testEvent(8)));  // dropped, and that acknowledges the snapshot
		QVERIFY(ring.writerIdle());
		QCOMPARE(asNumber(ring.pausedDropCount()), asNumber(1));

		std::vector<RetroMidiEvent> out(64);
		QCOMPARE(asNumber(ring.copyOut(out.data(), out.size())), asNumber(8));
		for (std::size_t i = 0; i < 8; ++i) { QVERIFY(sameEvent(out[i], testEvent(i))); }
		QCOMPARE(asNumber(ring.overwrittenCount()), asNumber(0));  // nothing overlapped

		ring.endSnapshot();
		QVERIFY(!ring.writerIdle());
		QVERIFY(ring.push(testEvent(9)));  // the producer is running again
		QCOMPARE(asNumber(ring.bufferedCount()), asNumber(9));
	}

	//! cluster new-p16-188: a request that lands while a push is ALREADY under
	//! way must not wait for a later push to acknowledge it. The producer read
	//! the pending flag while it was still false, so it can never acknowledge
	//! that request - but once its push has finished it is idle and the ring is
	//! stable. The interleaving is driven, not raced: the pre-write test seam
	//! publishes the request exactly where a racing consumer would, between the
	//! producer's snapshot check and its first slot write.
	void SnapshotRacedByAnInFlightPush_ReportsTheWriterIdleWithoutALaterEvent()
	{
		RetroMidiRing ring{64};
		for (std::uint64_t i = 0; i < 4; ++i) { QVERIFY(ring.push(testEvent(i))); }

		struct RequestFromInsidePush
		{
			RetroMidiRing* ring;
			bool requested;
			bool idleWhileInFlight;
		} state{&ring, false, false};

		RetroMidiRing::setPushTestHook([](void* context)
		{
			auto* state = static_cast<RequestFromInsidePush*>(context);
			state->ring->beginSnapshot();
			state->requested = true;
			state->idleWhileInFlight = state->ring->writerIdle();
		}, &state);

		// The push passes its snapshot check, the request lands, the push writes.
		QVERIFY(ring.push(testEvent(4)));
		RetroMidiRing::setPushTestHook(nullptr, nullptr);
		QVERIFY(state.requested);
		// The push never saw the request: it dropped nothing...
		QCOMPARE(asNumber(ring.pausedDropCount()), asNumber(0));
		// ...and the request is not satisfied while that push is still writing.
		QVERIFY(!state.idleWhileInFlight);

		// The push is over, so the producer is idle and the ring is stable: the
		// request must not wait for an event that may never arrive.
		QVERIFY(ring.writerIdle());

		std::vector<RetroMidiEvent> out(8);
		QCOMPARE(asNumber(ring.copyOut(out.data(), out.size())), asNumber(5));
		QVERIFY(sameEvent(out[4], testEvent(4)));  // the raced push kept its event
		QCOMPARE(asNumber(ring.refusedSnapshots()), asNumber(0));

		ring.endSnapshot();
	}

	//! The "a push was under way when the request was published" record belongs
	//! to one request. The next request, published with the producer idle, must
	//! still wait for the producer to acknowledge it (cluster new-p16-188).
	void SnapshotRacedRecord_DoesNotLeakIntoTheNextRequest()
	{
		RetroMidiRing ring{64};

		struct RequestFromInsidePush
		{
			RetroMidiRing* ring;
			bool requested;
		} state{&ring, false};

		RetroMidiRing::setPushTestHook([](void* context)
		{
			auto* state = static_cast<RequestFromInsidePush*>(context);
			state->ring->beginSnapshot();
			state->requested = true;
		}, &state);
		QVERIFY(ring.push(testEvent(0)));
		RetroMidiRing::setPushTestHook(nullptr, nullptr);
		QVERIFY(state.requested);
		QVERIFY(ring.writerIdle());
		ring.endSnapshot();

		ring.beginSnapshot();
		QVERIFY(!ring.writerIdle());  // the producer has not looked yet
		QVERIFY(!ring.push(testEvent(1)));  // dropped, and that acknowledges it
		QVERIFY(ring.writerIdle());
		QCOMPARE(asNumber(ring.pausedDropCount()), asNumber(1));
		ring.endSnapshot();
	}

	//! cluster new-p16-188 (round 2, the review's window): a push reads the old
	//! pending flag and finishes AFTER the request is published but BEFORE the
	//! request has finished recording anything about the writer. It acknowledges
	//! no epoch and no later event arrives - writerIdle() must still become true
	//! once that push is over, or the snapshot waits forever. Two bounded
	//! handshakes (no sleep, no clock) put the push's completion inside
	//! beginSnapshot()'s publication window, which is exactly the ordering the
	//! round-1 sample of the in-flight flag lost.
	void SnapshotRacedByAPushThatFinishesWhileTheRequestIsPublished()
	{
		RetroMidiRing ring{64};
		for (std::uint64_t i = 0; i < 4; ++i) { QVERIFY(ring.push(testEvent(i))); }

		struct State
		{
			std::atomic<bool> paused{false};    // the push is past its snapshot check
			std::atomic<bool> release{false};   // the request lets the push write
			std::atomic<bool> finished{false};  // push() has returned
		} state;

		RetroMidiRing::setPushTestHook([](void* context)
		{
			auto* state = static_cast<State*>(context);
			state->paused.store(true, std::memory_order_release);
			while (!state->release.load(std::memory_order_acquire)) { std::this_thread::yield(); }
		}, &state);

		std::thread producer([&ring, &state]
		{
			ring.push(testEvent(4));
			state.finished.store(true, std::memory_order_release);
		});

		const bool paused = waitForFlag(state.paused);

		// Runs inside beginSnapshot() after the request is published: it lets
		// the paused push finish before beginSnapshot() returns.
		RetroMidiRing::setSnapshotTestHook([](void* context)
		{
			auto* state = static_cast<State*>(context);
			state->release.store(true, std::memory_order_release);
			waitForFlag(state->finished);
		}, &state);

		ring.beginSnapshot();
		RetroMidiRing::setSnapshotTestHook(nullptr, nullptr);
		RetroMidiRing::setPushTestHook(nullptr, nullptr);
		producer.join();

		QVERIFY(paused);
		QVERIFY(state.finished.load(std::memory_order_acquire));
		// The push never saw the request and acknowledged nothing, and no event
		// has arrived since - but it is over, so the writer is idle for it.
		QVERIFY(ring.writerIdle());

		std::vector<RetroMidiEvent> out(8);
		QCOMPARE(asNumber(ring.copyOut(out.data(), out.size())), asNumber(5));
		QVERIFY(sameEvent(out[4], testEvent(4)));
		QCOMPARE(asNumber(ring.refusedSnapshots()), asNumber(0));

		ring.endSnapshot();
	}

	//! cluster new-p16-188 (round 3): a push that read the old pending flag has
	//! written and published its event and is only a store short of clearing its
	//! in-flight flag when the request is published. The request sees an even
	//! sequence and, if it records only that, cannot tell the push is over once
	//! it clears the flag: nothing is in flight, nothing moved, no ack arrives.
	void SnapshotRacedByAPushInItsTail_BecomesIdleWithoutALaterEvent()
	{
		RetroMidiRing ring{64};
		for (std::uint64_t i = 0; i < 4; ++i) { QVERIFY(ring.push(testEvent(i))); }

		struct Request
		{
			RetroMidiRing* ring;
			bool requested;
		} request{&ring, false};
		RetroMidiRing::setPushTailTestHook([](void* context)
		{
			auto* request = static_cast<Request*>(context);
			request->ring->beginSnapshot();
			request->requested = true;
		}, &request);
		QVERIFY(ring.push(testEvent(4)));
		RetroMidiRing::setPushTailTestHook(nullptr, nullptr);
		QVERIFY(request.requested);

		// The push is over, acknowledged nothing, and no event follows.
		QVERIFY(ring.writerIdle());

		std::vector<RetroMidiEvent> out(8);
		QCOMPARE(asNumber(ring.copyOut(out.data(), out.size())), asNumber(5));
		QVERIFY(sameEvent(out[4], testEvent(4)));
		QCOMPARE(asNumber(ring.refusedSnapshots()), asNumber(0));

		// The request still holds the producer: a later push is dropped.
		QVERIFY(!ring.push(testEvent(5)));
		QCOMPARE(asNumber(ring.pausedDropCount()), asNumber(1));
		QVERIFY(ring.writerIdle());
		QCOMPARE(asNumber(ring.copyOut(out.data(), out.size())), asNumber(5));
		ring.endSnapshot();
	}

	//! cluster new-p16-188 (round 4): the request is published in the last window
	//! of a push that read the old pending flag - after it has cleared its
	//! in-flight flag. Whatever evidence of completion the push leaves must not
	//! already be behind the request's sample, or nothing ever moves it again.
	void SnapshotRacedByAPushAfterItsInFlightClear_BecomesIdleWithoutALaterEvent()
	{
		RetroMidiRing ring{64};
		for (std::uint64_t i = 0; i < 4; ++i) { QVERIFY(ring.push(testEvent(i))); }

		struct Request
		{
			RetroMidiRing* ring;
			bool requested;
		} request{&ring, false};
		RetroMidiRing::setPushEndTestHook([](void* context)
		{
			auto* request = static_cast<Request*>(context);
			request->ring->beginSnapshot();
			request->requested = true;
		}, &request);
		QVERIFY(ring.push(testEvent(4)));
		RetroMidiRing::setPushEndTestHook(nullptr, nullptr);
		QVERIFY(request.requested);

		// The push is over, acknowledged nothing, and no event follows.
		QVERIFY(ring.writerIdle());

		std::vector<RetroMidiEvent> out(8);
		QCOMPARE(asNumber(ring.copyOut(out.data(), out.size())), asNumber(5));
		QVERIFY(sameEvent(out[4], testEvent(4)));
		QCOMPARE(asNumber(ring.refusedSnapshots()), asNumber(0));

		QVERIFY(!ring.push(testEvent(5)));
		QCOMPARE(asNumber(ring.pausedDropCount()), asNumber(1));
		QVERIFY(ring.writerIdle());
		ring.endSnapshot();
	}

	//! copyOut() without a snapshot is still safe: it is the producer that is
	//! moving, not the window, and a torn copy is refused rather than returned.
	void CopyOut_WithoutASnapshotIsSafeWhileTheProducerRuns()
	{
		constexpr std::uint64_t totalEvents = 200000;
		// Capacity exceeds the total, so the window holds every event and the
		// check below is deterministic (nothing is ever overlapped).
		RetroMidiRing ring{1u << 18};

		std::atomic<std::uint64_t> pushed{0};
		std::thread producer([&ring, &pushed] {
			for (std::uint64_t i = 0; i < totalEvents; ++i)
			{
				// The push must NOT sit inside Q_ASSERT: under -DNDEBUG - the
				// release configuration ctest runs this suite in (RelWithDebInfo,
				// unlike the Debug build this test was written in) - Q_ASSERT
				// compiles its argument AWAY, so the producer pushed nothing and
				// the loop below spun until its 300 s timeout instead of failing
				// fast. Measured on 030/retro-capture: 8 slots passed and this one
				// aborted with "Test function timed out". The assertion the author
				// wanted is a QCOMPARE on the count, after the join.
				if (ring.push(testEvent(i))) { pushed.fetch_add(1, std::memory_order_relaxed); }
				if ((i & 0xFFu) == 0) { std::this_thread::yield(); }
			}
		});

		std::vector<RetroMidiEvent> window(1u << 18);
		std::uint64_t received = 0;
		bool sequenceOk = true;
		while (received < totalEvents)
		{
			const auto count = ring.copyOut(window.data(), window.size());
			if (count > received)
			{
				for (std::uint64_t i = received; i < count; ++i)
				{
					if (!sameEvent(window[static_cast<std::size_t>(i)], testEvent(i)))
					{
						sequenceOk = false;
					}
				}
				received = count;
			}
			if (count <= received) { std::this_thread::yield(); }
		}
		producer.join();

		QCOMPARE(static_cast<qulonglong>(pushed.load()), static_cast<qulonglong>(totalEvents));
		QVERIFY(sequenceOk);
		QCOMPARE(static_cast<qulonglong>(received), static_cast<qulonglong>(totalEvents));
		QCOMPARE(asNumber(ring.overwrittenCount()), asNumber(0));
		QCOMPARE(asNumber(ring.pausedDropCount()), asNumber(0));
		// A copy that overlaps a producer write is refused and counted rather
		// than returned torn, so this counter may be non-zero here - it is the
		// honest report of the copy that had to be retried, and it is why the
		// snapshot handshake below exists.
		qInfo("copyOut refusals against a saturated producer: %llu",
				static_cast<unsigned long long>(ring.refusedSnapshots()));
	}

	//! With the producer paused by a snapshot, the copy is taken once, with no
	//! refusal, and the window it returns is coherent and in arrival order.
	void Snapshot_ThenCopyIsTakenWithoutRefusalWhileTheProducerRuns()
	{
		RetroMidiRing ring{1u << 16};

		std::atomic<bool> stop{false};
		std::thread producer([&ring, &stop] {
			for (std::uint64_t i = 0; !stop.load(std::memory_order_relaxed); ++i)
			{
				ring.push(testEvent(i));
				if ((i & 0xFFu) == 0) { std::this_thread::yield(); }
			}
		});

		// A producer that is definitely running, with something to copy.
		while (ring.bufferedCount() == 0) { std::this_thread::yield(); }

		ring.beginSnapshot();
		for (int spin = 0; spin < 1000000 && !ring.writerIdle(); ++spin) { std::this_thread::yield(); }
		QVERIFY(ring.writerIdle());

		std::vector<RetroMidiEvent> window(1u << 16);
		const auto count = ring.copyOut(window.data(), window.size());
		ring.endSnapshot();
		stop.store(true, std::memory_order_relaxed);
		producer.join();

		QVERIFY(count > 0);
		QCOMPARE(asNumber(ring.refusedSnapshots()), asNumber(0));
		for (std::size_t i = 0; i < count; ++i)
		{
			// Arrival order, and each slot holds the event its own tick encodes.
			QCOMPARE(static_cast<qulonglong>(window[i].tick),
					static_cast<qulonglong>(window[0].tick + i));
			QVERIFY(sameEvent(window[i], testEvent(window[i].tick)));
		}
	}

	//! Every producer event is retained, overwritten, or paused exactly once.
	void ConcurrentSnapshot_PreservesAccountingIdentity()
	{
		RetroMidiRing ring{64};
		constexpr std::uint64_t total = 20000;
		std::atomic<std::uint64_t> played{0};
		std::atomic<bool> done{false};
		std::thread producer([&] {
			for (std::uint64_t i = 0; i < total; ++i)
			{
				ring.push(testEvent(i));
				played.fetch_add(1, std::memory_order_relaxed);
			}
			done.store(true, std::memory_order_release);
		});
		std::vector<RetroMidiEvent> window(64);
		while (!done.load(std::memory_order_acquire))
		{
			ring.beginSnapshot();
			for (int spin = 0; spin < 10000 && !ring.writerIdle(); ++spin) { std::this_thread::yield(); }
			if (ring.writerIdle()) { ring.copyOut(window.data(), window.size()); }
			ring.endSnapshot();
		}
		producer.join();
		const auto retained = ring.bufferedCount();
		QCOMPARE(static_cast<qulonglong>(retained + ring.overwrittenCount() + ring.pausedDropCount()),
				static_cast<qulonglong>(played.load(std::memory_order_relaxed)));
	}

	//! The producer path must not allocate (dynamic check on this thread).
	void ProducerPath_DoesNotAllocate()
	{
		RetroMidiRing ring{1u << 16};
		const auto event = testEvent(1);

		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		for (int i = 0; i < 1000; ++i) { ring.push(event); }
		lmms::test::tlCountAllocations = false;

		QCOMPARE(asNumber(lmms::test::tlAllocationCount), asNumber(0));
	}

	//! The consumer path must not allocate either - the caller's buffer is the
	//! caller's memory.
	void SnapshotPath_DoesNotAllocate()
	{
		RetroMidiRing ring{64};
		for (std::uint64_t i = 0; i < 32; ++i) { ring.push(testEvent(i)); }
		std::vector<RetroMidiEvent> out(64);

		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		for (int i = 0; i < 100; ++i)
		{
			ring.beginSnapshot();
			ring.copyOut(out.data(), out.size());
			ring.endSnapshot();
		}
		lmms::test::tlCountAllocations = false;

		QCOMPARE(asNumber(lmms::test::tlAllocationCount), asNumber(0));
	}
};


QTEST_APPLESS_MAIN(RetroMidiRingTest)

#include "RetroMidiRingTest.moc"
