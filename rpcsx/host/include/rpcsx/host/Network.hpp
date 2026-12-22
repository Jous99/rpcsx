#pragma once

// The host's IPv4 connection, which the guest sees as its wired interface.

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string_view>

namespace rpcsx::host {
// Addresses are in network byte order.
struct NetworkInfo {
  std::uint32_t address = 0;
  std::uint32_t netmask = 0;
  std::uint32_t gateway = 0;
  std::array<std::uint32_t, 2> dns{};
  // Made up (locally administered): the host's one identifies the user's PC.
  // shortcut: the same on every console, derive it when a server needs it.
  std::array<std::uint8_t, 6> mac{0x02, 0, 0, 0, 0, 0x01};
  std::uint32_t mtu = 1500;
};

namespace detail {
// Asks the host; empty when it has no route to the internet.
inline std::optional<NetworkInfo> queryNetworkInfo();
} // namespace detail

// Remembers the answer for a few seconds: the guest polls the link state.
inline std::optional<NetworkInfo> getNetworkInfo() {
  static std::mutex mutex;
  static std::optional<NetworkInfo> info;
  static std::chrono::steady_clock::time_point expires{};

  std::lock_guard lock(mutex);
  auto now = std::chrono::steady_clock::now();
  if (now >= expires) {
    info = detail::queryNetworkInfo();
    expires = now + std::chrono::seconds(5);
  }
  return info;
}

// Whether the guest's network cable is plugged in. RPCSX_NET_LINK=up or down
// overrides the state of the host.
inline bool isNetworkLinkUp() {
  static const std::string_view forced = [] {
    auto value = std::getenv("RPCSX_NET_LINK");
    return std::string_view(value == nullptr ? "" : value);
  }();
  if (forced == "up" || forced == "down") {
    return forced == "up";
  }
  return getNetworkInfo().has_value();
}
} // namespace rpcsx::host

#if defined(__linux__)
#include "rpcsx/host/linux/Network.hpp"
#elif defined(_WIN32)
#include "rpcsx/host/windows/Network.hpp"
#else
#error "rpcsx: host network is not implemented for this host OS"
#endif
