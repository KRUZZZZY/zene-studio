/*
 * winsock2.h - host stand-in for the Winsock header that Link's Windows port
 *              (ableton/platforms/windows/*.hpp) includes.
 *
 * Test-only, like the FreeRTOS stand-in in esp32-freertos-host/. It lives under
 * tests/ and is on the include path of AbletonLinkWindowsInterfaceScanTest
 * alone; nothing in the product includes it, and the target that uses it is
 * registered only on a non-Windows host (a Windows build must keep the real
 * Winsock). It provides what the port's source text names, with the socket
 * types borrowed from the host: the port only reads sa_family through a
 * sockaddr pointer and the first bytes of an address, so the layout of the
 * address family structures is the same question on both systems.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#pragma once

#include <netinet/in.h>
#include <sys/socket.h>

// Win32 spelling of the integer types the port's declarations use. Windows
// makes these unsigned 32-bit; the host's `unsigned long` is wider, which the
// stand-in does not care about because the same typedef is on both sides of
// every call it mediates (the port and this stand-in).
typedef unsigned long ULONG;
typedef unsigned long DWORD;
typedef int INT;
typedef void* PVOID;
typedef char* PCHAR;
typedef char* LPSTR;

// The socket types the port names. The address family constants (AF_UNSPEC,
// AF_INET, AF_INET6) and the `sin_family` field come from the host headers
// above, so a fake sockaddr cannot disagree with the host's.
typedef struct sockaddr SOCKADDR;
typedef struct sockaddr* PSOCKADDR;
typedef struct sockaddr* LPSOCKADDR;
typedef struct sockaddr_in SOCKADDR_IN;
typedef struct sockaddr_in* PSOCKADDR_IN;
typedef struct sockaddr_in6 SOCKADDR_IN6;
typedef struct sockaddr_in6* PSOCKADDR_IN6;
