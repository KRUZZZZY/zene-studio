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
// declared payload is in the buffer. It used to read the declared size without
// checking that many bytes were ready, so it handed work_response() a payload
// built from whatever bytes came next (the following record's header included),
// and its bookkeeping underflowed.
//
// This pins the two halves of the contract that a single-threaded test can
// reach without a race: a reply the producer cannot complete is never queued
// (so the queue can never be left permanently waiting on it), and a reply whose
// declared payload IS complete is delivered exactly once, in order, intact -
// including the zero-length reply, whose payload is complete on its own header.
//
// The replies are queued with the same respond() call the worker thread makes,
// driven here on the test thread, and drained here too: no thread, sleep or
// timing takes part in any assertion.

#include <QtTest>

#include <cstdint>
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
//! through respond() directly, so nothing here depends on thread scheduling.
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

} // namespace

class Lv2WorkerResponseTest : public QObject
{
	Q_OBJECT

private slots:
	//! A reply whose payload the producer does not have must not be queued at
	//! all: a header left behind is what the audio thread read as a length.
	void aReplyWithoutItsPayloadIsNeverQueued();
	//! A zero-length reply declares no payload, so it is complete as it stands.
	void anEmptyReplyIsDeliveredWithoutWaitingForAnother();
	//! The normal path: several complete replies, once each, in order.
	void everyCompleteReplyArrivesOnceInOrder();
	//! Exhaustion: a reply that does not fit is refused and changes nothing.
	void aReplyThatDoesNotFitIsRefused();
};

void Lv2WorkerResponseTest::aReplyWithoutItsPayloadIsNeverQueued()
{
	WorkerUnderTest uut;

	// The byte state the audio thread could see between the producer's two
	// ring-buffer writes: a size header with no payload behind it. respond()
	// is the producer, so it is the call that must refuse to leave it.
	const LV2_Worker_Status torn = uut.worker.respond(8, nullptr);
	uut.worker.emitResponses();
	QVERIFY2(uut.log.replies.empty(),
		"emitResponses() handed the plug-in a reply whose payload was not there");

	// A complete reply queued afterwards must arrive as itself. Reading the
	// leftover header as a length instead makes this arrive as one 8-byte reply
	// made of this record's header and its payload.
	const char payload[4] = {'a', 'b', 'c', 'd'};
	QCOMPARE(uut.worker.respond(sizeof(payload), payload), LV2_WORKER_SUCCESS);
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
	QCOMPARE(uut.log.replies[0].size, uint32_t(sizeof(payload)));
	QCOMPARE(uut.log.replies[0].bytes,
		std::vector<char>(payload, payload + sizeof(payload)));

	// ... and the incomplete reply itself was refused, not queued.
	QVERIFY2(torn != LV2_WORKER_SUCCESS,
		"respond() reported success for a reply whose payload it did not have");
}

void Lv2WorkerResponseTest::anEmptyReplyIsDeliveredWithoutWaitingForAnother()
{
	WorkerUnderTest uut;

	QCOMPARE(uut.worker.respond(0, nullptr), LV2_WORKER_SUCCESS);
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(1));
	QCOMPARE(uut.log.replies[0].size, uint32_t(0));
	QVERIFY(uut.log.replies[0].bytes.empty());
}

void Lv2WorkerResponseTest::everyCompleteReplyArrivesOnceInOrder()
{
	WorkerUnderTest uut;
	const std::vector<char> one = patternedPayload(1, 0x11);
	const std::vector<char> five = patternedPayload(5, 0x22);
	const std::vector<char> two = patternedPayload(2, 0x33);

	QCOMPARE(uut.worker.respond(uint32_t(one.size()), one.data()), LV2_WORKER_SUCCESS);
	QCOMPARE(uut.worker.respond(uint32_t(five.size()), five.data()), LV2_WORKER_SUCCESS);
	QCOMPARE(uut.worker.respond(uint32_t(two.size()), two.data()), LV2_WORKER_SUCCESS);

	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(3));
	QCOMPARE(uut.log.replies[0].size, uint32_t(one.size()));
	QCOMPARE(uut.log.replies[0].bytes, one);
	QCOMPARE(uut.log.replies[1].size, uint32_t(five.size()));
	QCOMPARE(uut.log.replies[1].bytes, five);
	QCOMPARE(uut.log.replies[2].size, uint32_t(two.size()));
	QCOMPARE(uut.log.replies[2].bytes, two);

	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(3));
}

void Lv2WorkerResponseTest::aReplyThatDoesNotFitIsRefused()
{
	WorkerUnderTest uut;
	// The response ring buffer holds 32768 bytes and leaves one byte of slack:
	// the first record takes 32004 of them, the second the remaining 763.
	const std::vector<char> big = patternedPayload(32000, 0x60);
	const std::vector<char> fill = patternedPayload(759, 0x70);

	QCOMPARE(uut.worker.respond(uint32_t(big.size()), big.data()), LV2_WORKER_SUCCESS);
	QCOMPARE(uut.worker.respond(uint32_t(fill.size()), fill.data()), LV2_WORKER_SUCCESS);
	// No byte is left for a third record, so neither a big nor an empty reply
	// can be queued - and a refusal must queue nothing at all.
	QCOMPARE(uut.worker.respond(64, big.data()), LV2_WORKER_ERR_NO_SPACE);
	QCOMPARE(uut.worker.respond(0, nullptr), LV2_WORKER_ERR_NO_SPACE);

	// The refused calls left no partial record behind: exactly the two queued
	// replies drain, whole and in order.
	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(2));
	QCOMPARE(uut.log.replies[0].size, uint32_t(big.size()));
	QCOMPARE(uut.log.replies[0].bytes, big);
	QCOMPARE(uut.log.replies[1].size, uint32_t(fill.size()));
	QCOMPARE(uut.log.replies[1].bytes, fill);

	uut.worker.emitResponses();
	QCOMPARE(uut.log.replies.size(), std::size_t(2));
}

QTEST_GUILESS_MAIN(Lv2WorkerResponseTest)

#include "Lv2WorkerResponseTest.moc"
