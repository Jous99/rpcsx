#include "orbis/IoDevice.hpp"
#include "orbis/KernelAllocator.hpp"
#include "orbis/file.hpp"
#include "orbis/thread/Thread.hpp"
#include "orbis/utils/Logs.hpp"
#include <thread>

struct XptFile : orbis::File {};

static orbis::ErrorCode xpt_ioctl(orbis::File *file, std::uint64_t request,
                                  void *argp, orbis::Thread *thread) {

  // CAMGETPASSTHRU (_IOWR(CAM_VERSION, 3, union ccb)): look up the pass(4)
  // device of a peripheral. There are no CAM peripherals (no USB drives), so
  // answer like FreeBSD's xptioctl() does for an unknown one: ENOENT.
  // Returning success with the ccb untouched let ShellCore's auto mounter
  // read garbage, and ShellUI died after the initial setup with a stack
  // overflow in checkExternalHdd.
  if (request == 0xc4a81603) {
    return orbis::ErrorCode::NOENT;
  }

  ORBIS_LOG_FATAL("Unhandled xpt ioctl", request);
  if (request == 0xc4a81602) {
    thread->where();
    std::this_thread::sleep_for(std::chrono::hours(120));
  }
  return {};
}

static const orbis::FileOps fileOps = {
    .ioctl = xpt_ioctl,
};

struct XptDevice : orbis::IoDevice {
  orbis::ErrorCode open(rx::Ref<orbis::File> *file, const char *path,
                        std::uint32_t flags, std::uint32_t mode,
                        orbis::Thread *thread) override {
    auto newFile = orbis::knew<XptFile>();
    newFile->ops = &fileOps;
    newFile->device = this;

    *file = newFile;
    return {};
  }
};

orbis::IoDevice *createXptCharacterDevice() { return orbis::knew<XptDevice>(); }
