#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace orbis {
// The default route as a FreeBSD rt_msghdr followed by its destination,
// gateway and netmask, each a sockaddr_in. The gateway is in network order.
inline std::array<std::byte, 0x98 + 3 * 16>
makeDefaultRouteMessage(std::uint32_t gateway, std::uint16_t interfaceIndex,
                        std::uint64_t mtu) {
  std::array<std::byte, 0x98 + 3 * 16> message{};
  auto put = [&](std::size_t at, auto value) {
    std::memcpy(message.data() + at, &value, sizeof(value));
  };
  put(0x00, std::uint16_t(message.size()));
  put(0x02, std::uint8_t(5)); // RTM_VERSION
  put(0x03, std::uint8_t(4)); // RTM_GET
  put(0x04, interfaceIndex);
  put(0x08, std::uint32_t(0x803)); // up, gateway, static
  put(0x0c, std::uint32_t(7));     // destination, gateway, netmask follow
  put(0x30, mtu);
  for (std::size_t at = 0x98; at < message.size(); at += 16) {
    put(at, std::uint8_t(16));    // length
    put(at + 1, std::uint8_t(2)); // AF_INET
  }
  put(0x98 + 16 + 4, gateway);
  return message;
}
} // namespace orbis
