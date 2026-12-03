#pragma once

// Windows implementation of rpcsx/host/Memory.hpp. Include that header instead.

#include "rpcsx/host/windows/Windows.hpp"
#include <cstdio>
#include <cstring>

namespace rpcsx::host {
// TODO(windows-port): this memory is private to the process. Sharing it with
// the other guest processes needs a named section object mapped at the same
// address in each of them (MapViewOfFile3).
inline bool mapSharedFixed(void *address, std::size_t size) {
  return VirtualAlloc(address, size, MEM_RESERVE | MEM_COMMIT,
                      PAGE_READWRITE) == address;
}

inline bool protectNone(void *address, std::size_t size) {
  DWORD oldProtection;
  return VirtualProtect(address, size, PAGE_NOACCESS, &oldProtection) !=
         FALSE;
}

inline bool unmapShared(void *address, std::size_t) {
  return VirtualFree(address, 0, MEM_RELEASE) != FALSE;
}

// TODO(windows-port): this only works inside a range reserved with
// VirtualAlloc; replacing part of a file view needs placeholders.
inline bool mapAnonymousFixed(void *address, std::size_t size, int prot) {
  DWORD protection = PAGE_NOACCESS;
  if (prot & 4) {
    protection = (prot & 2) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
  } else if (prot & 2) {
    protection = PAGE_READWRITE;
  } else if (prot & 1) {
    protection = PAGE_READONLY;
  }

  // Pages that were already committed keep their contents: clear them while
  // writable, then apply the requested protection.
  if (VirtualAlloc(address, size, MEM_COMMIT, PAGE_READWRITE) != address) {
    return false;
  }

  std::memset(address, 0, size);

  DWORD oldProtection;
  return VirtualProtect(address, size, protection, &oldProtection) != FALSE;
}

inline void printMemoryMap() {
  MEMORY_BASIC_INFORMATION info{};
  auto address = static_cast<char *>(nullptr);

  while (VirtualQuery(address, &info, sizeof(info)) != 0) {
    if (info.State != MEM_FREE) {
      std::fprintf(stderr, "%p-%p %s prot=%#lx\n", info.BaseAddress,
                   static_cast<char *>(info.BaseAddress) + info.RegionSize,
                   info.State == MEM_COMMIT ? "commit" : "reserve",
                   static_cast<unsigned long>(info.Protect));
    }

    address = static_cast<char *>(info.BaseAddress) + info.RegionSize;
  }
}
} // namespace rpcsx::host
