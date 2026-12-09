/*
 * AbletonLinkBufferRegistrationTest.cpp - the vendored asio's
 *                                         buffer_registration: an empty
 *                                         registration must not unregister
 *                                         another registration's buffers.
 *
 * THE CLAIM. buffer_registration's constructor skips the kernel
 * register_buffers() call for an empty buffer sequence, but the destructor
 * (and move assignment) used to call unregister_buffers() whenever the
 * object had been given a service pointer - which the constructor set even
 * for an empty sequence (and still sets before a failed registration is
 * known). io_uring has one buffer registration per ring, owned by the
 * service, not by the C++ object, so destroying an empty registration on a
 * context unregistered the buffers of a different, still-live registration
 * on that context (cluster new-p15-282). Only an object that actually
 * registered buffers may unregister them; a moved-from or empty object
 * must unregister nothing, and move assignment must unregister the
 * target's own registration (if any) exactly once.
 *
 * THE SEAM. This test never touches the kernel. It is built (this target
 * only, in tests/CMakeLists.txt) with ASIO_HAS_IO_URING, which is how the
 * path under test is compiled at all, and it provides hidden-visibility
 * stand-ins for the handful of liburing entry points the io_uring service
 * reaches while a service and buffer registrations are constructed and
 * destroyed: queue init/exit, eventfd registration, submit, iowait, and
 * buffer (un)registration. The stand-ins count register/unregister calls
 * and fake a one-entry ring. The counts are the observation: the kernel
 * state the bug corrupts is exactly "did unregister run". No ring is ever
 * run, no operation is submitted, so there is no clock, sleep, thread or
 * race, and the result does not depend on whether the host's seccomp
 * policy permits io_uring. Registration is Linux + liburing only (see
 * tests/CMakeLists.txt); the io_uring code path exists only there.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * (at your option) any later version.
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
 */

#include <QtTest>

#if !defined(__linux__)
#error "AbletonLinkBufferRegistrationTest exercises the ASIO_HAS_IO_URING path, which exists only on Linux; register it only there (tests/CMakeLists.txt)."
#endif

#include <liburing.h>

#include <cstddef>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

namespace
{

// Calls observed at the fake liburing boundary (see the file comment).
long g_registerCalls = 0;
long g_unregisterCalls = 0;

void resetCounters()
{
	g_registerCalls = 0;
	g_unregisterCalls = 0;
}

} // namespace

// Hidden visibility keeps these definitions local to this translation unit:
// the io_uring service compiled into this test binds to them, and nothing
// else in the process (Qt, lmmsobjs) can be interposed by them.
extern "C" __attribute__((visibility("hidden"))) int io_uring_queue_init_params(
	unsigned entries, struct io_uring* ring, struct io_uring_params* params)
{
	(void)entries;
	(void)params;
	std::memset(ring, 0, sizeof(*ring));
	ring->ring_fd = 424242;
	ring->sq.khead = new unsigned(0);
	ring->sq.ktail = new unsigned(0);
	ring->sq.array = new unsigned[1]{0};
	ring->sq.sqes = new io_uring_sqe[1]{};
	ring->sq.ring_entries = 1;
	ring->sq.ring_mask = 0;
	ring->cq.khead = new unsigned(0);
	ring->cq.ktail = new unsigned(0);
	ring->cq.cqes = new io_uring_cqe[1]{};
	ring->cq.ring_entries = 1;
	ring->cq.ring_mask = 0;
	return 0;
}

extern "C" __attribute__((visibility("hidden"))) void io_uring_queue_exit(
	struct io_uring* ring)
{
	(void)ring;
	// The fake ring storage above is deliberately leaked: freeing it would
	// need tracking the pointers, and this test process is short-lived.
}

extern "C" __attribute__((visibility("hidden"))) int io_uring_register_buffers(
	struct io_uring* ring, const struct iovec* iovecs, unsigned nr)
{
	(void)ring;
	(void)iovecs;
	(void)nr;
	++g_registerCalls;
	return 0;
}

extern "C" __attribute__((visibility("hidden"))) int io_uring_unregister_buffers(
	struct io_uring* ring)
{
	(void)ring;
	++g_unregisterCalls;
	return 0;
}

extern "C" __attribute__((visibility("hidden"))) int io_uring_register_eventfd(
	struct io_uring* ring, int fd)
{
	(void)ring;
	(void)fd;
	return 0;
}

