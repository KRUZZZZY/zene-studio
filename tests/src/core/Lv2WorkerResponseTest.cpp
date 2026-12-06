/*
 * Lv2WorkerResponseTest.cpp - a worker reply reaches the plug-in whole or not at all
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product).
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc., 51 Franklin Street,
 * Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

// cluster new-p20-63: a reply is ONE record - a 4-byte length header followed
// by that many payload bytes - and it must reach the plug-in whole.
//
// The producer (respond(), on the worker thread) queues the header and the
// payload, and the ring buffer additionally publishes a record that wraps the
// buffer end in two halves. The consumer (emitResponses(), on the audio thread
// from Lv2Proc::run()) therefore can and does see a length header before the
// declared payload is in the buffer. It must not consume such a record: read
// early, work_response() receives stale bytes and the read pointer is left in
// the middle of a record.
//
// What completeness means here is a byte count, and that is enough because
// there is exactly one writer and it publishes a reply's header and payload
// back to back: no other record's bytes can appear between them, so an
// incomplete record is always at the end of the published region. (A stream
// cannot tell an interrupted record from a short one that is followed by
// another, and nothing in this test pretends otherwise.)
//
// The interruption is injected, never raced: queueResponseBytesForTesting()
// (LMMS_TESTING only) writes raw reply bytes through the producer's own write
// path, so a slot can publish a reply's header, stop there - exactly the state
// a worker thread preempted between its two writes is in - and publish the
// payload afterwards, all on the test thread. The same seam, with
// responseBufferSizeForTesting(), positions the writer at a header or a payload
// that wraps the ring end, which the vendored sequence copy() cannot read
// (ringbuffer.cpp read_space_1() never clamps at the buffer end).
//
// No thread, sleep or timer takes part in any assertion.

#include <QtTest>

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "LmmsSemaphore.h"
#include "Lv2Worker.h"

namespace
{

//! One reply as the plug-in received it.
struct Reply
{
	uint32_t size = 0;
	std::vector<char> bytes;
};

//! The replies emitResponses() handed to the plug-in, in delivery order.
struct ReplyLog
{
	std::vector<Reply> replies;

	void clear() { replies.clear(); }
};

LV2_Worker_Status recordResponse(LV2_Handle handle, uint32_t size,
	const void* data) noexcept
{
	auto* log = static_cast<ReplyLog*>(handle);
	Reply reply;
	reply.size = size;
	const auto* first = static_cast<const char*>(data);
	if (size > 0 && first != nullptr) { reply.bytes.assign(first, first + size); }
	log->replies.push_back(std::move(reply));
	return LV2_WORKER_SUCCESS;
}

//! The worker thread never runs work() in this test: every reply is queued
//! through the producer's write path, so nothing here depends on scheduling.
LV2_Worker_Status idleWork(LV2_Handle, LV2_Worker_Respond_Function,
	LV2_Worker_Respond_Handle, uint32_t, const void*) noexcept
{
	return LV2_WORKER_SUCCESS;
}

const LV2_Worker_Interface kRecordingInterface =
	{ &idleWork, &recordResponse, nullptr };

//! A payload of @a size bytes whose value at @a i is derived from the position,
//! so a reply delivered at the wrong offset cannot compare equal by accident.
std::vector<char> patternedPayload(std::size_t size, unsigned char seed)
{
	std::vector<char> payload(size);
	for (std::size_t i = 0; i < size; ++i)
	{
		payload[i] = static_cast<char>(seed + i * 7u + (i >> 8));
	}
	return payload;
}

//! The four bytes the producer writes ahead of a payload (native order, as
//! Lv2Worker::respond() memcpy's them).
std::vector<char> sizeHeader(uint32_t size)
{
	std::vector<char> header(sizeof(size), '\0');
	std::memcpy(header.data(), &size, sizeof(size));
	return header;
}

//! A worker plus the log its replies land in. The semaphore is declared first
//! so it outlives the worker, whose destructor joins its thread.
struct WorkerUnderTest
{
	ReplyLog log;
	lmms::Semaphore workLock{1};
	lmms::Lv2Worker worker{&workLock, true};

	WorkerUnderTest()
	{
		worker.setHandle(&log);
		worker.setInterface(&kRecordingInterface);
	}
};

//! Queue @a bytes through the producer's own write path, without completing a
//! record: the caller decides when the payload follows its header.
void queueBytes(WorkerUnderTest& uut, const std::vector<char>& bytes)
{
	QVERIFY2(uut.worker.queueResponseBytesForTesting(bytes.data(), bytes.size()),
		"the response ring had no room for the record under test");
}

//! Advance the producer to @a total bytes into the ring by queueing one
//! complete filler reply of that size and draining it. Draining also moves the
//! reader across the ring's half boundary, which is what lets a later write
//! wrap the buffer end.
void positionWriter(WorkerUnderTest& uut, std::uint32_t total)
{
	const std::vector<char> filler =
		patternedPayload(total - std::uint32_t(sizeof(std::uint32_t)), 0x5A);
	QCOMPARE(uut.worker.respond(std::uint32_t(filler.size()), filler.data()),
		LV2_WORKER_SUCCESS);
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
	QCOMPARE(uut.log.replies[0].bytes, filler);
	uut.log.clear();
}

//! Records the request a plug-in's work() callback is handed, and signals the
//! test that the callback ran.
struct WorkProbe
{
	std::vector<char> request;
	lmms::Semaphore done{0};
};

LV2_Worker_Status probeWork(LV2_Handle handle, LV2_Worker_Respond_Function,
	LV2_Worker_Respond_Handle, uint32_t size, const void* data) noexcept
{
	auto* probe = static_cast<WorkProbe*>(handle);
	const auto* first = static_cast<const char*>(data);
	probe->request.clear();
	if (size > 0 && first != nullptr) { probe->request.assign(first, first + size); }
	probe->done.post();
	return LV2_WORKER_SUCCESS;
}

const LV2_Worker_Interface kProbeInterface = { &probeWork, nullptr, nullptr };

//! A worker whose work() callback records the request it received.
struct RequestWorkerUnderTest
{
	WorkProbe probe;
	lmms::Semaphore workLock{1};
	lmms::Lv2Worker worker{&workLock, true};

	RequestWorkerUnderTest()
	{
		worker.setHandle(&probe);
		worker.setInterface(&kProbeInterface);
	}

	//! Schedule @a bytes as one request and wait for the work() callback that
	//! consumes it: a semaphore handshake, never a sleep.
	void workRequest(const std::vector<char>& bytes)
	{
		QCOMPARE(worker.scheduleWork(std::uint32_t(bytes.size()), bytes.data()),
			LV2_WORKER_SUCCESS);
		probe.done.wait();
	}
};

} // namespace

class Lv2WorkerResponseTest : public QObject
{
	Q_OBJECT

private slots:
	//! The finding itself: the producer is interrupted between its header and
	//! its payload, and no callback may happen until the payload is there.
	void aReplyPausedAfterItsHeaderIsHeldBackUntilItIsComplete();
	//! The same interruption a byte into the payload: the partial payload must
	//! not be handed to the plug-in as if it were the whole one.
	void aReplyPausedMidPayloadIsHeldBackUntilItIsComplete();
	//! A header that wraps the ring end is decoded from the bytes published.
	void aReplyWhoseHeaderWrapsTheRingEndIsDecoded();
	//! A payload that wraps the ring end is copied from the ring, not past it.
	void aReplyWhosePayloadWrapsTheRingEndArrivesIntact();
	//! The sibling request path reads its records through the same helper.
	void aRequestWhosePayloadWrapsTheRingEndReachesWorkIntact();
	//! The normal path: several complete replies, once each, in order.
	void everyCompleteReplyArrivesOnceInOrder();
	//! A zero-length reply declares no payload, so it is complete as it stands.
	void anEmptyReplyIsDeliveredWithoutWaitingForAnother();
	//! Exhaustion: a reply that does not fit is refused and changes nothing.
	void aReplyThatDoesNotFitIsRefused();
	//! A reply the producer cannot complete is refused, not queued.
	void aReplyWithNoPayloadIsRefusedNotQueued();
};

void Lv2WorkerResponseTest::aReplyPausedAfterItsHeaderIsHeldBackUntilItIsComplete()
{
	WorkerUnderTest uut;
	const std::vector<char> payload = patternedPayload(5, 0x21);
	queueBytes(uut, sizeHeader(std::uint32_t(payload.size())));

	// The producer stops here: the header is published, the payload is not.
	uut.worker.emitResponses();
	QVERIFY2(uut.log.replies.empty(),
		"a reply was delivered before its payload had been published");

	queueBytes(uut, payload);
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
	QCOMPARE(uut.log.replies[0].size, std::uint32_t(payload.size()));
	QCOMPARE(uut.log.replies[0].bytes, payload);

	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
}

void Lv2WorkerResponseTest::aReplyPausedMidPayloadIsHeldBackUntilItIsComplete()
{
	WorkerUnderTest uut;
	const std::vector<char> payload = patternedPayload(5, 0x31);
	queueBytes(uut, sizeHeader(std::uint32_t(payload.size())));
	// Two of the five payload bytes: the record is published in part, which is
	// the state a worker thread preempted inside its two writes leaves behind.
	queueBytes(uut, std::vector<char>(payload.begin(), payload.begin() + 2));

	uut.worker.emitResponses();
	QVERIFY2(uut.log.replies.empty(),
		"a reply was delivered with only part of its payload published");

	const std::vector<char> rest(payload.begin() + 2, payload.end());
	queueBytes(uut, rest);
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
	QCOMPARE(uut.log.replies[0].size, std::uint32_t(payload.size()));
	QCOMPARE(uut.log.replies[0].bytes, payload);

	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
}

void Lv2WorkerResponseTest::aReplyWhoseHeaderWrapsTheRingEndIsDecoded()
{
	WorkerUnderTest uut;
	const std::uint32_t ringSize =
		std::uint32_t(uut.worker.responseBufferSizeForTesting());
	QVERIFY(ringSize > 16);

	// Stop two bytes before the end: the next 4-byte header is published as two
	// bytes at the end and two at the start of the ring.
	positionWriter(uut, ringSize - 2);
	const std::vector<char> payload = patternedPayload(5, 0x51);

	queueBytes(uut, sizeHeader(std::uint32_t(payload.size())));
	uut.worker.emitResponses();
	QVERIFY2(uut.log.replies.empty(),
		"a wrapped header with its payload missing was delivered");

	queueBytes(uut, payload);
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
	QCOMPARE(uut.log.replies[0].size, std::uint32_t(payload.size()));
	QCOMPARE(uut.log.replies[0].bytes, payload);
}

void Lv2WorkerResponseTest::aReplyWhosePayloadWrapsTheRingEndArrivesIntact()
{
	WorkerUnderTest uut;
	const std::uint32_t ringSize =
		std::uint32_t(uut.worker.responseBufferSizeForTesting());
	QVERIFY(ringSize > 8000);

	// Leave 2000 bytes before the end, then publish a 4000-byte payload: 1996
	// of its bytes land at the end of the ring, the rest at the start.
	positionWriter(uut, ringSize - 2000);
	const std::vector<char> payload = patternedPayload(4000, 0x61);
	QCOMPARE(uut.worker.respond(std::uint32_t(payload.size()), payload.data()),
		LV2_WORKER_SUCCESS);

	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
	QCOMPARE(uut.log.replies[0].size, std::uint32_t(payload.size()));
	QCOMPARE(uut.log.replies[0].bytes, payload);
}

void Lv2WorkerResponseTest::aRequestWhosePayloadWrapsTheRingEndReachesWorkIntact()
{
	RequestWorkerUnderTest uut;
	const std::uint32_t ringSize =
		std::uint32_t(uut.worker.responseBufferSizeForTesting());
	QVERIFY(ringSize > 8000);

	// Leave 1000 bytes before the end of the request ring, then send a request
	// whose payload straddles the wrap. work() must receive the bytes that were
	// published, not the ring's memory past its allocation.
	const std::vector<char> filler = patternedPayload(ringSize - 1004, 0x71);
	uut.workRequest(filler);
	QCOMPARE(uut.probe.request, filler);

	const std::vector<char> wrapped = patternedPayload(4000, 0x72);
	uut.workRequest(wrapped);
	QCOMPARE(uut.probe.request, wrapped);
}

void Lv2WorkerResponseTest::everyCompleteReplyArrivesOnceInOrder()
{
	WorkerUnderTest uut;
	const std::vector<char> one = patternedPayload(1, 0x11);
	const std::vector<char> five = patternedPayload(5, 0x22);
	const std::vector<char> two = patternedPayload(2, 0x33);

	QCOMPARE(uut.worker.respond(std::uint32_t(one.size()), one.data()), LV2_WORKER_SUCCESS);
	QCOMPARE(uut.worker.respond(std::uint32_t(five.size()), five.data()), LV2_WORKER_SUCCESS);
	QCOMPARE(uut.worker.respond(std::uint32_t(two.size()), two.data()), LV2_WORKER_SUCCESS);

	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(3));
	QCOMPARE(uut.log.replies[0].size, std::uint32_t(one.size()));
	QCOMPARE(uut.log.replies[0].bytes, one);
	QCOMPARE(uut.log.replies[1].size, std::uint32_t(five.size()));
	QCOMPARE(uut.log.replies[1].bytes, five);
	QCOMPARE(uut.log.replies[2].size, std::uint32_t(two.size()));
	QCOMPARE(uut.log.replies[2].bytes, two);

	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(3));
}

void Lv2WorkerResponseTest::anEmptyReplyIsDeliveredWithoutWaitingForAnother()
{
	WorkerUnderTest uut;

	QCOMPARE(uut.worker.respond(0, nullptr), LV2_WORKER_SUCCESS);
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
	QCOMPARE(uut.log.replies[0].size, std::uint32_t(0));
	QVERIFY(uut.log.replies[0].bytes.empty());
}

void Lv2WorkerResponseTest::aReplyThatDoesNotFitIsRefused()
{
	WorkerUnderTest uut;
	// The response ring holds 32768 bytes and leaves one byte of slack: the first
	// record takes 32004 of them, the second the remaining 763.
	const std::vector<char> big = patternedPayload(32000, 0x60);
	const std::vector<char> fill = patternedPayload(759, 0x70);

	QCOMPARE(uut.worker.respond(std::uint32_t(big.size()), big.data()), LV2_WORKER_SUCCESS);
	QCOMPARE(uut.worker.respond(std::uint32_t(fill.size()), fill.data()), LV2_WORKER_SUCCESS);
	// No byte is left for a third record, so neither a big nor an empty reply
	// can be queued - and a refusal must queue nothing at all.
	QCOMPARE(uut.worker.respond(64, big.data()), LV2_WORKER_ERR_NO_SPACE);
	QCOMPARE(uut.worker.respond(0, nullptr), LV2_WORKER_ERR_NO_SPACE);

	// The refused calls left no partial record behind: exactly the two queued
	// replies drain, whole and in order.
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(2));
	QCOMPARE(uut.log.replies[0].size, std::uint32_t(big.size()));
	QCOMPARE(uut.log.replies[0].bytes, big);
	QCOMPARE(uut.log.replies[1].size, std::uint32_t(fill.size()));
	QCOMPARE(uut.log.replies[1].bytes, fill);

	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(2));
}

void Lv2WorkerResponseTest::aReplyWithNoPayloadIsRefusedNotQueued()
{
	WorkerUnderTest uut;

	// A header nothing can ever complete would block every later reply, so the
	// producer must refuse it instead of queueing it.
	const LV2_Worker_Status refused = uut.worker.respond(8, nullptr);
	uut.worker.emitResponses();
	QVERIFY2(uut.log.replies.empty(),
		"emitResponses() delivered a reply whose payload was never published");

	const char payload[4] = {'a', 'b', 'c', 'd'};
	QCOMPARE(uut.worker.respond(sizeof(payload), payload), LV2_WORKER_SUCCESS);
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
	QCOMPARE(uut.log.replies[0].size, std::uint32_t(sizeof(payload)));
	QCOMPARE(uut.log.replies[0].bytes,
		std::vector<char>(payload, payload + sizeof(payload)));

	QVERIFY2(refused != LV2_WORKER_SUCCESS,
		"respond() reported success for a reply whose payload it did not have");
}

QTEST_GUILESS_MAIN(Lv2WorkerResponseTest)

#include "Lv2WorkerResponseTest.moc"
