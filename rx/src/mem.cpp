#include "mem.hpp"
#include "print.hpp"

#if defined(__linux__)

#include <cstdio>
#include <sys/mman.h>
#include <unistd.h>

extern const std::size_t rx::mem::pageSize = sysconf(_SC_PAGE_SIZE);

void *rx::mem::map(void *address, std::size_t size, int prot, int flags, int fd,
                   std::ptrdiff_t offset) {
  return ::mmap(address, size, prot, flags, fd, offset);
}

void *rx::mem::reserve(std::size_t size) {
  return map(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS);
}

bool rx::mem::reserve(void *address, std::size_t size) {
  return map(address, size, PROT_NONE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED) != MAP_FAILED;
}

bool rx::mem::protect(void *address, std::size_t size, int prot) {
  return ::mprotect(address, size, prot) == 0;
}

bool rx::mem::unmap(void *address, std::size_t size) {
  return ::munmap(address, size) == 0;
}

void rx::mem::printStats() {
  FILE *maps = fopen("/proc/self/maps", "r");

  if (!maps) {
    return;
  }

  char *line = nullptr;
  std::size_t size = 0;
  while (getline(&line, &size, maps) > 0) {
    rx::print("{}", line);
  }

  free(line);
  fclose(maps);
}
#elif defined(_WIN32)

// Windows has no mmap(MAP_FIXED): a view can only be placed over a free range
// or over a placeholder of exactly its size. Ranges reserved with
// reserve(address, size) are therefore made of placeholders, and every
// mapping inside them is a view of a section object, anonymous memory
// included. Replacing part of a view means unmapping it, splitting the
// placeholder left behind and mapping the parts that stay back from the same
// section. The region table below records what each piece is.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#ifndef MEM_RESERVE_PLACEHOLDER
#define MEM_RESERVE_PLACEHOLDER 0x00040000
#endif
#ifndef MEM_REPLACE_PLACEHOLDER
#define MEM_REPLACE_PLACEHOLDER 0x00004000
#endif
#ifndef MEM_PRESERVE_PLACEHOLDER
#define MEM_PRESERVE_PLACEHOLDER 0x00000002
#endif
#ifndef MEM_COALESCE_PLACEHOLDERS
#define MEM_COALESCE_PLACEHOLDERS 0x00000001
#endif

static std::size_t queryPageSize() {
  SYSTEM_INFO info{};
  GetSystemInfo(&info);
  return info.dwPageSize;
}

extern const std::size_t rx::mem::pageSize = queryPageSize();

static DWORD toWindowsProtection(int prot) {
  bool read = (prot & rx::mem::kProtRead) != 0;
  bool write = (prot & rx::mem::kProtWrite) != 0;
  bool exec = (prot & rx::mem::kProtExec) != 0;

  // Windows has no write-only pages: write implies read.
  if (exec) {
    if (write) {
      return PAGE_EXECUTE_READWRITE;
    }
    return read ? PAGE_EXECUTE_READ : PAGE_EXECUTE;
  }

  if (write) {
    return PAGE_READWRITE;
  }

  return read ? PAGE_READONLY : PAGE_NOACCESS;
}

namespace {
// The placeholder functions exist since Windows 10 1803 and are not in
// kernel32.lib, so they are looked up at run time.
struct PlaceholderApi {
  using VirtualAlloc2Fn = PVOID(WINAPI *)(HANDLE, PVOID, SIZE_T, ULONG, ULONG,
                                          void *, ULONG);
  using MapViewOfFile3Fn = PVOID(WINAPI *)(HANDLE, HANDLE, PVOID, ULONG64,
                                           SIZE_T, ULONG, ULONG, void *, ULONG);
  using UnmapViewOfFile2Fn = BOOL(WINAPI *)(HANDLE, PVOID, ULONG);

  VirtualAlloc2Fn virtualAlloc2 = nullptr;
  MapViewOfFile3Fn mapViewOfFile3 = nullptr;
  UnmapViewOfFile2Fn unmapViewOfFile2 = nullptr;

