#include "rpcsx/host/Time.hpp"
#include "sys/sysproto.hpp"
#include "time.hpp"
#include "utils/Logs.hpp"

enum class ClockId {
  Realtime = 0,
  Virtual = 1,
  Prof = 2,
  Monotonic = 4,
  Uptime = 5,            // FreeBSD-specific
  UptimePrecise = 7,     // FreeBSD-specific
  UptimeFast = 8,        // FreeBSD-specific
  RealtimePrecise = 9,   // FreeBSD-specific
  RealtimeFast = 10,     // FreeBSD-specific
  MonotonicPrecise = 11, // FreeBSD-specific
  MonotonicFast = 12,    // FreeBSD-specific
  Second = 13,           // FreeBSD-specific
  ThreadCputimeId = 14,

  // orbis extension
  Proctime = 15,
  Network = 16,
  DebugNetwork = 17,
  AdNetwork = 18,
  RawNetwork = 19,
};

orbis::SysResult orbis::sys_clock_gettime(Thread *, clockid_t clock_id,
                                          ptr<timespec> tp) {
  timespec result{};

  auto getHostClock = [](rpcsx::host::Clock clock) {
    auto hostClock = rpcsx::host::readClock(clock);

    timespec result;
    result.sec = hostClock.sec;
    result.nsec = hostClock.nsec;
    return result;
  };

  switch (static_cast<ClockId>(clock_id)) {
  case ClockId::Realtime:
  case ClockId::RealtimePrecise:
    result = getHostClock(rpcsx::host::Clock::Realtime);
    break;

  case ClockId::RealtimeFast: {
    result = getHostClock(rpcsx::host::Clock::Realtime); // FIXME
    break;
  }
  case ClockId::Virtual:
    ORBIS_LOG_ERROR("Unimplemented ClockId::Virtual\n");
    break;
  case ClockId::Prof:
    ORBIS_LOG_ERROR("Unimplemented ClockId::Prof\n");
    break;

  case ClockId::Monotonic:
  case ClockId::MonotonicPrecise:
  case ClockId::Uptime:
  case ClockId::UptimePrecise: {
    result = getHostClock(rpcsx::host::Clock::Monotonic);
    break;
  }

  case ClockId::UptimeFast:
  case ClockId::MonotonicFast:
    result = getHostClock(rpcsx::host::Clock::Monotonic); // FIXME
    break;

  case ClockId::Second: {
    result = getHostClock(rpcsx::host::Clock::Monotonic); // FIXME
    result.nsec = 0;
    break;
  }
  case ClockId::ThreadCputimeId:
    result = getHostClock(rpcsx::host::Clock::ThreadCpuTime);
    break;
  case ClockId::Proctime: {
    // Wall time since the process started (sceKernelGetProcessTime), not
    // CPU time: Mono's Stopwatch reads it, and with CPU time an idle
    // process's timed waits barely advanced.
    static const auto start =
        getHostClock(rpcsx::host::Clock::Monotonic);
    auto now = getHostClock(rpcsx::host::Clock::Monotonic);
    result.sec = now.sec - start.sec;
    result.nsec = now.nsec - start.nsec;
    if (result.nsec < 0) {
      result.sec -= 1;
      result.nsec += 1'000'000'000;
    }
    break;
  }
  case ClockId::Network:
    // TODO
    // ORBIS_LOG_ERROR("Unimplemented ClockId::Network");
    result = getHostClock(rpcsx::host::Clock::ProcessCpuTime);
    break;
  case ClockId::DebugNetwork:
    // TODO
    // ORBIS_LOG_ERROR("Unimplemented ClockId::DebugNetwork");
    result = getHostClock(rpcsx::host::Clock::ProcessCpuTime);
    break;
  case ClockId::AdNetwork:
    // TODO
    // ORBIS_LOG_ERROR("Unimplemented ClockId::AdNetwork");
    result = getHostClock(rpcsx::host::Clock::ProcessCpuTime);
    break;
  case ClockId::RawNetwork:
    // TODO
    // ORBIS_LOG_ERROR("Unimplemented ClockId::RawNetwork");
    result = getHostClock(rpcsx::host::Clock::ProcessCpuTime);
    break;

  default:
    return ErrorCode::INVAL;
  }

  return uwrite(tp, result);
}
orbis::SysResult orbis::sys_clock_settime(Thread *thread, clockid_t clock_id,
                                          ptr<const timespec> tp) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_clock_getres(Thread *thread, clockid_t clock_id,
                                         ptr<timespec> tp) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_nanosleep(Thread *thread,
                                      cptr<orbis::timespec> rqtp,
                                      ptr<orbis::timespec> rmtp) {
  ORBIS_LOG_TRACE(__FUNCTION__, rqtp, rmtp);
  orbis::timespec value;
  if (auto e = uread(value, rqtp); e != ErrorCode{})
    return e;

  // An interrupted sleep returns early but is not reported as INTR: the
  // host's suspend/resume signals interrupt it often and the guest does not
  // expect EINTR there.
  rpcsx::host::Time remaining;
  rpcsx::host::sleepFor({.sec = static_cast<std::int64_t>(value.sec),
                         .nsec = static_cast<std::int64_t>(value.nsec)},
                        remaining);
  return {};
}
orbis::SysResult orbis::sys_gettimeofday(Thread *thread, ptr<orbis::timeval> tp,
                                         ptr<orbis::timezone> tzp) {
  ORBIS_LOG_TRACE(__FUNCTION__, tp, tzp);
  auto now = rpcsx::host::readClock(rpcsx::host::Clock::Realtime);
  if (tp) {
    orbis::timeval value;
    value.tv_sec = now.sec;
    value.tv_usec = now.nsec / 1000;
    if (auto e = uwrite(tp, value); e != ErrorCode{})
      return e;
  }
  if (tzp) {
    orbis::timezone value;
    value.tz_dsttime = 0; // TODO
    value.tz_mineast =
        rpcsx::host::utcOffset(static_cast<std::time_t>(now.sec)) / 60;
    if (auto e = uwrite(tzp, value); e != ErrorCode{})
      return e;
  }
  return {};
}
orbis::SysResult orbis::sys_settimeofday(Thread *thread, ptr<struct timeval> tp,
                                         ptr<orbis::timezone> tzp) {
  return {};
}
orbis::SysResult orbis::sys_getitimer(Thread *thread, uint which,
                                      ptr<struct itimerval> itv) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_setitimer(Thread *thread, uint which,
                                      ptr<struct itimerval> itv,
                                      ptr<struct itimerval> oitv) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_ktimer_create(Thread *thread, clockid_t clock_id,
                                          ptr<struct sigevent> evp,
                                          ptr<sint> timerid) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_ktimer_delete(Thread *thread, sint timerid) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_ktimer_settime(Thread *thread, sint timerid,
                                           sint flags,
                                           ptr<const struct itimerspec> value,
                                           ptr<struct itimerspec> ovalue) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_ktimer_gettime(Thread *thread, sint timerid,
                                           ptr<struct itimerspec> value) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_ktimer_getoverrun(Thread *thread, sint timerid) {
  return ErrorCode::NOSYS;
}
