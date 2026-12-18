#pragma once

// Linux implementation of rpcsx/host/Thread.hpp. Include that header instead.

#include <cerrno>
#include <csignal>
#include <pthread.h>
#include <sched.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <unistd.h>

namespace rpcsx::host {
inline bool interruptThread(ThreadHandle thread, int value) {
  return pthread_sigqueue(thread, SIGUSR1, {.sival_int = value}) == 0;
}

inline bool interruptProcess(std::int64_t hostPid, int value) {
  return ::sigqueue(static_cast<pid_t>(hostPid), SIGUSR1,
                    {.sival_int = value}) == 0;
}

inline bool terminateProcess(std::int64_t hostPid) {
  return ::kill(static_cast<pid_t>(hostPid), SIGKILL) == 0;
}

inline std::int64_t currentThreadId() { return ::gettid(); }
inline std::int64_t currentProcessId() { return ::getpid(); }
inline ThreadHandle currentThreadHandle() { return pthread_self(); }

inline bool setThreadName(ThreadHandle thread, const char *name) {
  return pthread_setname_np(thread, name) == 0;
}

inline void setCurrentThreadName(const char *name) {
  pthread_setname_np(pthread_self(), name);
}

inline std::int64_t forkProcess() { return ::fork(); }

inline unsigned hostCpuCount() { return static_cast<unsigned>(get_nprocs()); }

namespace detail {
inline cpu_set_t toCpuSet(std::uint64_t hostCpuMask) {
  cpu_set_t result{};
  for (unsigned cpu = 0; cpu < 64; ++cpu) {
    if (hostCpuMask & (std::uint64_t{1} << cpu)) {
      CPU_SET(cpu, &result);
    }
  }
  return result;
}
} // namespace detail

inline bool setThreadAffinity(ThreadHandle thread, std::uint64_t hostCpuMask) {
  auto cpuSet = detail::toCpuSet(hostCpuMask);
  return pthread_setaffinity_np(thread, sizeof(cpuSet), &cpuSet) == 0;
}

inline bool setProcessAffinity(std::int64_t hostPid,
                               std::uint64_t hostCpuMask) {
  auto cpuSet = detail::toCpuSet(hostCpuMask);
  return sched_setaffinity(static_cast<pid_t>(hostPid), sizeof(cpuSet),
                           &cpuSet) == 0;
}

inline bool setThreadPriority(ThreadHandle thread, int guestPriority) {
  int hostPolicy = SCHED_RR;
  auto prioMin = sched_get_priority_min(hostPolicy);
  auto prioMax = sched_get_priority_max(hostPolicy);
  ::sched_param hostParam{};
  hostParam.sched_priority =
      (guestPriority * (prioMax - prioMin + 1)) / 1000 - prioMin;

  if (pthread_setschedparam(thread, hostPolicy, &hostParam) == 0) {
    return true;
  }

  // Real-time scheduling needs privileges; fall back to the normal policies.
  auto normPrio = guestPriority / 1000.f;
  hostParam.sched_priority = 0;

  if (normPrio < 0.3f) {
    hostPolicy = SCHED_BATCH;
  } else if (normPrio < 0.7f) {
    hostPolicy = SCHED_OTHER;
  } else {
    hostPolicy = SCHED_IDLE;
  }

  return pthread_setschedparam(thread, hostPolicy, &hostParam) == 0;
}

inline std::int64_t waitProcess(std::int64_t hostPid, int options,
                                int &status) {
  int result = ::waitpid(static_cast<pid_t>(hostPid), &status, options);
  return result < 0 ? -errno : result;
}
} // namespace rpcsx::host
