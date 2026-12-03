#pragma once

// Windows implementation of rpcsx/host/Thread.hpp. Include that header instead.

#include "rpcsx/host/windows/Windows.hpp"
#include <cerrno>
#include <cstdio>

namespace rpcsx::host {
namespace detail {
// Set by rx::thread::initialize(): suspends the thread and runs the guest
// signal logic on it (what SIGUSR1 does on Linux).
inline bool (*interruptThreadHook)(ThreadHandle thread, int value) = nullptr;
} // namespace detail

inline bool interruptThread(ThreadHandle thread, int value) {
  if (detail::interruptThreadHook != nullptr) {
    return detail::interruptThreadHook(thread, value);
  }

  std::fprintf(stderr, "rpcsx: interruptThread(%d) before the guest threads "
                       "were initialized\n",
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

inline std::int64_t currentThreadId() { return GetCurrentThreadId(); }
inline std::int64_t currentProcessId() { return GetCurrentProcessId(); }

inline ThreadHandle currentThreadHandle() {
  // GetCurrentThread() only names the calling thread, so open a real handle.
  // It stays open for the life of the thread.
  return OpenThread(THREAD_ALL_ACCESS, FALSE, GetCurrentThreadId());
}

inline bool setThreadName(ThreadHandle thread, const char *name) {
  wchar_t wideName[64];
  if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wideName, 64) <= 0) {
    return false;
  }
  return SUCCEEDED(SetThreadDescription(static_cast<HANDLE>(thread), wideName));
}

inline void setCurrentThreadName(const char *name) {
  setThreadName(GetCurrentThread(), name);
}

inline std::int64_t forkProcess() {
  // TODO(windows-port): guest processes need the multi-process design
  // (CreateProcess and a shared kernel heap), milestone 3 in README.md.
  std::fprintf(stderr, "rpcsx: creating guest processes is not implemented "
                       "on Windows yet\n");
  errno = ENOSYS;
  return -1;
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
