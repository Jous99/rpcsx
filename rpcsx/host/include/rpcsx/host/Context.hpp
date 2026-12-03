#pragma once

// CPU context of a guest thread, as saved by the host OS.
//
// orbis::Thread::context is an opaque pointer to the host's native context
// (ucontext_t on Linux, CONTEXT on Windows). Code outside rpcsx/host reads and
// writes guest registers through this header and never touches the native
// structure, so that each host OS can provide its own implementation.

#include "orbis/thread/RegisterId.hpp"
#include <cstdint>

#if defined(__linux__)
#include "rpcsx/host/linux/Context.hpp"
#elif defined(_WIN32)
#include "rpcsx/host/windows/Context.hpp"
#else
#error "rpcsx: the guest thread context is not implemented for this host OS"
#endif

namespace rpcsx::host {
inline NativeContext *nativeContext(void *context) {
  return static_cast<NativeContext *>(context);
}

inline std::uint64_t readRegister(void *context, orbis::RegisterId id) {
  return detail::readNativeRegister(*nativeContext(context), id);
}

inline void writeRegister(void *context, orbis::RegisterId id,
                          std::uint64_t value) {
  detail::writeNativeRegister(*nativeContext(context), id, value);
}
} // namespace rpcsx::host
