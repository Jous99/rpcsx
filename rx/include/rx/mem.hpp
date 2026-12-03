#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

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

#ifdef _WIN32
// Maps `size` bytes of the section object `section` (a HANDLE) at `offset` to
// `address`, replacing what was mapped there like mmap(MAP_FIXED). The range
// must lie inside one reserved with reserve(address, size). With
// `commitOnMap`, the pages of a SEC_RESERVE section are committed. The
// handle may be closed afterwards.
bool mapSection(void *address, std::size_t size, int prot, void *section,
                std::uint64_t offset, bool commitOnMap);

// Reserves, like reserve(address, size), every part of the range that is
// still free, and returns the parts the process already uses (system pages,
// heaps, thread stacks), which the caller has to keep out of.
std::vector<std::pair<std::uintptr_t, std::uintptr_t>>
reserveAvailable(void *address, std::size_t size);

// Reserves the free parts of the range as placeholders without using the C
// runtime, so it can run from the entry point before anything else allocates
// there. reserveAvailable() takes these reservations over later.
void reserveEarly(void *address, std::size_t size);
#endif
} // namespace rx::mem
