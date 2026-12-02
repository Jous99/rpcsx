#pragma once

// Windows implementation of rpcsx/host/Thread.hpp. Include that header instead.

#include "rpcsx/host/windows/Windows.hpp"
#include <cerrno>
#include <cstdio>

namespace rpcsx::host {
inline bool interruptThread(ThreadHandle, int value) {
  // TODO(windows-port): suspend the thread and redirect its context to the
  // guest signal logic (SuspendThread + SetThreadContext, or a special APC).
  std::fprintf(stderr, "rpcsx: interruptThread(%d) is not implemented on "
                       "Windows yet\n",
               value);
  errno = ENOSYS;
  return false;
}

inline bool interruptProcess(std::int64_t hostPid, int value) {
  // TODO(windows-port): needs the multi-process design (guest processes as
  // separate rpcsx.exe processes).
  std::fprintf(stderr, "rpcsx: interruptProcess(%lld, %d) is not implemented "
                       "on Windows yet\n",
               static_cast<long long>(hostPid), value);
  errno = ENOSYS;
  return false;
}

inline unsigned hostCpuCount() {
  return static_cast<unsigned>(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
}

inline bool setThreadAffinity(ThreadHandle thread, std::uint64_t hostCpuMask) {
  return SetThreadAffinityMask(static_cast<HANDLE>(thread),
                               static_cast<DWORD_PTR>(hostCpuMask)) != 0;
}

inline bool setProcessAffinity(std::int64_t hostPid,
                               std::uint64_t hostCpuMask) {
  HANDLE process = OpenProcess(PROCESS_SET_INFORMATION, FALSE,
                               static_cast<DWORD>(hostPid));
  if (process == nullptr) {
    return false;
  }

  bool result = SetProcessAffinityMask(
                    process, static_cast<DWORD_PTR>(hostCpuMask)) != FALSE;
  CloseHandle(process);
  return result;
}

inline bool setThreadPriority(ThreadHandle thread, int guestPriority) {
  int priority;
  if (guestPriority < 300) {
    priority = THREAD_PRIORITY_ABOVE_NORMAL;
  } else if (guestPriority < 700) {
    priority = THREAD_PRIORITY_NORMAL;
  } else {
    priority = THREAD_PRIORITY_BELOW_NORMAL;
  }

  return SetThreadPriority(static_cast<HANDLE>(thread), priority) != FALSE;
}

inline std::int64_t waitProcess(std::int64_t, int, int &) {
  // TODO(windows-port): needs the multi-process design.
  return -ENOSYS;
}
} // namespace rpcsx::host
