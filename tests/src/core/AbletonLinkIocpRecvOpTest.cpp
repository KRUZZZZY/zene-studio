/*
 * AbletonLinkIocpRecvOpTest.cpp - IOCP recvfrom/recvmsg completion must not
 *                                 touch caller-owned outputs on the
 *                                 destruction path.
 *
 * THE CLAIM: win_iocp_socket_recvfrom_op::do_complete and
 * win_iocp_socket_recvmsg_op::do_complete (src/3rdparty/ableton-link/asio/
 * include/asio/detail/) are called with owner == nullptr when an operation is
 * destroyed without its handler running - win_iocp_operation::destroy() and
 * io_context shutdown pass a null owner, and every sibling op (accept,
 * connect) already gates its caller-visible work on `if (owner)`. On that
 * path the caller's endpoint and out-flags references may already be dead:
 * a local endpoint/flags variable that started the operation can have left
 * scope before the io_context is destroyed. So:
 *   - owner == nullptr: the endpoint is not resized, the flags are not
 *     written, and the handler is not called;
 *   - owner != nullptr: exactly the old behaviour - the endpoint is resized
 *     to endpoint_size(), the flags are cleared to 0, and the handler runs,
 *     whatever the error code.
 *
 * HOW. Zene never builds the IOCP headers on this host (ASIO_HAS_IOCP is
 * Windows-only in detail/config.hpp), so the test compiles the real vendored
 * op headers here by forcing ASIO_HAS_IOCP and including the test-only
 * stand-in in win32-iocp-host/ first - the same route
 * AbletonLinkWindowsInterfaceScanTest takes for the Windows port. The test
 * then drives do_complete directly with instrumented fakes: a FakeEndpoint
 * counting resize() calls, a plain int sentinel standing in for
 * socket_base::message_flags, and a handler counting invocations. No socket,
 * thread, timer or clock is involved, so the outcome does not depend on the
 * machine's load; nothing is ever dereferenced through a truly dead object.
 *
 * WHAT IT CANNOT PROVE: a real Windows host's WSARecvFrom/WSARecvMsg filling
 * endpoint_size_ and the cancel token; the test sets endpoint_size_ itself,
 * the same value the service passes WSARecvFrom to write. The target is
 * registered only on non-Windows hosts, mirroring the scan test.
 *
 * Exhaustion/reconfiguration: none applies - do_complete frees the operation
 * (its ptr resets before returning), so an op cannot be completed twice and
 * there is no retry state to drive; the owner-null path is the only
 * alternative disposition of a pending op.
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

#include <QtTest>

#include <cstddef>
#include <new>

// Stand-in for the Windows names the IOCP headers use, then force the IOCP
// configuration so the real vendored op headers compile on this host.
#include "win32-iocp-host/iocp_windows_stub.hpp"
#define ASIO_HAS_IOCP 1
#include "asio/detail/win_iocp_socket_recvfrom_op.hpp"
#include "asio/detail/win_iocp_socket_recvmsg_op.hpp"
#include "asio/error.hpp"

namespace
{

// The smallest executor handler_work accepts from a non-executor IoExecutor:
// it only ever starts/finishes outstanding work, and dispatch()s straight
// through when asked. do_complete with a null owner never dispatches.
struct FakeExecutor
{
	void on_work_started() {}
	void on_work_finished() {}
	bool operator==(const FakeExecutor&) const { return true; }
	bool operator!=(const FakeExecutor&) const { return false; }
	template <typename Function, typename Alloc>
	void dispatch(Function&& function, Alloc&&)
	{
		static_cast<Function&&>(function)();
	}
};

// Never read back by do_complete outside ASIO_ENABLE_BUFFER_DEBUGGING (not
// defined for this target), so an empty sequence type is enough.
struct FakeBuffers
{
};

// Records every resize() do_complete makes on the caller-owned endpoint.
struct FakeEndpoint
{
	int resizeCalls = 0;
	int lastResize = -1;
	std::size_t capacity() const { return 32; }
	void resize(std::size_t size)
	{
		++resizeCalls;
		lastResize = static_cast<int>(size);
	}
	void* data() { return nullptr; }
};

// Counts invocations and remembers the last error value it was handed.
struct FakeHandler
{
	int* calls = nullptr;
	int* lastErrorValue = nullptr;
	void operator()(const asio::error_code& ec, std::size_t)
	{
		if (calls != nullptr) {
			++*calls;
		}
		if (lastErrorValue != nullptr) {
			*lastErrorValue = ec.value();
		}
	}
};

using RecvFromOp = asio::detail::win_iocp_socket_recvfrom_op<
	FakeBuffers, FakeEndpoint, FakeHandler, FakeExecutor>;
using RecvMsgOp = asio::detail::win_iocp_socket_recvmsg_op<
	FakeBuffers, FakeHandler, FakeExecutor>;
using CancelToken = asio::detail::socket_ops::weak_cancel_token_type;

// Some non-null owner: do_complete only ever null-checks it.
void* ownerOf(const void* op)
{
	return const_cast<void*>(op);
}

} // namespace

class AbletonLinkIocpRecvOpTest : public QObject
{
	Q_OBJECT

private slots:
	void recvfromOwnerNullDoesNotResizeEndpoint();
	void recvfromOwnerResizesEndpointAndCallsHandler();
	void recvfromOwnerWithErrorStillResizesAndCallsHandler();
	void recvmsgOwnerNullDoesNotWriteFlags();
	void recvmsgOwnerClearsFlagsAndCallsHandler();
};

// RED without the fix: resize() runs on the endpoint the caller may no
// longer own.
void AbletonLinkIocpRecvOpTest::recvfromOwnerNullDoesNotResizeEndpoint()
{
	FakeEndpoint endpoint;
	int calls = 0;
	FakeHandler handler{&calls, nullptr};
	FakeExecutor executor;
	FakeBuffers buffers;

	RecvFromOp* raw = RecvFromOp::ptr::allocate(handler);
	RecvFromOp* op = new (raw) RecvFromOp(
		endpoint, CancelToken{}, buffers, handler, executor);
	op->endpoint_size() = 7;

	RecvFromOp::do_complete(nullptr, op, asio::error_code{}, 3);

	QCOMPARE(endpoint.resizeCalls, 0);
	QCOMPARE(endpoint.lastResize, -1);
	QCOMPARE(calls, 0);
}

// The normal path, unchanged: the endpoint takes the size the operation
// reported and the handler runs.
void AbletonLinkIocpRecvOpTest::recvfromOwnerResizesEndpointAndCallsHandler()
{
	FakeEndpoint endpoint;
	int calls = 0;
	FakeHandler handler{&calls, nullptr};
	FakeExecutor executor;
	FakeBuffers buffers;

	RecvFromOp* raw = RecvFromOp::ptr::allocate(handler);
	RecvFromOp* op = new (raw) RecvFromOp(
		endpoint, CancelToken{}, buffers, handler, executor);
	op->endpoint_size() = 7;

	RecvFromOp::do_complete(ownerOf(op), op, asio::error_code{}, 3);

	QCOMPARE(endpoint.resizeCalls, 1);
	QCOMPARE(endpoint.lastResize, 7);
	QCOMPARE(calls, 1);
}

// The guard is the owner, not the error code: a failed completion with a
// live owner still reports the size and runs the handler with that code.
void AbletonLinkIocpRecvOpTest::recvfromOwnerWithErrorStillResizesAndCallsHandler()
{
	FakeEndpoint endpoint;
	int calls = 0;
	int lastErrorValue = -1;
	FakeHandler handler{&calls, &lastErrorValue};
	FakeExecutor executor;
	FakeBuffers buffers;

	RecvFromOp* raw = RecvFromOp::ptr::allocate(handler);
	RecvFromOp* op = new (raw) RecvFromOp(
		endpoint, CancelToken{}, buffers, handler, executor);
	op->endpoint_size() = 5;

	const asio::error_code aborted = asio::error::operation_aborted;
	RecvFromOp::do_complete(ownerOf(op), op, aborted, 0);

	QCOMPARE(endpoint.resizeCalls, 1);
	QCOMPARE(endpoint.lastResize, 5);
	QCOMPARE(calls, 1);
	QCOMPARE(lastErrorValue, aborted.value());
}

// RED without the fix: the flags word is overwritten with 0 on the
// destruction path.
void AbletonLinkIocpRecvOpTest::recvmsgOwnerNullDoesNotWriteFlags()
{
	asio::socket_base::message_flags flags = 12345;
	int calls = 0;
	FakeHandler handler{&calls, nullptr};
	FakeExecutor executor;
	FakeBuffers buffers;

	RecvMsgOp* raw = RecvMsgOp::ptr::allocate(handler);
	RecvMsgOp* op = new (raw) RecvMsgOp(
		CancelToken{}, buffers, flags, handler, executor);

	RecvMsgOp::do_complete(nullptr, op, asio::error_code{}, 3);

	QCOMPARE(flags, 12345);
	QCOMPARE(calls, 0);
}

// The normal path, unchanged: the flags are cleared and the handler runs.
void AbletonLinkIocpRecvOpTest::recvmsgOwnerClearsFlagsAndCallsHandler()
{
	asio::socket_base::message_flags flags = 12345;
	int calls = 0;
	FakeHandler handler{&calls, nullptr};
	FakeExecutor executor;
	FakeBuffers buffers;

	RecvMsgOp* raw = RecvMsgOp::ptr::allocate(handler);
	RecvMsgOp* op = new (raw) RecvMsgOp(
		CancelToken{}, buffers, flags, handler, executor);

	RecvMsgOp::do_complete(ownerOf(op), op, asio::error_code{}, 3);

	QCOMPARE(flags, 0);
	QCOMPARE(calls, 1);
}

QTEST_GUILESS_MAIN(AbletonLinkIocpRecvOpTest)
#include "AbletonLinkIocpRecvOpTest.moc"
