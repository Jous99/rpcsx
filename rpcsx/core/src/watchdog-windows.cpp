// Windows version of rx/watchdog.hpp.
//
// On Linux the watchdog is the first host process: it forks the guest init
// process and the GPU process and supervises them (watchdog.cpp). Windows has
// no fork(), so for now everything runs in one host process and the GPU
// process is not started.
// TODO(windows-port): start the GPU and guest processes with CreateProcess
// (milestone 3 of the Windows port, see README.md).

#include "rx/watchdog.hpp"
#include "rx/format.hpp"
#include "rx/print.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <process.h>

static char g_shmPath[512];

const char *rx::getShmPath() { return g_shmPath; }
std::filesystem::path rx::getShmGuestPath(std::string_view path) {
  return rx::format("{}/guest/{}", getShmPath(), path);
}

void rx::createGpuDevice() {
  rx::println(stderr, "rpcsx: the GPU process is not implemented on Windows "
                      "yet (see the Windows port roadmap in README.md)");
}

void rx::shutdown() {
  std::error_code ec;
  std::filesystem::remove_all(g_shmPath, ec);
  std::_Exit(0);
}

void rx::attachProcess(int) {}

void rx::startWatchdog() {
  std::error_code ec;
  auto shmPath = std::filesystem::temp_directory_path(ec) / "rpcsx" /
                 std::to_string(_getpid());
  std::format_to_n(g_shmPath, sizeof(g_shmPath) - 1, "{}",
                   shmPath.generic_string());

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
