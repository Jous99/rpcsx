#pragma once

#include <cstddef>

namespace rx::mem {
extern const std::size_t pageSize;

// Protection bits accepted by map() and protect(). They have the same values
// as POSIX PROT_*, so callers may pass either.
inline constexpr int kProtNone = 0;
inline constexpr int kProtRead = 1;
inline constexpr int kProtWrite = 2;
inline constexpr int kProtExec = 4;

// Returned by map() on failure; same value as POSIX MAP_FAILED.
inline void *const kMapFailed = reinterpret_cast<void *>(-1);

void *map(void *address, std::size_t size, int prot, int flags, int fd = -1,
          std::ptrdiff_t offset = 0);
void *reserve(std::size_t size);
bool reserve(void *address, std::size_t size);
bool protect(void *address, std::size_t size, int prot);
bool unmap(void *address, std::size_t size);
void printStats();
} // namespace rx::mem
