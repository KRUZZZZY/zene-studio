/*
 * AbletonLinkWindowsInterfaceScanTest.cpp - Link's Windows interface scan must
 *                                            only walk a list the API returned,
 *                                            and only operational adapters may
 *                                            contribute addresses.
 *
 * THE CLAIM: GetAdaptersAddresses answers with a list OR an error. When it
 * answers with an error, the buffer it was given holds no adapter list - on
 * Windows it is left uninitialised - so the scan must not walk it. The port
 * (ableton/platforms/windows/ScanIpIfAddrs.hpp, vendored under src/3rdparty)
 * handled only ERROR_SUCCESS and ERROR_BUFFER_OVERFLOW: after any other error,
 * such as ERROR_NO_DATA, the malloc'd buffer stayed in the object, and
 * withIfAddrs() handed its contents to the scanner as an adapter list.
 *
 * THE SECOND CLAIM (cluster new-p17-160): the scan is documented as covering
 * active interfaces, and the posix port filters on IFF_RUNNING, but the Windows
 * port added every IPv4 address it found - including the addresses of an
 * adapter that is not operational (OperStatus != IfOperStatusUp). A cable that
 * is unplugged, a NIC that is disabled or a VPN that is down keeps its
 * configured address, and Link discovery then tries to use it. Every scripted
 * adapter therefore carries the status the stand-in reports for it, and each
 * non-up status must contribute nothing.
 *
 * HOW. Zene never builds the Windows port (ableton/platforms/Config.hpp selects
 * it only under LINK_PLATFORM_WINDOWS), so this test compiles the port's own
 * source text on the host against the stand-in Windows IP Helper API in
 * win32-iphlpapi-host/. The stand-in records each call and answers with the
 * error the test asks for.
 *
 * A FAILED CALL'S BUFFER IS UNINITIALISED ON WINDOWS, and a test cannot read
 * uninitialised memory deterministically. So each scripted failure fills the
 * buffer with a complete, walkable list first: a scan of a failed buffer is
 * then visible as the address below (10.9.9.9) rather than as a segfault, and
 * the same walk crashes on Windows only because that memory is garbage there.
 *
 * WHAT IT CANNOT PROVE: a real Windows host's GetAdaptersAddresses answers, and
 * the layout of the real SDK structures beyond the fields the port reads (the
 * stand-in declares those, see iphlpapi.h).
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <ableton/platforms/windows/ScanIpIfAddrs.hpp>

#include <array>
#include <cstring>
#include <vector>

namespace
{
using ableton::discovery::IpAddress;
using ableton::platforms::windows::ScanIpIfAddrs;
using ableton::platforms::windows::detail::GetIfAddrs;

// The four octets of an IPv4 address a scripted answer reports.
using Octets = std::array<unsigned char, 4>;

// The MSFT recommendation the port starts from, asserted so a change to it is
// a visible decision rather than a silent one.
constexpr unsigned long kWorkingBufferSize = 15000;

// The number of scratch octets the port takes from the address family
// structures the stand-in provides.
IpAddress addressOf(const char* text)
{
  return ableton::discovery::makeAddress(text);
}

// What a failed call leaves behind here: a complete list, never a list the
// port may use. Pre-fix the port reported this address as an interface address.
std::vector<Octets> poison()
{
  return {Octets{10, 9, 9, 9}};
}

// The names the scripted adapters carry. Windows names every adapter apart, and
// the port keys its IPv6 pass by name, so each record gets its own.
const std::array<const char*, 4> kAdapterNames = {
  {"eth-zene-0", "eth-zene-1", "eth-zene-2", "eth-zene-3"}};

// One scripted adapter: the operational status it reports and the IPv4
// addresses it holds.
struct ScriptedAdapter
{
  IF_OPER_STATUS operStatus;
  std::vector<Octets> octets;
};

// The bytes one adapter carrying its unicast addresses occupies.
std::size_t adapterBytes(const ScriptedAdapter& adapter)
{
  return sizeof(IP_ADAPTER_ADDRESSES)
         + adapter.octets.size()
             * (sizeof(IP_ADAPTER_UNICAST_ADDRESS) + sizeof(sockaddr_in));
}

std::size_t layoutBytes(const std::vector<ScriptedAdapter>& adapters)
{
  std::size_t bytes = 0;
  for (const auto& adapter : adapters)
  {
    bytes += adapterBytes(adapter);
  }
  return bytes;
}

// The list a scripted answer reports when the question is not about adapter
// status: one operational adapter holding `octets`.
std::vector<ScriptedAdapter> oneOperationalAdapter(const std::vector<Octets>& octets)
{
  return {ScriptedAdapter{IfOperStatusUp, octets}};
}

// Lay out an adapter list in `buffer` the way GetAdaptersAddresses arranges the
// memory it hands back: each adapter record, then its unicast records, then
// their sockaddrs, every pointer into the same buffer, and the adapters linked
// through Next in the order scripted.
void writeAdapterList(void* buffer, const std::vector<ScriptedAdapter>& adapters)
{
  auto* cursor = static_cast<unsigned char*>(buffer);
  IP_ADAPTER_ADDRESSES* previous = nullptr;

  for (std::size_t n = 0; n < adapters.size(); ++n)
  {
    const ScriptedAdapter& scripted = adapters[n];
    auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(cursor);
    auto* unicast = reinterpret_cast<IP_ADAPTER_UNICAST_ADDRESS*>(cursor + sizeof(IP_ADAPTER_ADDRESSES));
    auto* sockaddrs = reinterpret_cast<sockaddr_in*>(unicast + scripted.octets.size());

    *adapter = IP_ADAPTER_ADDRESSES{};
    adapter->Length = sizeof(IP_ADAPTER_ADDRESSES);
    adapter->AdapterName = const_cast<char*>(kAdapterNames[n % kAdapterNames.size()]);
    adapter->OperStatus = scripted.operStatus;
    adapter->Next = nullptr;
    adapter->FirstUnicastAddress = scripted.octets.empty() ? nullptr : &unicast[0];
    if (previous)
    {
      previous->Next = adapter;
    }
    previous = adapter;

    for (std::size_t i = 0; i < scripted.octets.size(); ++i)
    {
      unicast[i] = IP_ADAPTER_UNICAST_ADDRESS{};
      unicast[i].Next = (i + 1 < scripted.octets.size()) ? &unicast[i + 1] : nullptr;
      unicast[i].Address.iSockaddrLength = sizeof(sockaddr_in);
      unicast[i].Address.lpSockaddr = reinterpret_cast<sockaddr*>(&sockaddrs[i]);
      sockaddrs[i] = sockaddr_in{};
      sockaddrs[i].sin_family = AF_INET;
      std::memcpy(&sockaddrs[i].sin_addr, scripted.octets[i].data(), scripted.octets[i].size());
    }

    cursor += adapterBytes(scripted);
  }
}

// Answer with `error`, after writing `adapters` into the caller's buffer. A
// buffer the answer does not fit in is reported the way the API reports it.
ULONG answerWithAdapters(IP_ADAPTER_ADDRESSES* buffer,
                         ULONG* size,
                         DWORD error,
                         const std::vector<ScriptedAdapter>& adapters)
{
  const std::size_t needed = layoutBytes(adapters);
  if (*size < needed)
  {
    *size = static_cast<ULONG>(needed);
    return ERROR_BUFFER_OVERFLOW;
  }
  writeAdapterList(buffer, adapters);
  return error;
}

// The same for an answer about one operational adapter's IPv4 addresses.
ULONG answerWithList(IP_ADAPTER_ADDRESSES* buffer,
                     ULONG* size,
                     DWORD error,
                     const std::vector<Octets>& octets)
{
  return answerWithAdapters(buffer, size, error, oneOperationalAdapter(octets));
}
} // namespace

class AbletonLinkWindowsInterfaceScanTest : public QObject
{
  Q_OBJECT

private slots:
  void init() { zene_win32_host::reset(); }
  void cleanup() { zene_win32_host::reset(); }

  // Normal path: one adapter with two IPv4 addresses, both reported in order,
  // and the call made with the flags and the starting buffer size the port
  // documents.
  void successScansTheList()
  {
    zene_win32_host::responder() = [](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      return answerWithList(
        buffer, size, ERROR_SUCCESS, {Octets{10, 1, 2, 3}, Octets{10, 1, 2, 4}});
    };

    const auto addrs = ScanIpIfAddrs{}();

    QCOMPARE(addrs.size(), std::size_t(2));
    QCOMPARE(addrs[0], addressOf("10.1.2.3"));
    QCOMPARE(addrs[1], addressOf("10.1.2.4"));

    QCOMPARE(zene_win32_host::calls().size(), std::size_t(1));
    const auto& call = zene_win32_host::calls().front();
    QCOMPARE(call.family, static_cast<ULONG>(AF_UNSPEC));
    QCOMPARE(call.flags,
             static_cast<ULONG>(GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST
                                | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME));
    QCOMPARE(call.bufferSize, kWorkingBufferSize);
  }

  // Reconfiguration: the first answer says the buffer is too small and names
  // the size it needs; the second attempt uses that size and its list is read.
  void overflowGrowsTheBufferAndScansTheNewOne()
  {
    int answer = 0;
    zene_win32_host::responder() = [&answer](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      ++answer;
      if (answer == 1)
      {
        *size = 48000;
        return ERROR_BUFFER_OVERFLOW;
      }
      return answerWithList(buffer, size, ERROR_SUCCESS, {Octets{10, 7, 7, 7}});
    };

    const auto addrs = ScanIpIfAddrs{}();

    QCOMPARE(addrs.size(), std::size_t(1));
    QCOMPARE(addrs[0], addressOf("10.7.7.7"));
    QCOMPARE(zene_win32_host::calls().size(), std::size_t(2));
    QCOMPARE(zene_win32_host::calls()[1].bufferSize, 48000UL);
  }

  // Exhaustion: three buffer-too-small answers end the scan with nothing. The
  // buffer was already freed before this change; it must stay that way.
  void overflowExhaustionScansNothing()
  {
    zene_win32_host::responder() = [](IP_ADAPTER_ADDRESSES*, ULONG* size) -> ULONG {
      *size = *size * 2;
      return ERROR_BUFFER_OVERFLOW;
    };

    const auto addrs = ScanIpIfAddrs{}();

    QVERIFY(addrs.empty());
    QCOMPARE(zene_win32_host::calls().size(), std::size_t(3));
    QCOMPARE(zene_win32_host::calls()[1].bufferSize, kWorkingBufferSize * 2);
    QCOMPARE(zene_win32_host::calls()[2].bufferSize, kWorkingBufferSize * 4);
  }

  // Failure: ERROR_NO_DATA is "no interfaces", not "the buffer is too small".
  // Nothing may be reported from the buffer that answer left behind.
  void hardErrorScansNothing()
  {
    zene_win32_host::responder() = [](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      return answerWithList(buffer, size, ERROR_NO_DATA, poison());
    };

    const auto addrs = ScanIpIfAddrs{}();

    QVERIFY(addrs.empty());
    QCOMPARE(zene_win32_host::calls().size(), std::size_t(3));
  }

  // Failure after a retry: the remaining attempts report an error of their own,
  // and none of their buffers may be scanned - not even the one whose size the
  // first answer asked for.
  void hardErrorAfterOverflowScansNothing()
  {
    int answer = 0;
    zene_win32_host::responder() = [&answer](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      ++answer;
      if (answer == 1)
      {
        *size = 48000;
        return ERROR_BUFFER_OVERFLOW;
      }
      return answerWithList(buffer, size, ERROR_NO_DATA, poison());
    };

    const auto addrs = ScanIpIfAddrs{}();

    QVERIFY(addrs.empty());
    QCOMPARE(zene_win32_host::calls().size(), std::size_t(3));
    QCOMPARE(zene_win32_host::calls()[1].bufferSize, 48000UL);
    QCOMPARE(zene_win32_host::calls()[2].bufferSize, 48000UL);
  }

  // A failed attempt must not end discovery: the retry that follows an error
  // reads the list it gets.
  void aRetryAfterAHardErrorStillFindsAdapters()
  {
    int answer = 0;
    zene_win32_host::responder() = [&answer](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      ++answer;
      if (answer == 1)
      {
        return answerWithList(buffer, size, ERROR_NO_DATA, poison());
      }
      return answerWithList(buffer, size, ERROR_SUCCESS, {Octets{10, 5, 5, 5}});
    };

    const auto addrs = ScanIpIfAddrs{}();

    QCOMPARE(addrs.size(), std::size_t(1));
    QCOMPARE(addrs[0], addressOf("10.5.5.5"));
    QCOMPARE(zene_win32_host::calls().size(), std::size_t(2));
  }

  // The bug of cluster new-p17-160: an adapter that is not operational still
  // reports the IPv4 addresses configured for it - an unplugged cable, a
  // disabled NIC, a VPN that is down - and the scan reported them as live
  // interface addresses for Link discovery to try. The posix port skips the
  // same interfaces (IFF_RUNNING, ableton/platforms/posix/ScanIpIfAddrs.hpp),
  // so an adapter that is not up must contribute nothing here either.
  void anAdapterThatIsDownIsSkipped()
  {
    zene_win32_host::responder() = [](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      return answerWithAdapters(buffer,
                                size,
                                ERROR_SUCCESS,
                                std::vector<ScriptedAdapter>{
                                  {IfOperStatusDown, {Octets{10, 4, 4, 4}}}});
    };

    const auto addrs = ScanIpIfAddrs{}();

    QVERIFY(addrs.empty());
    // The list was fetched and scanned; it simply held nothing operational.
    QCOMPARE(zene_win32_host::calls().size(), std::size_t(1));
  }

  // Mixed list: the operational adapter's addresses are still reported, in
  // order, and the non-operational one contributes nothing.
  void onlyTheOperationalAdaptersAddressesAreReported()
  {
    zene_win32_host::responder() = [](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      return answerWithAdapters(
        buffer,
        size,
        ERROR_SUCCESS,
        std::vector<ScriptedAdapter>{
          {IfOperStatusDown, {Octets{10, 1, 1, 1}}},
          {IfOperStatusUp, {Octets{10, 2, 2, 2}, Octets{10, 2, 2, 3}}}});
    };

    const auto addrs = ScanIpIfAddrs{}();

    QCOMPARE(addrs.size(), std::size_t(2));
    QCOMPARE(addrs[0], addressOf("10.2.2.2"));
    QCOMPARE(addrs[1], addressOf("10.2.2.3"));
    QCOMPARE(zene_win32_host::calls().size(), std::size_t(1));
  }

  // A non-operational adapter in the middle of the list must not end the walk:
  // the adapters after it are scanned as before.
  void aNonOperationalAdapterDoesNotHideTheAdaptersAfterIt()
  {
    zene_win32_host::responder() = [](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      return answerWithAdapters(
        buffer,
        size,
        ERROR_SUCCESS,
        std::vector<ScriptedAdapter>{
          {IfOperStatusUp, {Octets{10, 5, 1, 1}}},
          {IfOperStatusLowerLayerDown, {Octets{10, 9, 9, 9}}},
          {IfOperStatusUp, {Octets{10, 5, 1, 2}}}});
    };

    const auto addrs = ScanIpIfAddrs{}();

    QCOMPARE(addrs.size(), std::size_t(2));
    QCOMPARE(addrs[0], addressOf("10.5.1.1"));
    QCOMPARE(addrs[1], addressOf("10.5.1.2"));
  }

  // Every status the SDK defines other than IfOperStatusUp means the adapter is
  // not carrying traffic, so none of them may contribute an address.
  void everyNonOperationalStateIsSkipped_data()
  {
    QTest::addColumn<int>("operStatus");

    QTest::newRow("down") << int(IfOperStatusDown);
    QTest::newRow("testing") << int(IfOperStatusTesting);
    QTest::newRow("unknown") << int(IfOperStatusUnknown);
    QTest::newRow("dormant") << int(IfOperStatusDormant);
    QTest::newRow("not-present") << int(IfOperStatusNotPresent);
    QTest::newRow("lower-layer-down") << int(IfOperStatusLowerLayerDown);
  }

  void everyNonOperationalStateIsSkipped()
  {
    QFETCH(int, operStatus);

    zene_win32_host::responder() = [operStatus](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      return answerWithAdapters(
        buffer,
        size,
        ERROR_SUCCESS,
        std::vector<ScriptedAdapter>{
          {static_cast<IF_OPER_STATUS>(operStatus), {Octets{10, 6, 6, 6}}}});
    };

    const auto addrs = ScanIpIfAddrs{}();

    QVERIFY(addrs.empty());
    QCOMPARE(zene_win32_host::calls().size(), std::size_t(1));
  }

  // The recorded list's own header: the address family was asked for, and the
  // scanner reaches the first record only through withIfAddrs.
  void withIfAddrsIsCalledOnTheListTheApiReturned()
  {
    zene_win32_host::responder() = [](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      return answerWithList(buffer, size, ERROR_SUCCESS, {Octets{10, 3, 3, 3}});
    };

    GetIfAddrs scan;
    int visited = 0;
    int family = 0;
    scan.withIfAddrs(
      [&visited, &family](const IP_ADAPTER_ADDRESSES& first)
      {
        ++visited;
        family = first.FirstUnicastAddress->Address.lpSockaddr->sa_family;
      });

    QCOMPARE(visited, 1);
    QCOMPARE(family, static_cast<int>(AF_INET));
  }

  // The same seam after a failure: withIfAddrs is not called at all, so no
  // caller of the scan can see a buffer the API refused to fill.
  void withIfAddrsIsNotCalledOnAHardError()
  {
    zene_win32_host::responder() = [](IP_ADAPTER_ADDRESSES* buffer, ULONG* size) -> ULONG {
      return answerWithList(buffer, size, ERROR_NO_DATA, poison());
    };

    GetIfAddrs scan;
    int visited = 0;
    scan.withIfAddrs([&visited](const IP_ADAPTER_ADDRESSES&) { ++visited; });

    QCOMPARE(visited, 0);
  }
};

QTEST_GUILESS_MAIN(AbletonLinkWindowsInterfaceScanTest)
#include "AbletonLinkWindowsInterfaceScanTest.moc"
