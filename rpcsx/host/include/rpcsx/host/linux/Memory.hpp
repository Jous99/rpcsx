#pragma once

// Linux implementation of rpcsx/host/Memory.hpp. Include that header instead.

#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>

namespace rpcsx::host {
// MAP_SHARED memory is inherited by fork(), so every guest process sees the
// same pages at the same address.
inline bool mapSharedFixed(void *address, std::size_t size) {
  return ::mmap(address, size, PROT_READ | PROT_WRITE,
                MAP_SHARED | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != MAP_FAILED;
}

inline bool protectNone(void *address, std::size_t size) {
  return ::mmap(address, size, PROT_NONE,
                MAP_FIXED | MAP_ANONYMOUS | MAP_SHARED, -1, 0) != MAP_FAILED;
}

inline bool unmapShared(void *address, std::size_t size) {
  return ::munmap(address, size) == 0;
}

inline bool mapAnonymousFixed(void *address, std::size_t size, int prot) {
  return ::mmap(address, size, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED,
                -1, 0) != MAP_FAILED;
}

inline void printMemoryMap() {
  FILE *maps = std::fopen("/proc/self/maps", "r");
  if (maps == nullptr) {
    return;
  }

  char *line = nullptr;
  std::size_t size = 0;
  while (getline(&line, &size, maps) > 0) {
    std::fputs(line, stderr);
  }

  std::free(line);
  std::fclose(maps);
}
} // namespace rpcsx::host
