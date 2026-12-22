#pragma once

// Windows implementation of rpcsx/host/Network.hpp. Include that header
// instead.

#include "rpcsx/host/windows/Windows.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <algorithm>
#include <cstring>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace rpcsx::host::detail {
inline std::optional<NetworkInfo> queryNetworkInfo() {
  // The interface that would reach a public address; nothing is sent.
  DWORD index = 0;
  if (GetBestInterface(0x08080808, &index) != NO_ERROR) {
    return {};
  }

  ULONG size = 16 * 1024;
  std::vector<std::byte> buffer;
  ULONG error = ERROR_BUFFER_OVERFLOW;
  for (int i = 0; i < 3 && error == ERROR_BUFFER_OVERFLOW; ++i) {
    buffer.resize(size);
    error = GetAdaptersAddresses(
        AF_INET,
        GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST |
            GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_FRIENDLY_NAME,
        nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()),
        &size);
  }
  if (error != NO_ERROR) {
    return {};
  }

  auto toIpv4 = [](const SOCKET_ADDRESS &address) -> std::uint32_t {
    if (address.lpSockaddr == nullptr ||
        address.lpSockaddr->sa_family != AF_INET) {
      return 0;
    }
    return reinterpret_cast<const sockaddr_in *>(address.lpSockaddr)
        ->sin_addr.s_addr;
  };

  for (auto adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
       adapter != nullptr; adapter = adapter->Next) {
    if (adapter->IfIndex != index || adapter->OperStatus != IfOperStatusUp ||
        adapter->FirstUnicastAddress == nullptr) {
      continue;
    }

    NetworkInfo info;
    auto unicast = adapter->FirstUnicastAddress;
    info.address = toIpv4(unicast->Address);
    ULONG mask = 0;
    ConvertLengthToIpv4Mask(unicast->OnLinkPrefixLength, &mask);
    info.netmask = mask;
    if (adapter->FirstGatewayAddress != nullptr) {
      info.gateway = toIpv4(adapter->FirstGatewayAddress->Address);
    }

    std::size_t dnsCount = 0;
    for (auto dns = adapter->FirstDnsServerAddress;
         dns != nullptr && dnsCount < info.dns.size(); dns = dns->Next) {
      if (auto address = toIpv4(dns->Address)) {
        info.dns[dnsCount++] = address;
      }
    }

    std::memcpy(info.mac.data(), adapter->PhysicalAddress,
                std::min<std::size_t>(adapter->PhysicalAddressLength,
                                      info.mac.size()));
    info.mtu = std::min<ULONG>(adapter->Mtu, 1500);

    if (info.address == 0) {
      return {};
    }
    return info;
  }

  return {};
}
} // namespace rpcsx::host::detail