extern "C" __attribute__((visibility("hidden"))) int io_uring_submit(
	struct io_uring* ring)
{
	(void)ring;
	return 0;
}

extern "C" __attribute__((visibility("hidden"))) int io_uring_set_iowait(
	struct io_uring* ring, bool enable_iowait)
{
	(void)ring;
	(void)enable_iowait;
	return 0;
}

#include "asio/buffer.hpp"
#include "asio/buffer_registration.hpp"
#include "asio/io_context.hpp"

namespace
{

using BufferSequence = std::vector<asio::mutable_buffer>;
using Registration = asio::buffer_registration<BufferSequence>;

BufferSequence oneBuffer(char* storage, std::size_t size)
{
	return BufferSequence{asio::mutable_buffer(storage, size)};
}

} // namespace

class AbletonLinkBufferRegistrationTest : public QObject
{
	Q_OBJECT
private slots:
	void emptyRegistrationDoesNotUnregisterAnotherRegistration();
	void nonemptyRegistrationRegistersAndUnregistersOnce();
	void movedRegistrationUnregistersOnceFromTheMovedToObject();
	void moveAssignmentUnregistersTargetOnceAndTransfersDuty();
};

// The regression itself: a live non-empty registration, an empty one beside
// it, and the empty one's destruction must not reach the kernel unregister.
void AbletonLinkBufferRegistrationTest::emptyRegistrationDoesNotUnregisterAnotherRegistration()
{
	resetCounters();
	asio::io_context context;
	char storage[16] = {};
	{
		Registration registration(context, oneBuffer(storage, sizeof(storage)));
		QCOMPARE(registration.size(), std::size_t{1});
		QCOMPARE(g_registerCalls, 1L);
		QCOMPARE(g_unregisterCalls, 0L);
		{
			Registration empty(context, BufferSequence{});
			QCOMPARE(empty.size(), std::size_t{0});
		}
		QCOMPARE(g_registerCalls, 1L);
		QCOMPARE(g_unregisterCalls, 0L);
	}
	QCOMPARE(g_unregisterCalls, 1L);
}

// The normal path, as the negative control: a fix that simply never
// unregistered would pass the test above and must fail here.
void AbletonLinkBufferRegistrationTest::nonemptyRegistrationRegistersAndUnregistersOnce()
{
	resetCounters();
	asio::io_context context;
	char storage[16] = {};
	{
		Registration registration(context, oneBuffer(storage, sizeof(storage)));
		QCOMPARE(g_registerCalls, 1L);
		QCOMPARE(g_unregisterCalls, 0L);
	}
	QCOMPARE(g_unregisterCalls, 1L);
}

// Move construction transfers the duty: the moved-from object unregisters
// nothing, the moved-to object unregisters exactly once.
void AbletonLinkBufferRegistrationTest::movedRegistrationUnregistersOnceFromTheMovedToObject()
{
	resetCounters();
	asio::io_context context;
	char storage[16] = {};
	std::optional<Registration> source;
	source.emplace(context, oneBuffer(storage, sizeof(storage)));
	QCOMPARE(g_registerCalls, 1L);

	std::optional<Registration> moved;
	moved.emplace(std::move(*source));
	source.reset();
	QCOMPARE(g_unregisterCalls, 0L);

	moved.reset();
	QCOMPARE(g_unregisterCalls, 1L);
}

// Move assignment is the sibling path into the same unregister call: the
// target's own registration is unregistered once by the assignment, and
// neither the moved-from empty source nor the now-empty target unregisters
// again on destruction.
void AbletonLinkBufferRegistrationTest::moveAssignmentUnregistersTargetOnceAndTransfersDuty()
{
	resetCounters();
	asio::io_context context;
	char storage[16] = {};
	std::optional<Registration> target;
	target.emplace(context, oneBuffer(storage, sizeof(storage)));
	QCOMPARE(g_registerCalls, 1L);

	std::optional<Registration> emptySource;
	emptySource.emplace(context, BufferSequence{});
	QCOMPARE(g_registerCalls, 1L);

	*target = std::move(*emptySource);
	QCOMPARE(g_unregisterCalls, 1L);

	emptySource.reset();
	QCOMPARE(g_unregisterCalls, 1L);

	target.reset();
	QCOMPARE(g_unregisterCalls, 1L);
}

QTEST_GUILESS_MAIN(AbletonLinkBufferRegistrationTest)
#include "AbletonLinkBufferRegistrationTest.moc"
