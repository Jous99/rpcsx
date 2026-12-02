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

#include <windows.h>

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

// Only private anonymous memory is supported here. Mappings backed by a file
// or shared between processes go through the rpcsx host layer, because
// Windows needs section objects for them.
void *rx::mem::map(void *address, std::size_t size, int prot, int /*flags*/,
                   int fd, std::ptrdiff_t /*offset*/) {
  if (fd != -1) {
    SetLastError(ERROR_NOT_SUPPORTED);
    return kMapFailed;
  }

  if (address != nullptr) {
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
  return VirtualAlloc(address, size, MEM_RESERVE, PAGE_NOACCESS) != nullptr;
}

bool rx::mem::protect(void *address, std::size_t size, int prot) {
  DWORD oldProtection;
  return VirtualProtect(address, size, toWindowsProtection(prot),
                        &oldProtection) != FALSE;
}

bool rx::mem::unmap(void *address, std::size_t size) {
  MEMORY_BASIC_INFORMATION info{};
  if (VirtualQuery(address, &info, sizeof(info)) == 0) {
    return false;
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