  PlaceholderApi() {
    auto module = GetModuleHandleW(L"kernelbase.dll");
    if (module == nullptr) {
      return;
    }

    virtualAlloc2 = reinterpret_cast<VirtualAlloc2Fn>(
        reinterpret_cast<void *>(GetProcAddress(module, "VirtualAlloc2")));
    mapViewOfFile3 = reinterpret_cast<MapViewOfFile3Fn>(
        reinterpret_cast<void *>(GetProcAddress(module, "MapViewOfFile3")));
    unmapViewOfFile2 = reinterpret_cast<UnmapViewOfFile2Fn>(
        reinterpret_cast<void *>(GetProcAddress(module, "UnmapViewOfFile2")));
  }

  bool available() const {
    return virtualAlloc2 != nullptr && mapViewOfFile3 != nullptr &&
           unmapViewOfFile2 != nullptr;
  }
};

const PlaceholderApi &placeholderApi() {
  static const PlaceholderApi api;
  return api;
}

struct Section {
  HANDLE handle;
  // Pages of SEC_RESERVE sections are committed when they are mapped.
  bool commitOnMap;
  // Access of the views, from the protection the section allows.
  DWORD viewProtection = 0;

  Section(HANDLE handle, bool commitOnMap)
      : handle(handle), commitOnMap(commitOnMap) {}
  Section(const Section &) = delete;
  ~Section() { CloseHandle(handle); }
};

// A piece of a managed range: a view of `section` starting at `offset`, or a
// placeholder when `section` is null.
struct Region {
  std::uintptr_t end;
  std::shared_ptr<Section> section;
  std::uint64_t offset = 0;
};

struct ProtectionRun {
  std::uintptr_t begin;
  std::uintptr_t end;
  DWORD protection;
};

// Reservations made by reserveEarly(), before the C runtime and so before
// the containers below can be used.
struct EarlyRange {
  std::uintptr_t begin;
  std::uintptr_t end;
};
constinit EarlyRange gEarlyRanges[256]{};
constinit std::size_t gEarlyRangeCount = 0;
constinit std::size_t gEarlyRangesAdopted = 0;

std::mutex gMutex;
std::vector<std::pair<std::uintptr_t, std::uintptr_t>> gManagedRanges;
std::map<std::uintptr_t, Region> gRegions;

[[noreturn]] void fatal(const char *what) {
  std::fprintf(stderr, "rx::mem: %s failed (error %lu)\n", what,
               GetLastError());
  std::abort();
}

bool isManaged(std::uintptr_t begin, std::uintptr_t end) {
  for (auto [rangeBegin, rangeEnd] : gManagedRanges) {
    if (begin >= rangeBegin && end <= rangeEnd) {
      return true;
    }
  }
  return false;
}

bool overlapsManaged(std::uintptr_t begin, std::uintptr_t end) {
  for (auto [rangeBegin, rangeEnd] : gManagedRanges) {
    if (begin < rangeEnd && end > rangeBegin) {
      return true;
    }
  }
  return false;
}

std::vector<ProtectionRun> queryProtections(std::uintptr_t begin,
                                            std::uintptr_t end) {
  std::vector<ProtectionRun> runs;
  for (auto address = begin; address < end;) {
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<void *>(address), &info,
                     sizeof(info)) == 0) {
      break;
    }

    auto runEnd = std::min(
        end, reinterpret_cast<std::uintptr_t>(info.BaseAddress) +
                 info.RegionSize);
    if (info.State == MEM_COMMIT) {
      runs.push_back({address, runEnd, info.Protect});
    }
    address = runEnd;
  }
  return runs;
}

void restoreProtections(const std::vector<ProtectionRun> &runs,
                        std::uintptr_t splitAddress) {
  // A run may now span two views, and VirtualProtect cannot.
  auto apply = [](std::uintptr_t begin, std::uintptr_t end, DWORD protection) {
    if (begin < end) {
      DWORD old;
      VirtualProtect(reinterpret_cast<void *>(begin), end - begin, protection,
                     &old);
    }
  };

  for (auto &run : runs) {
    apply(run.begin, std::min(run.end, splitAddress), run.protection);
    apply(std::max(run.begin, splitAddress), run.end, run.protection);
  }
}

