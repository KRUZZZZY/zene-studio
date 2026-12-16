/*
 * iocp_windows_stub.hpp - host stand-in for the few Windows types and constants
 *                         that the vendored asio's IOCP operation headers name.
 *
 * Test-only, like the stand-ins in win32-iphlpapi-host/ and esp32-freertos-host/.
 * It lives under tests/ and is included by AbletonLinkIocpRecvOpTest.cpp alone;
 * nothing in the product includes it, and that target is registered only on a
 * non-Windows host (a Windows build must keep the real SDK headers, where
 * ASIO_HAS_IOCP is set by asio's own metalanguage in detail/config.hpp).
 *
 * The test forces ASIO_HAS_IOCP on the host so the real vendored headers
 * (detail/win_iocp_socket_recvfrom_op.hpp and win_iocp_socket_recvmsg_op.hpp)
 * compile here. Those headers, and the socket_ops implementation they pull in,
 * name OVERLAPPED, LONG/DWORD and a handful of ERROR_* codes. The stand-in
 * supplies exactly those names. Every stub function below is never called by
 * the test: GetAcceptExSockaddrs is only named by complete_iocp_accept, which
 * the test does not drive, and the ERROR_* values are chosen distinct from
 * every portable error_code the test passes, so complete_iocp_recvfrom /
 * complete_iocp_recvmsg leave those codes untouched, as they do for a success
 * or an operation_aborted code on Windows.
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

#pragma once

#include <cstdint>
#include <sys/socket.h>

// Win32 integer and handle spellings the IOCP headers name. Only widths the
// headers rely on matter: ULONG_PTR/DWORD_PTR hold a pointer or a length, and
// LONG is the Interlocked* operand in win_iocp_operation.
typedef long LONG;
typedef unsigned long DWORD;
typedef std::uintptr_t ULONG_PTR;
typedef std::uintptr_t DWORD_PTR;
typedef void* HANDLE;
typedef void* PVOID;
typedef std::uintptr_t SOCKET;
typedef sockaddr* LPSOCKADDR;

inline const std::uintptr_t INVALID_SOCKET_VALUE = ~std::uintptr_t{0};

// The OVERLAPPED layout win_iocp_operation inherits from: the fields its
// reset() writes, in the same order.
struct OVERLAPPED
{
	ULONG_PTR Internal = 0;
	ULONG_PTR InternalHigh = 0;
	union
	{
		struct
		{
			DWORD Offset;
			DWORD OffsetHigh;
		};
		PVOID Pointer;
	};
	HANDLE hEvent = nullptr;
};

typedef OVERLAPPED* LPOVERLAPPED;

// Error codes complete_iocp_* translate. Values only need to be distinct from
// each other and from the portable codes the test passes (0 and
// asio::error::operation_aborted); nothing here reads a real Windows error.
#define ERROR_NETNAME_DELETED 21001
#define ERROR_PORT_UNREACHABLE 21002
#define ERROR_MORE_DATA 21003
#define WSAEMSGSIZE 21004
#define ERROR_CONNECTION_REFUSED 21005
#define ERROR_NETWORK_UNREACHABLE 21006
#define ERROR_HOST_UNREACHABLE 21007
#define ERROR_SEM_TIMEOUT 21008

#ifndef SO_UPDATE_ACCEPT_CONTEXT
#define SO_UPDATE_ACCEPT_CONTEXT 0x7011
#endif

// Named by complete_iocp_accept in socket_ops.ipp; the test never drives that
// function, so the stand-in only has to exist for the name to resolve.
static inline void GetAcceptExSockaddrs(void*, DWORD, DWORD, DWORD,
                                        LPSOCKADDR*, int*, LPSOCKADDR*, int*)
{
}
