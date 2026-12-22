/*
 * AbletonLinkIoUringCancellationTest.cpp - a completed io_uring operation must
 *                                          leave no cancellation callback
 *                                          behind in the signal's slot.
 *
 * THE CLAIM (cluster new-p15-86): the io_uring socket and descriptor services
 * install an io_uring_op_cancellation into a handler's cancellation slot, and
 * that callback keeps a pointer at the I/O object's implementation
 * (src/3rdparty/ableton-link/asio/include/asio/detail/io_uring_socket_service_base.hpp,
 * io_uring_descriptor_service.hpp). Nothing removed it when the operation
 * completed or the I/O object was destroyed, so a cancellation_signal that
 * outlived the socket could be emitted later and dereference the destroyed
 * implementation (upstream chriskohlhoff/asio#1785 reports the same for the
 * leaf services generally). After an operation completes, the slot must hold
 * no handler for that operation, and emitting the signal must be a no-op.
 *
 * Seams / determinism: each operation is made certain to complete. The
 * ready socketpair byte (or the unopened-socket immediate completion) makes
 * completion certain, and run_one() synchronises on the actual completion
 * handler instead of sleeping or racing a clock. The slot is observed only
 * through cancellation_slot::has_handler() while the signal itself is alive,
 * so the RED failure is a clean assertion, never a lucky/unlucky crash.
 * The rearm case starts the next operation from inside the first completion
 * handler (the documented slot reuse): the first operation's cleanup runs
 * before that handler, so it must not remove the new operation's callback,
 * and cancelling the new operation must still work - and must then leave
 * the slot empty too.
 *
 * Linux + liburing only: io_uring is selected by defining
 * ASIO_HAS_IO_URING_AS_DEFAULT for this translation unit (the product build
 * does not define it), and CMake registers the test only where liburing is
 * present. Nothing on the audio thread is involved.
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#define ASIO_HAS_IO_URING 1
#define ASIO_HAS_IO_URING_AS_DEFAULT 1

#include <QtTest>

#undef emit // Qt's empty emit macro would swallow cancellation_signal::emit()

#include <functional>
#include <memory>
#include <utility>

#include <sys/socket.h>
#include <unistd.h>

#include "asio/bind_cancellation_slot.hpp"
#include "asio/cancellation_signal.hpp"
#include "asio/generic/stream_protocol.hpp"
#include "asio/io_context.hpp"
#include "asio/posix/stream_descriptor.hpp"

namespace {

using Socket = asio::generic::stream_protocol::socket;

// Runs ready handlers until `done` reports the completion we synchronised on
// (or the context has nothing left to run). run_one() blocks on the next
// handler, and every operation here is guaranteed ready or immediately
// completable, so this terminates on the event itself - no sleep, no clock.
bool runUntil(asio::io_context& context, const std::function<bool()>& done)
{
	for (int i = 0; i < 16 && !done(); ++i) {
		if (context.run_one() == 0)
			break;
	}
	return done();
}

bool makeSocketPair(int fds[2])
{
	return ::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0;
}

Socket socketFromFd(asio::io_context& context, int fd)
{
	const asio::generic::stream_protocol protocol(AF_UNIX, 0);
	return Socket(context, protocol, fd);
}

} // namespace

class AbletonLinkIoUringCancellationTest : public QObject
{
	Q_OBJECT

private slots:
	void completedSocketWaitLeavesNoCancellationHandler();
	void immediatelyCompletedWaitLeavesNoCancellationHandler();
	void completedWaitDoesNotClearRearmedCallback();
	void descriptorWaitLeavesNoCancellationHandler();
	void nonFrontCancelledWaitClearsItsSlot();
	void replacementCallbackSurvivesOldCompletion();
	void shutdownDestroysPendingHandler();
};

void AbletonLinkIoUringCancellationTest::completedSocketWaitLeavesNoCancellationHandler()
{
	asio::io_context context;
	asio::cancellation_signal cancellationSignal;

	int calls = 0;
	asio::error_code completionError;
	{
		int fds[2];
		QVERIFY(makeSocketPair(fds));
		Socket socket = socketFromFd(context, fds[0]);
		QVERIFY(::send(fds[1], "x", 1, 0) == 1);

		socket.async_wait(Socket::wait_read,
			asio::bind_cancellation_slot(cancellationSignal.slot(),
				[&](const asio::error_code& ec) {
					++calls;
					completionError = ec;
				}));
		QVERIFY(cancellationSignal.slot().has_handler());
		QVERIFY(runUntil(context, [&] { return calls > 0; }));
		QVERIFY(!completionError);
		QVERIFY2(!cancellationSignal.slot().has_handler(),
			"a completed io_uring wait must invalidate its cancellation callback");
		::close(fds[1]);
	} // the socket (and its implementation) is destroyed here

	cancellationSignal.emit(asio::cancellation_type::terminal);
	QCOMPARE(calls, 1);
}

void AbletonLinkIoUringCancellationTest::immediatelyCompletedWaitLeavesNoCancellationHandler()
{
	asio::io_context context;
	asio::cancellation_signal cancellationSignal;

	int calls = 0;
	Socket socket(context); // never opened: the wait completes immediately
	socket.async_wait(Socket::wait_read,
		asio::bind_cancellation_slot(cancellationSignal.slot(),
			[&](const asio::error_code&) { ++calls; }));
	// The completion is posted synchronously by the initiating call, so the
	// callback may already be withdrawn when it returns; what must hold is
	// that no handler remains once the completion has run (below).
	QVERIFY(runUntil(context, [&] { return calls > 0; }));
	QVERIFY2(!cancellationSignal.slot().has_handler(),
		"an immediately completed io_uring wait must invalidate its cancellation callback");
}

void AbletonLinkIoUringCancellationTest::completedWaitDoesNotClearRearmedCallback()
{
	asio::io_context context;
	asio::cancellation_signal cancellationSignal;

	int fds1[2];
	int fds2[2];
	QVERIFY(makeSocketPair(fds1));
	QVERIFY(makeSocketPair(fds2));
	Socket socket1 = socketFromFd(context, fds1[0]);
	Socket socket2 = socketFromFd(context, fds2[0]);
	QVERIFY(::send(fds1[1], "x", 1, 0) == 1);

	int firstCalls = 0;
	int secondCalls = 0;
	asio::error_code secondError;
	socket1.async_wait(Socket::wait_read,
		asio::bind_cancellation_slot(cancellationSignal.slot(),
			[&](const asio::error_code&) {
				++firstCalls;
				// The documented reuse: the next operation takes the
				// same slot from inside the completion handler.
				socket2.async_wait(Socket::wait_read,
					asio::bind_cancellation_slot(cancellationSignal.slot(),
						[&](const asio::error_code& ec) {
							++secondCalls;
							secondError = ec;
						}));
			}));
	QVERIFY(runUntil(context, [&] { return firstCalls > 0; }));
	QVERIFY2(cancellationSignal.slot().has_handler(),
		"completing the first wait must not clear the callback re-armed for the second");
	QVERIFY(secondCalls == 0);

	cancellationSignal.emit(asio::cancellation_type::terminal);
	QVERIFY(runUntil(context, [&] { return secondCalls > 0; }));
	QVERIFY(secondError == asio::error::operation_aborted);
	QVERIFY2(!cancellationSignal.slot().has_handler(),
		"the cancelled second wait must leave the slot empty");

	::close(fds1[1]);
	::close(fds2[1]);
}

void AbletonLinkIoUringCancellationTest::descriptorWaitLeavesNoCancellationHandler()
{
	asio::io_context context;
	asio::cancellation_signal cancellationSignal;

	int calls = 0;
	asio::error_code completionError;
	{
		int fds[2];
		QVERIFY(makeSocketPair(fds));
		asio::posix::stream_descriptor descriptor(context, fds[0]);
		QVERIFY(::send(fds[1], "x", 1, 0) == 1);

		descriptor.async_wait(asio::posix::descriptor_base::wait_read,
			asio::bind_cancellation_slot(cancellationSignal.slot(),
				[&](const asio::error_code& ec) {
					++calls;
					completionError = ec;
				}));
		QVERIFY(cancellationSignal.slot().has_handler());
		QVERIFY(runUntil(context, [&] { return calls > 0; }));
		QVERIFY(!completionError);
		QVERIFY2(!cancellationSignal.slot().has_handler(),
			"a completed io_uring descriptor wait must invalidate its cancellation callback");
		::close(fds[1]);
	} // the descriptor is destroyed here

	cancellationSignal.emit(asio::cancellation_type::terminal);
	QCOMPARE(calls, 1);
}

void AbletonLinkIoUringCancellationTest::nonFrontCancelledWaitClearsItsSlot()
{
	asio::io_context context;
	asio::cancellation_signal firstSignal;
	asio::cancellation_signal secondSignal;

	int fds[2];
	QVERIFY(makeSocketPair(fds));
	Socket socket = socketFromFd(context, fds[0]);

	// Two waits queued on the same socket (same read queue), each with its
	// own signal. The second sits behind the first, so cancelling it takes
	// cancel_ops_by_key's non-front branch: it is posted aborted without
	// ever reaching the kernel.
	int firstCalls = 0;
	int secondCalls = 0;
	asio::error_code secondError;
	socket.async_wait(Socket::wait_read,
		asio::bind_cancellation_slot(firstSignal.slot(),
			[&](const asio::error_code&) { ++firstCalls; }));
	socket.async_wait(Socket::wait_read,
		asio::bind_cancellation_slot(secondSignal.slot(),
			[&](const asio::error_code& ec) {
				++secondCalls;
				secondError = ec;
			}));
	QVERIFY(firstSignal.slot().has_handler());
	QVERIFY(secondSignal.slot().has_handler());

	secondSignal.emit(asio::cancellation_type::terminal);
	QVERIFY(runUntil(context, [&] { return secondCalls > 0; }));
	QVERIFY(secondError == asio::error::operation_aborted);
	QVERIFY(firstCalls == 0);
	QVERIFY2(!secondSignal.slot().has_handler(),
		"a non-front cancelled wait must invalidate its cancellation callback");
	QVERIFY2(firstSignal.slot().has_handler(),
		"cancelling the queued second wait must not clear the first wait's callback");

	firstSignal.emit(asio::cancellation_type::terminal);
	QVERIFY(runUntil(context, [&] { return firstCalls > 0; }));
	QVERIFY(!firstSignal.slot().has_handler());

	secondSignal.emit(asio::cancellation_type::terminal);
	QCOMPARE(secondCalls, 1);
	::close(fds[1]);
}

void AbletonLinkIoUringCancellationTest::replacementCallbackSurvivesOldCompletion()
{
	asio::io_context context;
	asio::cancellation_signal cancellationSignal;

	int fds1[2];
	int fds2[2];
	QVERIFY(makeSocketPair(fds1));
	QVERIFY(makeSocketPair(fds2));
	Socket socket1 = socketFromFd(context, fds1[0]);
	Socket socket2 = socketFromFd(context, fds2[0]);
	QVERIFY(::send(fds1[1], "x", 1, 0) == 1);

	// The second wait replaces the first wait's callback in the same slot
	// while the first is still pending. Both waits install the same
	// handler type, and slot.emplace reuses the previous handler's storage
	// when the replacement fits (cancellation_signal.ipp prepare_memory),
	// so the replacement callback lives at the first callback's address.
	// Identity must therefore be more than the address.
	int firstCalls = 0;
	int secondCalls = 0;
	asio::error_code secondError;
	socket1.async_wait(Socket::wait_read,
		asio::bind_cancellation_slot(cancellationSignal.slot(),
			[&](const asio::error_code&) { ++firstCalls; }));
	socket2.async_wait(Socket::wait_read,
		asio::bind_cancellation_slot(cancellationSignal.slot(),
			[&](const asio::error_code& ec) {
				++secondCalls;
				secondError = ec;
			}));
	QVERIFY(cancellationSignal.slot().has_handler());

	QVERIFY(runUntil(context, [&] { return firstCalls > 0; }));
	QVERIFY(secondCalls == 0);
	QVERIFY2(cancellationSignal.slot().has_handler(),
		"completing the replaced wait must not clear its replacement callback");

	cancellationSignal.emit(asio::cancellation_type::terminal);
	QVERIFY(runUntil(context, [&] { return secondCalls > 0; }));
	QVERIFY(secondError == asio::error::operation_aborted);
	QVERIFY(!cancellationSignal.slot().has_handler());

	::close(fds1[1]);
	::close(fds2[1]);
}

void AbletonLinkIoUringCancellationTest::shutdownDestroysPendingHandler()
{
	asio::cancellation_signal cancellationSignal;
	std::weak_ptr<int> handlerToken;
	int calls = 0;
	{
		asio::io_context context;
		int fds[2];
		QVERIFY(makeSocketPair(fds));
		Socket socket = socketFromFd(context, fds[0]);

		// Empty socketpair: the wait stays pending. The handler owns the
		// token; if service shutdown abandons the operation without
		// destroying it, the handler (and token) leaks.
		auto token = std::make_shared<int>(42);
		handlerToken = token;
		socket.async_wait(Socket::wait_read,
			asio::bind_cancellation_slot(cancellationSignal.slot(),
				[token, &calls](const asio::error_code&) { ++calls; }));
		QVERIFY(cancellationSignal.slot().has_handler());
		::close(fds[1]);
	} // socket, then io_context (service shutdown) are destroyed here

	QVERIFY2(handlerToken.expired(),
		"shutdown must destroy outstanding operations and their handlers");
	QVERIFY(!cancellationSignal.slot().has_handler());
	QCOMPARE(calls, 0);

	// The service is gone; emitting the still-live signal must be a no-op.
	cancellationSignal.emit(asio::cancellation_type::terminal);
	QCOMPARE(calls, 0);
}

QTEST_GUILESS_MAIN(AbletonLinkIoUringCancellationTest)
#include "AbletonLinkIoUringCancellationTest.moc"
