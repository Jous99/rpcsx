#pragma once

// Linux implementation of rpcsx/host/Network.hpp. Include that header instead.

#include <arpa/inet.h>
#include <cstring>
#include <fstream>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sstream>
#include <string>
#include <sys/socket.h>

namespace rpcsx::host::detail {
inline std::optional<NetworkInfo> queryNetworkInfo() {
  NetworkInfo info;

  // The interface of the default route.
  std::string interfaceName;
  std::ifstream routes("/proc/net/route");
  std::string line;
  std::getline(routes, line);
  while (std::getline(routes, line)) {
    std::istringstream fields(line);
    std::string name;
    std::uint32_t destination = 0, gateway = 0;
    if (fields >> name >> std::hex >> destination >> gateway &&
        destination == 0) {
      interfaceName = name;
      info.gateway = gateway; // already in network byte order
      break;
    }
  }
  if (interfaceName.empty()) {
    return {};
  }

  ifaddrs *addresses = nullptr;
  if (::getifaddrs(&addresses) != 0) {
    return {};
  }
  for (auto it = addresses; it != nullptr; it = it->ifa_next) {
    if (interfaceName == it->ifa_name && (it->ifa_flags & IFF_RUNNING) &&
        it->ifa_addr != nullptr && it->ifa_addr->sa_family == AF_INET &&
        it->ifa_netmask != nullptr) {
      info.address =
          reinterpret_cast<sockaddr_in *>(it->ifa_addr)->sin_addr.s_addr;
      info.netmask =
          reinterpret_cast<sockaddr_in *>(it->ifa_netmask)->sin_addr.s_addr;
      break;
    }
  }
  ::freeifaddrs(addresses);
  if (info.address == 0) {
    return {};
  }

  std::ifstream resolv("/etc/resolv.conf");
  std::size_t dnsCount = 0;
  while (dnsCount < info.dns.size() && std::getline(resolv, line)) {
    std::istringstream fields(line);
    std::string key, value;
    in_addr address{};
    if (fields >> key >> value && key == "nameserver" &&
        ::inet_pton(AF_INET, value.c_str(), &address) == 1) {
      info.dns[dnsCount++] = address.s_addr;
    }
  }

  std::ifstream mac("/sys/class/net/" + interfaceName + "/address");
  if (std::getline(mac, line)) {
    std::istringstream fields(line);
    std::string part;
    for (auto &byte : info.mac) {
      if (std::getline(fields, part, ':')) {
        byte = static_cast<std::uint8_t>(std::strtoul(part.c_str(), nullptr, 16));
      }
    }
  }
  return info;
}
} // namespace rpcsx::host::detail
