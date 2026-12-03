#pragma once

// Host memory shared between the host processes that emulate guest
// processes (the Orbis kernel heap, guest memory).

#include <cstddef>

namespace rpcsx::host {
// Maps read/write memory at exactly `address`, shared with the host processes
// created from this one. Returns false if the range is not available.
inline bool mapSharedFixed(void *address, std::size_t size);

// Makes a page range inaccessible (guard pages); it stays reserved.
inline bool protectNone(void *address, std::size_t size);

// Releases a range mapped with mapSharedFixed().
inline bool unmapShared(void *address, std::size_t size);

// Replaces a range with private zeroed memory with rx::mem::kProt* protection.
inline bool mapAnonymousFixed(void *address, std::size_t size, int prot);

// Prints the host memory map of this process to stderr.
inline void printMemoryMap();
} // namespace rpcsx::host

#if defined(__linux__)
#include "rpcsx/host/linux/Memory.hpp"
#elif defined(_WIN32)
#include "rpcsx/host/windows/Memory.hpp"
#else
#error "rpcsx: host memory is not implemented for this host OS"
#endif
