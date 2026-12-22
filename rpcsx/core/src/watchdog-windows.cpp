// Windows version of rx/watchdog.hpp.
//
// On Linux the watchdog is the first host process: it forks the guest init
// process and the GPU process and supervises them (watchdog.cpp). Here the
// first host process runs the init process itself, guest processes are
// started by rpcsx::forkHostProcess, and the GPU process is `rpcsx.exe --gpu`
// (see main.cpp).
// TODO(windows-port): stop the other host processes of the session when the
// emulator shuts down.

#include "rx/watchdog.hpp"
#include "rx/format.hpp"
#include "rx/print.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

static char g_shmPath[512];

// The id shared by the host processes of one emulator session: the process
// id of the first one, which they inherit through the environment
// (rpcsx::host::detail::sessionId() does the same).
static std::string sessionId() {
  char id[32] = {};
  if (GetEnvironmentVariableA("RPCSX_SESSION", id, sizeof(id)) == 0 ||
      id[0] == 0) {
    std::snprintf(id, sizeof(id), "%lu",
                  static_cast<unsigned long>(GetCurrentProcessId()));
    SetEnvironmentVariableA("RPCSX_SESSION", id);
  }
  return id;
}

// Every host process of the session uses the same directory, so the paths
// of shared memory objects (which name them, see rpcsx/host/File.hpp) agree.
const char *rx::getShmPath() {
  if (g_shmPath[0] == 0) {
    std::error_code ec;
    auto shmPath = std::filesystem::temp_directory_path(ec) / "rpcsx" /
                   sessionId();
    std::format_to_n(g_shmPath, sizeof(g_shmPath) - 1, "{}",
                     shmPath.generic_string());
  }
  return g_shmPath;
}

std::filesystem::path rx::getShmGuestPath(std::string_view path) {
  return rx::format("{}/guest/{}", getShmPath(), path);
}

void rx::createGpuDevice() {
  // One GPU process per session, whichever process asks first.
  auto eventName = "Local\\rpcsx-" + sessionId() + "-gpu";
  HANDLE started = CreateEventA(nullptr, TRUE, FALSE, eventName.c_str());
  if (started == nullptr || GetLastError() == ERROR_ALREADY_EXISTS) {
    if (started != nullptr) {
      CloseHandle(started);
    }
    return;
  }
  // The handle stays open for the life of this process, keeping the name.

  wchar_t path[MAX_PATH];
  if (GetModuleFileNameW(nullptr, path, MAX_PATH) == 0) {
    rx::println(stderr, "rpcsx: cannot start the GPU process");
    return;
  }

  std::wstring commandLine = L"\"";
  commandLine += path;
  commandLine += L"\" --gpu";

  STARTUPINFOW startupInfo{};
  startupInfo.cb = sizeof(startupInfo);
  PROCESS_INFORMATION info{};
  if (!CreateProcessW(path, commandLine.data(), nullptr, nullptr, FALSE, 0,
                      nullptr, nullptr, &startupInfo, &info)) {
    rx::println(stderr, "rpcsx: cannot start the GPU process (error {})",
                GetLastError());
    return;
  }

  CloseHandle(info.hThread);
  CloseHandle(info.hProcess);
}

void rx::shutdown() {
  std::error_code ec;
  std::filesystem::remove_all(getShmPath(), ec);
  std::_Exit(0);
}

void rx::attachProcess(int) {}

void rx::startWatchdog() {
  std::error_code ec;
  std::filesystem::path shmPath = getShmPath();

  // A session that was killed leaves its directory behind, and Windows
  // reuses process ids: start from an empty one.
  std::filesystem::remove_all(shmPath, ec);

  if (!std::filesystem::create_directories(shmPath / "guest", ec)) {
    std::fprintf(stderr, "failed to create shared memory directory %s: %s\n",
                 g_shmPath, ec.message().c_str());
    std::exit(-1);
  }

  std::atexit([] {
    std::error_code ec;
    std::filesystem::remove_all(g_shmPath, ec);
  });
}