// Maps `region` over the placeholder [begin, end), which must match it exactly.
bool mapView(std::uintptr_t begin, std::uintptr_t end, const Region &region) {
  auto &section = *region.section;
  auto &api = placeholderApi();
  auto address = reinterpret_cast<void *>(begin);
  auto size = end - begin;

  auto tryMap = [&](DWORD protection) {
    return api.mapViewOfFile3(section.handle, GetCurrentProcess(), address,
                              region.offset, size, MEM_REPLACE_PLACEHOLDER,
                              protection, nullptr, 0) != nullptr;
  };

  if (section.viewProtection != 0) {
    if (!tryMap(section.viewProtection)) {
      return false;
    }
  } else {
    // Sections of read-only or non-executable files refuse wider views.
    bool mapped = false;
    for (DWORD protection :
         {PAGE_EXECUTE_READWRITE, PAGE_READWRITE, PAGE_READONLY}) {
      if (tryMap(protection)) {
        section.viewProtection = protection;
        mapped = true;
        break;
      }
    }
    if (!mapped) {
      return false;
    }
  }

  if (section.commitOnMap &&
      VirtualAlloc(address, size, MEM_COMMIT, section.viewProtection) ==
          nullptr) {
    api.unmapViewOfFile2(GetCurrentProcess(), address,
                         MEM_PRESERVE_PLACEHOLDER);
    return false;
  }

  return true;
}

