// /dev/ajm for builds without FFmpeg.
//
// The real device (ajm.cpp) decodes audio with FFmpeg and LibAtrac9. FFmpeg is
// built with its own shell configure script, so Windows builds leave it out for
// now and the guest sees an audio decoder that cannot be opened.

#include "io-device.hpp"
#include "orbis/IoDevice.hpp"
#include "orbis/KernelAllocator.hpp"
#include "orbis/file.hpp"
#include "orbis/utils/Logs.hpp"

namespace {
struct AjmUnavailableDevice : orbis::IoDevice {
  orbis::ErrorCode open(rx::Ref<orbis::File> *file, const char *path,
                        std::uint32_t flags, std::uint32_t mode,
                        orbis::Thread *thread) override {
    ORBIS_LOG_ERROR("ajm: this build has no FFmpeg, audio decoding is "
                    "unavailable",
                    path);
    return orbis::ErrorCode::NODEV;
  }
};
} // namespace

orbis::IoDevice *createAjmCharacterDevice() {
  return orbis::knew<AjmUnavailableDevice>();
}
