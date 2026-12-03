#pragma once

// Windows implementation of rpcsx/host/Memory.hpp. Include that header instead.

#include "rpcsx/host/windows/Windows.hpp"
#include "rx/mem.hpp"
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

// Inside ranges reserved with rx::mem::reserve the new memory is a view of
// its own section, so it can later be replaced in parts like any mapping.
inline bool mapAnonymousFixed(void *address, std::size_t size, int prot) {
  return rx::mem::map(address, size, prot, 0) != rx::mem::kMapFailed;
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
