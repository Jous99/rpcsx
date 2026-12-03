#pragma once

// Linux implementation of rpcsx/host/Time.hpp. Include that header instead.

#include <cerrno>
#include <time.h>

namespace rpcsx::host {
inline Time readClock(Clock clock) {
  clockid_t id = CLOCK_REALTIME;
  switch (clock) {
  case Clock::Realtime:
    id = CLOCK_REALTIME;
    break;
  case Clock::Monotonic:
    id = CLOCK_MONOTONIC;
    break;
  case Clock::ProcessCpuTime:
    id = CLOCK_PROCESS_CPUTIME_ID;
    break;
  case Clock::ThreadCpuTime:
    id = CLOCK_THREAD_CPUTIME_ID;
    break;
  }

  ::timespec value{};
  ::clock_gettime(id, &value);
  return {.sec = value.tv_sec, .nsec = value.tv_nsec};
}

inline bool sleepFor(Time duration, Time &remaining) {
  ::timespec request{.tv_sec = static_cast<time_t>(duration.sec),
                     .tv_nsec = static_cast<long>(duration.nsec)};
  ::timespec left{};
  if (::nanosleep(&request, &left) != 0 && errno == EINTR) {
    remaining = {.sec = left.tv_sec, .nsec = left.tv_nsec};
    return false;
  }

  remaining = {};
  return true;
}

inline bool toLocalTime(std::time_t time, std::tm &result) {
  return ::localtime_r(&time, &result) == &result;
}

inline std::int64_t utcOffset(std::time_t time) {
  std::tm local{};
  if (!toLocalTime(time, local)) {
    return 0;
  }
  return local.tm_gmtoff;
}
} // namespace rpcsx::host