// Makes `address` a boundary between two regions.
bool splitAt(std::uintptr_t address) {
  auto it = gRegions.upper_bound(address);
  if (it == gRegions.begin()) {
    return true;
  }
  --it;

  auto begin = it->first;
  auto end = it->second.end;
  if (address <= begin || address >= end) {
    return true;
  }

  if (it->second.section == nullptr) {
    if (!VirtualFree(reinterpret_cast<void *>(begin), address - begin,
                     MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) {
      return false;
    }
    it->second.end = address;
    gRegions.emplace(address, Region{.end = end});
    return true;
  }

  auto &api = placeholderApi();
  auto protections = queryProtections(begin, end);
  Region first = it->second;
  first.end = address;
  Region second = it->second;
  second.offset += address - begin;

  if (!api.unmapViewOfFile2(GetCurrentProcess(),
                            reinterpret_cast<void *>(begin),
                            MEM_PRESERVE_PLACEHOLDER)) {
    return false;
  }

  // From here on the range is unmapped; failing would lose guest memory.
  if (!VirtualFree(reinterpret_cast<void *>(begin), address - begin,
                   MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) {
    fatal("splitting a placeholder");
  }
  if (!mapView(begin, address, first) || !mapView(address, end, second)) {
    fatal("remapping a split view");
  }

  it->second = std::move(first);
  gRegions.emplace(address, std::move(second));
  restoreProtections(protections, address);
  return true;
}

// Turns the managed range [begin, end) into a single placeholder, unmapping
// what was there.
bool makePlaceholder(std::uintptr_t begin, std::uintptr_t end) {
  if (!splitAt(begin) || !splitAt(end)) {
    return false;
  }

  auto first = gRegions.find(begin);
  if (first == gRegions.end()) {
    SetLastError(ERROR_INVALID_ADDRESS);
    return false;
  }

  auto &api = placeholderApi();
  auto last = first;
  std::size_t count = 0;
  for (; last != gRegions.end() && last->first < end; ++last, ++count) {
    if (last->second.section != nullptr) {
      if (!api.unmapViewOfFile2(GetCurrentProcess(),
                                reinterpret_cast<void *>(last->first),
                                MEM_PRESERVE_PLACEHOLDER)) {
        fatal("unmapping a view");
      }
      last->second.section.reset();
      last->second.offset = 0;
    }
  }

  if (count > 1) {
    if (!VirtualFree(reinterpret_cast<void *>(begin), end - begin,
                     MEM_RELEASE | MEM_COALESCE_PLACEHOLDERS)) {
      fatal("coalescing placeholders");
    }
    gRegions.erase(std::next(first), last);
    first->second.end = end;
  }

  return true;
}

bool mapSectionLocked(std::uintptr_t begin, std::uintptr_t end, int prot,
                      std::shared_ptr<Section> section, std::uint64_t offset) {
  if (!makePlaceholder(begin, end)) {
    std::fprintf(stderr,
                 "rx::mem: freeing %#llx-%#llx for a view failed (error %lu)\n",
                 static_cast<unsigned long long>(begin),
                 static_cast<unsigned long long>(end), GetLastError());
    return false;
  }

  Region region{.end = end, .section = std::move(section), .offset = offset};
  if (!mapView(begin, end, region)) {
    auto error = GetLastError();
    std::fprintf(stderr,
                 "rx::mem: mapping a view at %#llx-%#llx (offset %#llx) "
                 "failed (error %lu)\n",
                 static_cast<unsigned long long>(begin),
                 static_cast<unsigned long long>(end),
                 static_cast<unsigned long long>(offset), error);
    SetLastError(error);
    return false;
  }

  DWORD old;
  VirtualProtect(reinterpret_cast<void *>(begin), end - begin,
                 toWindowsProtection(prot), &old);
  gRegions[begin] = std::move(region);
  return true;
}

std::shared_ptr<Section> createAnonymousSection(std::size_t size) {
  auto handle = CreateFileMappingW(
      INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE | SEC_COMMIT,
      static_cast<DWORD>(static_cast<std::uint64_t>(size) >> 32),
      static_cast<DWORD>(size), nullptr);
  if (handle == nullptr) {
    return nullptr;
  }
  return std::make_shared<Section>(handle, false);
}
} // namespace

bool rx::mem::mapSection(void *address, std::size_t size, int prot,
                         void *section, std::uint64_t offset,
                         bool commitOnMap) {
  auto begin = reinterpret_cast<std::uintptr_t>(address);
  auto end = begin + size;

  std::lock_guard lock(gMutex);
  if (!isManaged(begin, end)) {
    std::fprintf(stderr,
                 "rx::mem: %#llx-%#llx is not inside a reserved range\n",
                 static_cast<unsigned long long>(begin),
                 static_cast<unsigned long long>(end));
    SetLastError(ERROR_INVALID_ADDRESS);
    return false;
  }

  HANDLE duplicate;
  if (!DuplicateHandle(GetCurrentProcess(), static_cast<HANDLE>(section),
                       GetCurrentProcess(), &duplicate, 0, FALSE,
                       DUPLICATE_SAME_ACCESS)) {
    std::fprintf(stderr, "rx::mem: duplicating a section handle failed "
                         "(error %lu)\n",
                 GetLastError());
    return false;
  }

  return mapSectionLocked(begin, end, prot,
                          std::make_shared<Section>(duplicate, commitOnMap),
                          offset);
}

void *rx::mem::map(void *address, std::size_t size, int prot, int /*flags*/,
                   int fd, std::ptrdiff_t /*offset*/) {
  if (fd != -1) {
    // Mappings backed by a file go through the rpcsx host layer.
    SetLastError(ERROR_NOT_SUPPORTED);
    return kMapFailed;
  }

  if (address != nullptr) {
    auto begin = reinterpret_cast<std::uintptr_t>(address);
    std::lock_guard lock(gMutex);
    if (isManaged(begin, begin + size)) {
      auto section = createAnonymousSection(size);
      if (section == nullptr ||
          !mapSectionLocked(begin, begin + size, prot, std::move(section), 0)) {
        return kMapFailed;
      }
      return address;
    }

    // A fixed mapping replaces whatever was there, as mmap(MAP_FIXED) does.
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(address, &info, sizeof(info)) != 0 &&
        info.State == MEM_RESERVE) {
      if (VirtualAlloc(address, size, MEM_COMMIT, toWindowsProtection(prot)) !=
          nullptr) {
        return address;
      }
    }
  }

  auto result = VirtualAlloc(address, size, MEM_RESERVE | MEM_COMMIT,
                             toWindowsProtection(prot));
  return result != nullptr ? result : kMapFailed;
}

void *rx::mem::reserve(std::size_t size) {
  auto result = VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
  return result != nullptr ? result : kMapFailed;
}

