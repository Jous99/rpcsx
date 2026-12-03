#pragma once

// Host clocks and time zone, as seen by the Orbis kernel.

#include <cstdint>
#include <ctime>

namespace rpcsx::host {
struct Time {
  std::int64_t sec;
  std::int64_t nsec;
};

enum class Clock {
  Realtime,
  Monotonic,
  ProcessCpuTime,
  ThreadCpuTime,
};

inline Time readClock(Clock clock);

// Sleeps for `duration`. Returns false when a signal interrupted the sleep;
// `remaining` then holds the time left.
inline bool sleepFor(Time duration, Time &remaining);

// Converts to local time. Returns false on failure.
inline bool toLocalTime(std::time_t time, std::tm &result);

// Offset of local time from UTC at `time`, in seconds (east is positive).
inline std::int64_t utcOffset(std::time_t time);
} // namespace rpcsx::host

#if defined(__linux__)
#include "rpcsx/host/linux/Time.hpp"
#elif defined(_WIN32)
#include "rpcsx/host/windows/Time.hpp"
#else
#error "rpcsx: host time is not implemented for this host OS"
#endif
