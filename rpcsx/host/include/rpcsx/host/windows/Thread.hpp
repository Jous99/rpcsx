#pragma once

// Windows implementation of rpcsx/host/Thread.hpp. Include that header instead.

#include "rpcsx/host/windows/Windows.hpp"
#include <algorithm>
#include <cerrno>
#include <mutex>
#include <string>
#include <vector>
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

// Ends a host process at once, as SIGKILL does.
inline bool terminateProcess(std::int64_t hostPid) {
  HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE,
                               static_cast<DWORD>(hostPid));
  if (process == nullptr) {
    return false;
  }
  bool result = TerminateProcess(process, 9) != 0;
  CloseHandle(process);
  return result;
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
  // (CreateProcess and a shared kernel heap), see docs/en/architecture.md.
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

namespace detail {
struct ChildProcess {
  std::int64_t pid;
  HANDLE handle;
};

inline std::mutex childProcessesMutex;
inline std::vector<ChildProcess> childProcesses;

inline std::wstring quoteArgument(const std::wstring &arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) {
    return arg;
  }

  // CommandLineToArgvW rules: backslashes are literal unless they precede a
  // quote.
  std::wstring result = L"\"";
  std::size_t backslashes = 0;
  for (auto c : arg) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    if (c == L'"') {
      backslashes = backslashes * 2 + 1;
    }
    result.append(backslashes, L'\\');
    backslashes = 0;
    result.push_back(c);
  }
  result.append(backslashes * 2, L'\\');
  result.push_back(L'"');
  return result;
}
} // namespace detail

// Starts another instance of this executable with `args`. It shares the
// environment, so it joins the same session (see mapSharedFixed). Returns its
// host pid, or a negative errno value. waitProcess() reports its exit.
inline std::int64_t spawnSelf(const std::vector<std::string> &args) {
  wchar_t path[MAX_PATH];
  if (GetModuleFileNameW(nullptr, path, MAX_PATH) == 0) {
    return -ENOENT;
  }

  std::wstring commandLine = detail::quoteArgument(path);
  for (auto &arg : args) {
    int length = MultiByteToWideChar(CP_UTF8, 0, arg.data(),
                                     static_cast<int>(arg.size()), nullptr, 0);
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, arg.data(), static_cast<int>(arg.size()),
                        wide.data(), length);
    commandLine += L' ';
    commandLine += detail::quoteArgument(wide);
  }

  STARTUPINFOW startupInfo{};
  startupInfo.cb = sizeof(startupInfo);
  PROCESS_INFORMATION info{};
  if (!CreateProcessW(path, commandLine.data(), nullptr, nullptr, FALSE, 0,
                      nullptr, nullptr, &startupInfo, &info)) {
    return -EAGAIN;
  }

  CloseHandle(info.hThread);
  std::lock_guard lock(detail::childProcessesMutex);
  detail::childProcesses.push_back({info.dwProcessId, info.hProcess});
  return info.dwProcessId;
}

// Only the host processes started with spawnSelf() are children.
inline std::int64_t waitProcess(std::int64_t hostPid, int options,
                                int &status) {
  constexpr int kWaitNoHang = 1; // WNOHANG

  std::vector<HANDLE> handles;
  std::vector<std::int64_t> pids;
  {
    std::lock_guard lock(detail::childProcessesMutex);
    for (auto &child : detail::childProcesses) {
      if (hostPid <= 0 || child.pid == hostPid) {
        handles.push_back(child.handle);
        pids.push_back(child.pid);
      }
    }
  }

  if (handles.empty()) {
    return -ECHILD;
  }

  // TODO(windows-port): more than MAXIMUM_WAIT_OBJECTS children.
  auto count = static_cast<DWORD>(
      std::min<std::size_t>(handles.size(), MAXIMUM_WAIT_OBJECTS));
  DWORD result = WaitForMultipleObjects(
      count, handles.data(), FALSE, options & kWaitNoHang ? 0 : INFINITE);

  if (result == WAIT_TIMEOUT) {
    return 0;
  }
  if (result >= WAIT_OBJECT_0 + count) {
    return -EINVAL;
  }

  auto index = result - WAIT_OBJECT_0;
  DWORD exitCode = 0;
  GetExitCodeProcess(handles[index], &exitCode);
  // As if it called exit(): the exit status in bits 8-15.
  status = static_cast<int>((exitCode & 0xff) << 8);

  {
    std::lock_guard lock(detail::childProcessesMutex);
    std::erase_if(detail::childProcesses, [&](const detail::ChildProcess &c) {
      return c.handle == handles[index];
    });
  }
  CloseHandle(handles[index]);
  return pids[index];
}
} // namespace rpcsx::host