bool rx::mem::reserve(void *address, std::size_t size) {
  auto begin = reinterpret_cast<std::uintptr_t>(address);
  auto end = begin + size;

  std::lock_guard lock(gMutex);
  if (isManaged(begin, end)) {
    return makePlaceholder(begin, end);
  }
  if (overlapsManaged(begin, end)) {
    SetLastError(ERROR_INVALID_ADDRESS);
    return false;
  }

  auto &api = placeholderApi();
  if (!api.available()) {
    return VirtualAlloc(address, size, MEM_RESERVE, PAGE_NOACCESS) != nullptr;
  }

  if (api.virtualAlloc2(nullptr, address, size,
                        MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS,
                        nullptr, 0) == nullptr) {
    std::fprintf(stderr,
                 "rx::mem: reserving %#llx-%#llx failed (error %lu)\n",
                 static_cast<unsigned long long>(begin),
                 static_cast<unsigned long long>(end), GetLastError());
    return false;
  }

  gManagedRanges.emplace_back(begin, end);
  gRegions.emplace(begin, Region{.end = end});
  return true;
}

void rx::mem::reserveEarly(void *address, std::size_t size) {
  constexpr std::uintptr_t kGranularity = 64 * 1024;
  auto virtualAlloc2 = reinterpret_cast<PlaceholderApi::VirtualAlloc2Fn>(
      reinterpret_cast<void *>(GetProcAddress(
          GetModuleHandleW(L"kernelbase.dll"), "VirtualAlloc2")));
  if (virtualAlloc2 == nullptr) {
    return;
  }

  auto begin = reinterpret_cast<std::uintptr_t>(address);
  auto end = begin + size;
  for (auto cursor = begin; cursor < end;) {
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<void *>(cursor), &info, sizeof(info)) ==
        0) {
      break;
    }

    auto regionEnd = reinterpret_cast<std::uintptr_t>(info.BaseAddress) +
                     info.RegionSize;
    if (regionEnd > end) {
      regionEnd = end;
    }

    if (info.State == MEM_FREE &&
        gEarlyRangeCount < std::size(gEarlyRanges)) {
      auto freeBegin = (cursor + kGranularity - 1) & ~(kGranularity - 1);
      auto freeEnd = regionEnd & ~(kGranularity - 1);
      if (freeBegin < freeEnd &&
          virtualAlloc2(nullptr, reinterpret_cast<void *>(freeBegin),
                        freeEnd - freeBegin,
                        MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS,
                        nullptr, 0) != nullptr) {
        gEarlyRanges[gEarlyRangeCount++] = {freeBegin, freeEnd};
      }
    }

    cursor = regionEnd;
  }
}

std::vector<std::pair<std::uintptr_t, std::uintptr_t>>
rx::mem::reserveAvailable(void *address, std::size_t size) {
  // Reservations start and end on the allocation granularity.
  constexpr std::uintptr_t kGranularity = 64 * 1024;
  auto begin = reinterpret_cast<std::uintptr_t>(address);
  auto end = begin + size;

  {
    std::lock_guard lock(gMutex);
    for (; gEarlyRangesAdopted < gEarlyRangeCount; ++gEarlyRangesAdopted) {
      auto range = gEarlyRanges[gEarlyRangesAdopted];
      gManagedRanges.emplace_back(range.begin, range.end);
      gRegions.emplace(range.begin, Region{.end = range.end});
    }
  }

  std::vector<std::pair<std::uintptr_t, std::uintptr_t>> used;
  auto markUsed = [&](std::uintptr_t from, std::uintptr_t to) {
    if (from >= to) {
      return;
    }
    if (!used.empty() && used.back().second == from) {
      used.back().second = to;
    } else {
      used.emplace_back(from, to);
    }
  };

  for (auto cursor = begin; cursor < end;) {
    // Ranges reserved already (early, or by an earlier call) are emptied and
    // stay available.
    std::uintptr_t managedEnd = 0;
    {
      std::lock_guard lock(gMutex);
      for (auto [rangeBegin, rangeEnd] : gManagedRanges) {
        if (cursor >= rangeBegin && cursor < rangeEnd) {
          managedEnd = std::min(rangeEnd, end);
          makePlaceholder(cursor, managedEnd);
          break;
        }
      }
    }
    if (managedEnd != 0) {
      cursor = managedEnd;
      continue;
    }

    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<void *>(cursor), &info, sizeof(info)) ==
        0) {
      markUsed(cursor, end);
      break;
    }

    auto regionEnd = std::min(
        end, reinterpret_cast<std::uintptr_t>(info.BaseAddress) +
                 info.RegionSize);

    if (info.State != MEM_FREE) {
      markUsed(cursor, regionEnd);
      cursor = regionEnd;
      continue;
    }

    auto freeBegin = (cursor + kGranularity - 1) & ~(kGranularity - 1);
    auto freeEnd = regionEnd & ~(kGranularity - 1);
    if (freeBegin >= freeEnd ||
        !reserve(reinterpret_cast<void *>(freeBegin), freeEnd - freeBegin)) {
      markUsed(cursor, regionEnd);
    } else {
      markUsed(cursor, freeBegin);
      markUsed(freeEnd, regionEnd);
    }
    cursor = regionEnd;
  }

  return used;
}

