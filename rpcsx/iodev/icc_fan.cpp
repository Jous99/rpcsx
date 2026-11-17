#include "orbis/IoDevice.hpp"
#include "orbis/KernelAllocator.hpp"
#include "orbis/file.hpp"
#include "orbis/thread/Thread.hpp"
#include "orbis/utils/Logs.hpp"
#include <cstring>
#include <mutex>
#include <set>

// /dev/icc_fan: fan control/status through the ICC (Aeolia) controller.
//
// SceShellCore reads the current fan duty (sceKernelGetCurrentFanDuty). When
// the device was missing that call failed, ShellCore assumed a broken fan,
// showed the "temperature" warning and started the shutdown sequence, which
// left the screen black. Report a healthy fan for every read request.
//
// The exact request codes are not known yet, so requests are decoded from the
// FreeBSD ioctl encoding (direction + length) and logged on first use.

namespace {
constexpr std::uint8_t kFanDutyPercent = 50;

struct IccFanDevice : orbis::IoDevice {
  orbis::ErrorCode open(rx::Ref<orbis::File> *file, const char *path,
                        std::uint32_t flags, std::uint32_t mode,
                        orbis::Thread *thread) override;
};

orbis::ErrorCode icc_fan_ioctl(orbis::File *file, std::uint64_t request,
                               void *argp, orbis::Thread *thread) {
  constexpr std::uint64_t kIocOut = 0x40000000;
  auto length = static_cast<std::size_t>((request >> 16) & 0x1fff);

  {
    static std::mutex seenMutex;
    static std::set<std::uint64_t> seen;
    std::lock_guard lock(seenMutex);
    if (seen.insert(request).second) {
      ORBIS_LOG_WARNING("icc_fan ioctl first use", request, length);
    }
  }

  if ((request & kIocOut) != 0 && argp != nullptr && length != 0) {
    std::memset(argp, 0, length);
    if (length >= sizeof(std::uint32_t)) {
      std::uint32_t duty = kFanDutyPercent;
      std::memcpy(argp, &duty, sizeof(duty));
    } else {
      *static_cast<std::uint8_t *>(argp) = kFanDutyPercent;
    }
  }

  return {};
}

orbis::ErrorCode icc_fan_stat(orbis::File *file, orbis::Stat *sb,
                              orbis::Thread *thread) {
  return {};
}

const orbis::FileOps fileOps = {
    .ioctl = icc_fan_ioctl,
    .stat = icc_fan_stat,
};

orbis::ErrorCode IccFanDevice::open(rx::Ref<orbis::File> *file,
                                    const char *path, std::uint32_t flags,
                                    std::uint32_t mode, orbis::Thread *thread) {
  auto newFile = orbis::knew<orbis::File>();
  newFile->ops = &fileOps;
  newFile->device = this;

  *file = newFile;
  return {};
}
} // namespace

orbis::IoDevice *createIccFanCharacterDevice() {
  return orbis::knew<IccFanDevice>();
}
