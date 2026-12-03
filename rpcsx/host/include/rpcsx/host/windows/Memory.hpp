#pragma once

// Windows implementation of rpcsx/host/Memory.hpp. Include that header instead.

#include "rpcsx/host/windows/Windows.hpp"
#include "rx/mem.hpp"
#include <cstdio>
#include <cstring>

namespace rpcsx::host {
namespace detail {
// Name shared by the host processes of one emulator session: the id of the
// first process, passed to the others through the environment.
inline const char *sessionId() {
  static char id[32] = {};
  if (id[0] == 0) {
    if (GetEnvironmentVariableA("RPCSX_SESSION", id, sizeof(id)) == 0 ||
        id[0] == 0) {
      std::snprintf(id, sizeof(id), "%lu",
                    static_cast<unsigned long>(GetCurrentProcessId()));
      SetEnvironmentVariableA("RPCSX_SESSION", id);
    }
  }
  return id;
}

// The range mapped by mapSharedFixed(). Its pages are committed on first
// access (see commitSharedOnDemand), so the section only uses what the
// kernel heap does.
inline void *sharedBegin = nullptr;
inline std::size_t sharedSize = 0;
inline HANDLE sharedSection = nullptr;
} // namespace detail

// The memory is a view of a named paging-file section, so every host process
// of the session that maps the same address sees the same memory. The first
// one creates it.
inline bool mapSharedFixed(void *address, std::size_t size) {
  char name[96];
  std::snprintf(name, sizeof(name), "Local\\rpcsx-%s-shared-%llx",
                detail::sessionId(),
                static_cast<unsigned long long>(
                    reinterpret_cast<std::uintptr_t>(address)));

  HANDLE section = CreateFileMappingA(
      INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE,
      static_cast<DWORD>(static_cast<std::uint64_t>(size) >> 32),
      static_cast<DWORD>(size), name);
  if (section == nullptr) {
    return false;
  }
  void *view = MapViewOfFileEx(section, FILE_MAP_ALL_ACCESS, 0, 0, size,
                               address);
  if (view != address) {
    if (view != nullptr) {
      UnmapViewOfFile(view);
    }
    CloseHandle(section);
    return false;
  }

  // The handle stays open: a view keeps the section alive, but its name goes
  // away with the last handle, and the other processes open it by name.
  detail::sharedSection = section;

  detail::sharedBegin = address;
  detail::sharedSize = size;
  return true;
}

// Called by the exception handler for an access violation at `address`:
// commits the pages of mapSharedFixed() memory there. Returns false for other
// addresses.
inline bool commitSharedOnDemand(std::uintptr_t address) {
  auto begin = reinterpret_cast<std::uintptr_t>(detail::sharedBegin);
  if (address < begin || address >= begin + detail::sharedSize) {
    return false;
  }

  constexpr std::uintptr_t kChunk = 64 * 1024;
  auto chunk = address & ~(kChunk - 1);
  return VirtualAlloc(reinterpret_cast<void *>(chunk), kChunk, MEM_COMMIT,
                      PAGE_READWRITE) != nullptr;
}

inline bool protectNone(void *address, std::size_t size) {
  DWORD oldProtection;
  return VirtualProtect(address, size, PAGE_NOACCESS, &oldProtection) !=
         FALSE;
}

inline bool unmapShared(void *address, std::size_t) {
  if (address == detail::sharedBegin) {
    detail::sharedBegin = nullptr;
    detail::sharedSize = 0;
    CloseHandle(detail::sharedSection);
    detail::sharedSection = nullptr;
  }
  return UnmapViewOfFile(address) != FALSE;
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
