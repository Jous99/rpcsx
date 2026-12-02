#pragma once

// Host file descriptors backing guest files and devices.

namespace rpcsx::host {
// Whether a read or a write on `hostFd` would complete without blocking.
inline bool isReadReady(int hostFd);
inline bool isWriteReady(int hostFd);
} // namespace rpcsx::host

#if defined(__linux__)
#include "rpcsx/host/linux/File.hpp"
#elif defined(_WIN32)
#include "rpcsx/host/windows/File.hpp"
#else
#error "rpcsx: host files are not implemented for this host OS"
#endif
