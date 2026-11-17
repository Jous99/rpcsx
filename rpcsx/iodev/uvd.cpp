#include "orbis/IoDevice.hpp"
#include "orbis/KernelAllocator.hpp"
#include "orbis/file.hpp"
#include "orbis/utils/Logs.hpp"
#include <cstring>
#include <mutex>
#include <set>

// /dev/uvd: the GPU's video decode block, used by SceVdecProxy.
//
// SceVdecProxy is a resident daemon. If it dies, SceSysCore reports "Daemon
// process is missing" and shuts the system down. Its init checks that request
// 0x4004830b returns firmware version 0x20000 and exits otherwise, so answer
// that; other requests succeed with zeroed output. Codes are logged once.

struct UVDFile : orbis::File {};

static orbis::ErrorCode uvd_ioctl(orbis::File *file, std::uint64_t request,
                                  void *argp, orbis::Thread *thread) {
  {
    static std::mutex seenMutex;
    static std::set<std::uint64_t> seen;
    std::lock_guard lock(seenMutex);
    if (seen.insert(request).second) {
      ORBIS_LOG_ERROR("uvd ioctl first use", request);
    }
  }

  constexpr std::uint64_t kIocOut = 0x40000000;
  auto length = static_cast<std::size_t>((request >> 16) & 0x1fff);

  switch (request) {
  case 0x4004830b: // firmware/interface version
    *static_cast<std::uint32_t *>(argp) = 0x20000;
    return {};

  case 0x4008830c:
    // Base address for "Heap memory for vdecproxy": the proxy maps its 8 MiB
    // direct-memory heap with this address as a hint and exits unless the
    // mapping lands exactly there, so return a free, GPU-reachable address.
    // UNTESTED: chosen to avoid the 0x80000000 dmem default and 0x2'0000'0000
    // heaps seen in the logs.
    *static_cast<std::uint64_t *>(argp) = 0x3'0000'0000;
    return {};
  }

  if ((request & kIocOut) != 0 && argp != nullptr && length != 0) {
    std::memset(argp, 0, length);
  }
  return {};
}

static const orbis::FileOps fileOps = {
    .ioctl = uvd_ioctl,
};

struct UVDDevice : orbis::IoDevice {
  orbis::ErrorCode open(rx::Ref<orbis::File> *file, const char *path,
                        std::uint32_t flags, std::uint32_t mode,
                        orbis::Thread *thread) override {
    auto newFile = orbis::knew<UVDFile>();
    newFile->ops = &fileOps;
    newFile->device = this;

    *file = newFile;
    return {};
  }
};

orbis::IoDevice *createUVDCharacterDevice() { return orbis::knew<UVDDevice>(); }
