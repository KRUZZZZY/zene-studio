/* Copyright 2016, Ableton AG, Berlin. All rights reserved.
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 *  If you would like to incorporate Link into a proprietary software application,
 *  please contact <link-devs@ableton.com>.
 */

#pragma once

#include <ableton/discovery/AsioTypes.hpp>
#include <iphlpapi.h>
#include <map>
#include <stdio.h>
#include <string>
#include <vector>
#include <winsock2.h>
#include <ws2tcpip.h>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace ableton
{
namespace platforms
{
namespace windows
{
namespace detail
{
// RAII type to make [get,free]ifaddrs function pairs exception safe
class GetIfAddrs
{
public:
  GetIfAddrs()
  {
    const int MAX_TRIES = 3;               // MSFT recommendation
    const int WORKING_BUFFER_SIZE = 15000; // MSFT recommendation

    DWORD adapter_addrs_buffer_size = WORKING_BUFFER_SIZE;
    for (int i = 0; i < MAX_TRIES; i++)
    {
      adapter_addrs = (IP_ADAPTER_ADDRESSES*)malloc(adapter_addrs_buffer_size);
      assert(adapter_addrs);
      if (adapter_addrs == NULL)
      {
        return;
      }

      DWORD error =
        ::GetAdaptersAddresses(AF_UNSPEC,
                               GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST
                                 | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME,
                               NULL,
                               adapter_addrs,
                               &adapter_addrs_buffer_size);

      if (error == ERROR_SUCCESS)
      {
        break;
      }

      // The call returned no list, so the buffer holds none: on Windows it is
      // left uninitialised, and withIfAddrs() would walk it as an adapter list.
      // Free it before the next attempt (a buffer too small is retried with the
      // size the call asked for) and on the way out, so only a list the call
      // actually returned is ever scanned.
      free(adapter_addrs);
      adapter_addrs = NULL;
    }
  }
  ~GetIfAddrs()
  {
    if (adapter_addrs)
      free(adapter_addrs);
  }

  // RAII must not copy
  GetIfAddrs(GetIfAddrs&) = delete;
  GetIfAddrs& operator=(GetIfAddrs&) = delete;

  template <typename Function>
  void withIfAddrs(Function f)
  {
    if (adapter_addrs)
      f(*adapter_addrs);
  }

private:
  //! Null until a call returns a list, and null again after every failure: the
  //! one condition withIfAddrs() trusts.
  IP_ADAPTER_ADDRESSES* adapter_addrs = NULL;
  IP_ADAPTER_ADDRESSES* adapter;
};

} // namespace detail

struct ScanIpIfAddrs
{
  // Scan active network interfaces and return corresponding addresses
  // for all ip-based interfaces.
  std::vector<discovery::IpAddress> operator()()
  {
    std::vector<discovery::IpAddress> addrs;
    std::map<std::string, discovery::IpAddress> IpInterfaceNames;

    detail::GetIfAddrs getIfAddrs;
    getIfAddrs.withIfAddrs(
      [&](const IP_ADAPTER_ADDRESSES& interfaces)
      {
        const IP_ADAPTER_ADDRESSES* networkInterface;
        for (networkInterface = &interfaces; networkInterface;
             networkInterface = networkInterface->Next)
        {
          // An adapter that is not operational keeps the addresses configured
          // for it - a cable that is unplugged, a NIC that is disabled, a VPN
          // that is down - and those addresses lead nowhere. The posix port
          // skips the same interfaces (IFF_RUNNING, see
          // ableton/platforms/posix/ScanIpIfAddrs.hpp) and this scan covers the
          // active interfaces, so only an operational adapter is reported.
          if (IfOperStatusUp != networkInterface->OperStatus)
          {
            continue;
          }
          for (IP_ADAPTER_UNICAST_ADDRESS* address =
                 networkInterface->FirstUnicastAddress;
               NULL != address;
               address = address->Next)
          {
            auto family = address->Address.lpSockaddr->sa_family;
            if (AF_INET == family)
            {
              // IPv4
              SOCKADDR_IN* addr4 =
                reinterpret_cast<SOCKADDR_IN*>(address->Address.lpSockaddr);
              const auto bytes = reinterpret_cast<const char*>(&addr4->sin_addr);
              const auto ipv4address =
                discovery::makeAddressFromBytes<discovery::IpAddressV4>(bytes);
              addrs.emplace_back(ipv4address);
              IpInterfaceNames.insert(
                std::make_pair(networkInterface->AdapterName, ipv4address));
            }
          }
        }
      });

    // Add IPv6 addresses as backup in case multicast on IPv4 fails
    getIfAddrs.withIfAddrs(
      [&](const IP_ADAPTER_ADDRESSES& interfaces)
      {
        const IP_ADAPTER_ADDRESSES* networkInterface;
        for (networkInterface = &interfaces; networkInterface;
             networkInterface = networkInterface->Next)
        {
          // No status test here: a name only enters IpInterfaceNames from the
          // pass above, which skipped every adapter that is not operational, so
          // such an adapter contributes no IPv6 address either.
          for (IP_ADAPTER_UNICAST_ADDRESS* address =
                 networkInterface->FirstUnicastAddress;
               NULL != address;
               address = address->Next)
          {
            auto family = address->Address.lpSockaddr->sa_family;
            if (AF_INET6 == family
                && IpInterfaceNames.find(networkInterface->AdapterName)
                     != IpInterfaceNames.end())
            {
              SOCKADDR_IN6* sockAddr =
                reinterpret_cast<SOCKADDR_IN6*>(address->Address.lpSockaddr);
              const auto scopeId = sockAddr->sin6_scope_id;
              const auto bytes = reinterpret_cast<const char*>(&sockAddr->sin6_addr);
              const auto addr6 =
                discovery::makeAddressFromBytes<discovery::IpAddressV6>(bytes, scopeId);
              if (!addr6.is_loopback() && addr6.is_link_local())
              {
                addrs.emplace_back(addr6);
              }
            }
          }
        }
      });

    return addrs;
  }
};

} // namespace windows
} // namespace platforms
} // namespace ableton
