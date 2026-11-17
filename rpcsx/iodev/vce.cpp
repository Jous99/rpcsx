#include "orbis/IoDevice.hpp"
#include "orbis/KernelAllocator.hpp"
#include "orbis/file.hpp"
#include "orbis/thread/Thread.hpp"
#include "orbis/utils/Logs.hpp"
#include <cstddef>
#include <cstring>

struct VCEFile : orbis::File {};

static orbis::ErrorCode vce_ioctl(orbis::File *file, std::uint64_t request,
                                  void *argp, orbis::Thread *thread) {

  switch (request) {
  case 0xc0048406:
    *reinterpret_cast<std::uint32_t *>(argp) = 0x700;
    return {};

  case 0x80488401: {
    auto unkAddress = *reinterpret_cast<std::uint64_t *>(argp);
    ORBIS_LOG_ERROR(__FUNCTION__, request, unkAddress);
    return {};
  }

  case 0xc0188402: {
    // Open/create an encoder session. SceVencProxy initializes the u32 at
    // offset 0x10 to -1 and stores it as its session handle on success, so
    // a valid handle has to be returned there.
    auto handle = reinterpret_cast<std::byte *>(argp) + 0x10;
    std::uint32_t sessionId = 1;
    std::memcpy(handle, &sessionId, sizeof(sessionId));
    return {};
  }

  case 0xc0608407: // encoder status/query: success with the input unchanged
    return {};
  }

  ORBIS_LOG_FATAL("Unhandled vce ioctl", request);
  thread->where();
  return {};
}

static const orbis::FileOps fileOps = {
    .ioctl = vce_ioctl,
};

struct VCEDevice : orbis::IoDevice {
  orbis::ErrorCode open(rx::Ref<orbis::File> *file, const char *path,
                        std::uint32_t flags, std::uint32_t mode,
                        orbis::Thread *thread) override {
    auto newFile = orbis::knew<VCEFile>();
    newFile->ops = &fileOps;
    newFile->device = this;

    *file = newFile;
    return {};
  }
};

orbis::IoDevice *createVCECharacterDevice() { return orbis::knew<VCEDevice>(); }