bool rx::mem::protect(void *address, std::size_t size, int prot) {
  auto begin = reinterpret_cast<std::uintptr_t>(address);
  auto end = begin + size;

  {
    std::lock_guard lock(gMutex);
    if (isManaged(begin, end)) {
      // VirtualProtect cannot span views, so protect each one.
      bool result = true;
      auto it = gRegions.upper_bound(begin);
      if (it != gRegions.begin()) {
        --it;
      }
      for (; it != gRegions.end() && it->first < end; ++it) {
        auto from = std::max(begin, it->first);
        auto to = std::min(end, it->second.end);
        if (from >= to) {
          continue;
        }

        if (it->second.section == nullptr) {
          // Nothing is mapped there: only "no access" holds.
          result &= prot == kProtNone;
          continue;
        }

        DWORD old;
        result &= VirtualProtect(reinterpret_cast<void *>(from), to - from,
                                 toWindowsProtection(prot), &old) != FALSE;
      }
      return result;
    }
  }

  DWORD oldProtection;
  return VirtualProtect(address, size, toWindowsProtection(prot),
                        &oldProtection) != FALSE;
}

bool rx::mem::unmap(void *address, std::size_t size) {
  auto begin = reinterpret_cast<std::uintptr_t>(address);

  {
    std::lock_guard lock(gMutex);
    if (isManaged(begin, begin + size)) {
      // The range stays reserved, as a placeholder.
      return makePlaceholder(begin, begin + size);
    }

    // A range across managed ranges and memory between them that belongs
    // to the host (as the whole guest range does): only the managed parts
    // are emptied.
    if (overlapsManaged(begin, begin + size)) {
      bool ok = true;
      auto ranges = gManagedRanges;
      for (auto [rangeBegin, rangeEnd] : ranges) {
        auto from = std::max(begin, rangeBegin);
        auto to = std::min(begin + size, rangeEnd);
        if (from < to && !makePlaceholder(from, to)) {
          ok = false;
        }
      }
      return ok;
    }
  }

  MEMORY_BASIC_INFORMATION info{};
  if (VirtualQuery(address, &info, sizeof(info)) == 0) {
    return false;
  }

  if (info.Type == MEM_MAPPED) {
    return UnmapViewOfFile(info.AllocationBase) != FALSE;
  }

  // Release the reservation when the whole allocation goes away, otherwise
  // only decommit the pages, leaving the range reserved.
  if (info.AllocationBase == address) {
    MEMORY_BASIC_INFORMATION last{};
    auto lastPage = static_cast<char *>(address) + size - 1;
    if (VirtualQuery(lastPage, &last, sizeof(last)) != 0 &&
        last.AllocationBase == address &&
        static_cast<char *>(last.BaseAddress) + last.RegionSize ==
            static_cast<char *>(address) + size) {
      return VirtualFree(address, 0, MEM_RELEASE) != FALSE;
    }
  }

  return VirtualFree(address, size, MEM_DECOMMIT) != FALSE;
}

void rx::mem::printStats() {
  MEMORY_BASIC_INFORMATION info{};
  auto address = static_cast<char *>(nullptr);

  while (VirtualQuery(address, &info, sizeof(info)) != 0) {
    if (info.State != MEM_FREE) {
      rx::println("{}-{} {} prot={:#x}", info.BaseAddress,
                  static_cast<void *>(static_cast<char *>(info.BaseAddress) +
                                      info.RegionSize),
                  info.State == MEM_COMMIT ? "commit" : "reserve",
                  info.Protect);
    }

    address = static_cast<char *>(info.BaseAddress) + info.RegionSize;
  }
}
#endif
