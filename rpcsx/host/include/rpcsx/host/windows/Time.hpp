#pragma once

// Windows implementation of rpcsx/host/Time.hpp. Include that header instead.

#include "rpcsx/host/windows/Windows.hpp"
#include <chrono>
#include <thread>

namespace rpcsx::host {
namespace detail {
template <typename Duration> Time toTime(Duration duration) {
  auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(duration);
  return {.sec = ns.count() / 1'000'000'000,
          .nsec = ns.count() % 1'000'000'000};
}

// FILETIME counts 100 ns intervals.
inline Time fromFileTimes(const FILETIME &kernel, const FILETIME &user) {
  auto toTicks = [](const FILETIME &time) {
    return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) |
           time.dwLowDateTime;
  };
  auto ticks = toTicks(kernel) + toTicks(user);
  return {.sec = static_cast<std::int64_t>(ticks / 10'000'000),
          .nsec = static_cast<std::int64_t>(ticks % 10'000'000) * 100};
}
} // namespace detail

inline Time readClock(Clock clock) {
  FILETIME creation, exit, kernel, user;

  switch (clock) {
  case Clock::Realtime:
    return detail::toTime(
        std::chrono::system_clock::now().time_since_epoch());
  case Clock::Monotonic:
    return detail::toTime(
        std::chrono::steady_clock::now().time_since_epoch());
  case Clock::ProcessCpuTime:
    if (GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel,
                        &user)) {
      return detail::fromFileTimes(kernel, user);
    }
    return {};
  case Clock::ThreadCpuTime:
    if (GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user)) {
      return detail::fromFileTimes(kernel, user);
    }
    return {};
  }

  return {};
}

inline bool sleepFor(Time duration, Time &remaining) {
  // TODO(windows-port): guest signals cannot interrupt the sleep yet.
  std::this_thread::sleep_for(std::chrono::seconds(duration.sec) +
                              std::chrono::nanoseconds(duration.nsec));
  remaining = {};
  return true;
}

inline bool toLocalTime(std::time_t time, std::tm &result) {
  return localtime_s(&result, &time) == 0;
}

inline std::int64_t utcOffset(std::time_t time) {
  std::tm local{};
  if (!toLocalTime(time, local)) {
    return 0;
  }

  // _mkgmtime reads the broken-down local time as if it were UTC.
  return static_cast<std::int64_t>(_mkgmtime(&local) - time);
}
} // namespace rpcsx::host
