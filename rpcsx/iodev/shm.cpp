#include "io-device.hpp"
#include "orbis/IoDevice.hpp"
#include "orbis/KernelAllocator.hpp"
#include "orbis/error/ErrorCode.hpp"
#include "orbis/file.hpp"
#include "orbis/thread/Thread.hpp"
#include "orbis/utils/Logs.hpp"
#include "rx/watchdog.hpp"
#include "rpcsx/host/File.hpp"
#include <filesystem>

struct ShmDevice : orbis::IoDevice {
  orbis::ErrorCode open(rx::Ref<orbis::File> *file, const char *path,
                        std::uint32_t flags, std::uint32_t mode,
                        orbis::Thread *thread) override;
  orbis::ErrorCode unlink(const char *path, bool recursive,
                          orbis::Thread *thread) override;
};

orbis::ErrorCode ShmDevice::open(rx::Ref<orbis::File> *file, const char *path,
                                 std::uint32_t flags, std::uint32_t mode,
                                 orbis::Thread *thread) {
  ORBIS_LOG_WARNING("shm_open", path, flags, mode);
  auto hostPath = rx::getShmGuestPath(path);
  unsigned realFlags = rpcsx::host::kOpenReadWrite; // TODO

  if (flags & orbis::kOpenFlagCreat) {
    realFlags |= rpcsx::host::kOpenCreate;
  }

  std::filesystem::create_directories(hostPath.parent_path());

  int fd = rpcsx::host::openFile(hostPath.string().c_str(), realFlags);
  if (fd < 0) {
    return convertErrno();
  }

  auto hostFile = createHostFile(fd, this, true);
  *file = hostFile;
  return {};
}

orbis::ErrorCode ShmDevice::unlink(const char *path, bool recursive,
                                   orbis::Thread *thread) {
  ORBIS_LOG_WARNING("shm_unlink", path);
  auto hostPath = rx::getShmGuestPath(path);

  std::error_code ec;

  if (recursive) {
    std::filesystem::remove_all(hostPath, ec);
  } else {
    std::filesystem::remove(hostPath, ec);
  }

  return convertErrorCode(ec);
}

orbis::IoDevice *createShmDevice() { return orbis::knew<ShmDevice>(); }
