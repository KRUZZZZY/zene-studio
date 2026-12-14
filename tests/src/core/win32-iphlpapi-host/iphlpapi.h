/*
 * iphlpapi.h - host stand-in for the IP Helper API header that Link's Windows
 *              interface scan (ableton/platforms/windows/ScanIpIfAddrs.hpp)
 *              includes.
 *
 * Test-only (see winsock2.h beside this file). The port is compiled by no Zene
 * target on a Linux or macOS host - ableton/platforms/Config.hpp selects it
 * only under LINK_PLATFORM_WINDOWS - so its error handling is invisible to
 * every other test. This header lets AbletonLinkWindowsInterfaceScanTest
 * compile the port's own source text against a scripted GetAdaptersAddresses
 * and observe what the port does with each answer, including the answer that
 * carries no list at all (ERROR_NO_DATA) and the one that only says the buffer
 * was too small (ERROR_BUFFER_OVERFLOW).
 *
 * WHAT IS FAITHFUL AND WHAT IS NOT. The type names, the field names the port
 * reads (Next, AdapterName, FirstUnicastAddress, Address.lpSockaddr,
 * iSockaddrLength, OperStatus), the IF_OPER_STATUS values, the GAA_* flags and
 * the documented return codes are the SDK's. The structs are the SDK's layouts
 * for the fields above but carry no other Windows field, and the calling
 * convention decoration (WINAPI) is omitted because it only means something on
 * 32-bit Windows.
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

#include <assert.h>
#include <stdlib.h>

#include <functional>
#include <vector>

#include <winsock2.h>

typedef unsigned long long ULONGLONG;

// GetAdaptersAddresses flags. Only the four the port passes are named.
#define GAA_FLAG_SKIP_ANYCAST 0x0002u
#define GAA_FLAG_SKIP_MULTICAST 0x0004u
#define GAA_FLAG_SKIP_DNS_SERVER 0x0008u
#define GAA_FLAG_SKIP_FRIENDLY_NAME 0x0010u

// Documented GetAdaptersAddresses return values, plus the two generic ones.
#define ERROR_SUCCESS 0L
#define ERROR_NOT_ENOUGH_MEMORY 8L
#define ERROR_NOT_SUPPORTED 50L
#define ERROR_INVALID_PARAMETER 87L
#define ERROR_BUFFER_OVERFLOW 111L
#define ERROR_NO_DATA 232L

typedef struct _SOCKET_ADDRESS
{
  LPSOCKADDR lpSockaddr;
  INT iSockaddrLength;
} SOCKET_ADDRESS, *PSOCKET_ADDRESS, *LPSOCKET_ADDRESS;

typedef struct _IP_ADAPTER_UNICAST_ADDRESS
{
  ULONGLONG Length;
  DWORD Flags;
  struct _IP_ADAPTER_UNICAST_ADDRESS* Next;
  SOCKET_ADDRESS Address;
} IP_ADAPTER_UNICAST_ADDRESS, *PIP_ADAPTER_UNICAST_ADDRESS;

// The adapter's operational status, from the SDK's ifdef.h (which iptypes.h
// includes, so <iphlpapi.h> is enough for both the type and the field). The
// values are the SDK's, including IfOperStatusUp == 1.
typedef enum _IF_OPER_STATUS
{
  IfOperStatusUp = 1,
  IfOperStatusDown,
  IfOperStatusTesting,
  IfOperStatusUnknown,
  IfOperStatusDormant,
  IfOperStatusNotPresent,
  IfOperStatusLowerLayerDown
} IF_OPER_STATUS;

// The SDK's field order: OperStatus follows FirstUnicastAddress.
typedef struct _IP_ADAPTER_ADDRESSES
{
  ULONGLONG Length;
  DWORD IfIndex;
  struct _IP_ADAPTER_ADDRESSES* Next;
  PCHAR AdapterName;
  PIP_ADAPTER_UNICAST_ADDRESS FirstUnicastAddress;
  IF_OPER_STATUS OperStatus;
} IP_ADAPTER_ADDRESSES, *PIP_ADAPTER_ADDRESSES;

// The script the test drives the API with. One entry per call, in order, so a
// test can assert how many attempts the port made and with which buffer size.
namespace zene_win32_host
{

struct Call
{
  ULONG family;
  ULONG flags;
  IP_ADAPTER_ADDRESSES* buffer;
  ULONG bufferSize;
};

// The answer the API gives: write a list into `buffer` (or not), update
// `sizePointer` as the real call does, and return one of the ERROR_* codes.
using Responder = std::function<ULONG(IP_ADAPTER_ADDRESSES*, ULONG*)>;

inline std::vector<Call>& calls()
{
  static std::vector<Call> recorded;
  return recorded;
}

inline Responder& responder()
{
  static Responder answer;
  return answer;
}

inline void reset()
{
  calls().clear();
  responder() = Responder();
}

} // namespace zene_win32_host

inline ULONG GetAdaptersAddresses(ULONG family,
                                  ULONG flags,
                                  PVOID /*reserved*/,
                                  IP_ADAPTER_ADDRESSES* adapterAddresses,
                                  ULONG* sizePointer)
{
  zene_win32_host::calls().push_back(
    zene_win32_host::Call{family, flags, adapterAddresses, sizePointer ? *sizePointer : 0});

  if (!zene_win32_host::responder())
  {
    return ERROR_NOT_SUPPORTED;
  }
  return zene_win32_host::responder()(adapterAddresses, sizePointer);
}
