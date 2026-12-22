#pragma once

// Windows implementation of rpcsx/host/File.hpp. Include that header instead.
//
// Descriptors are C runtime descriptors wrapping Win32 file handles, so the
// standard streams (0, 1, 2) work as they do on Linux. Files are opened with
// full sharing so they can be renamed or deleted while open, as on POSIX.

#include <map>
#include "rpcsx/host/windows/Windows.hpp"
#include "rx/mem.hpp"
#include <winsock2.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <winioctl.h>

namespace rpcsx::host {
namespace detail {
inline int errnoFromWin32(DWORD error) {
  switch (error) {
  case ERROR_FILE_NOT_FOUND:
  case ERROR_PATH_NOT_FOUND:
  case ERROR_INVALID_DRIVE:
  case ERROR_BAD_NETPATH:
  case ERROR_BAD_PATHNAME:
    return ENOENT;
  case ERROR_ACCESS_DENIED:
  case ERROR_SHARING_VIOLATION:
  case ERROR_LOCK_VIOLATION:
    return EACCES;
  case ERROR_FILE_EXISTS:
  case ERROR_ALREADY_EXISTS:
    return EEXIST;
  case ERROR_INVALID_HANDLE:
    return EBADF;
  case ERROR_NOT_ENOUGH_MEMORY:
  case ERROR_OUTOFMEMORY:
  case ERROR_COMMITMENT_LIMIT:
    return ENOMEM;
  case ERROR_DISK_FULL:
  case ERROR_HANDLE_DISK_FULL:
    return ENOSPC;
  case ERROR_DIRECTORY:
    return ENOTDIR;
  case ERROR_DIR_NOT_EMPTY:
    return ENOTEMPTY;
  case ERROR_BROKEN_PIPE:
  case ERROR_NO_DATA:
    return EPIPE;
  case ERROR_FILENAME_EXCED_RANGE:
    return ENAMETOOLONG;
  case ERROR_INVALID_PARAMETER:
  case ERROR_NEGATIVE_SEEK:
    return EINVAL;
  case ERROR_NOT_SUPPORTED:
  case ERROR_CALL_NOT_IMPLEMENTED:
    return ENOSYS;
  default:
    return EIO;
  }
}

inline void setErrnoFromLastError() { errno = errnoFromWin32(GetLastError()); }

inline std::wstring widen(const char *utf8) {
  auto length = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
  if (length <= 0) {
    return {};
  }

  std::wstring result(static_cast<std::size_t>(length - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8, -1, result.data(), length);
  return result;
}

// The C runtime terminates the process when it is given a bad descriptor;
// POSIX callers expect EBADF instead.
inline const bool kInvalidParameterHandlerInstalled = [] {
  _set_invalid_parameter_handler(
      [](const wchar_t *, const wchar_t *, const wchar_t *, unsigned,
         uintptr_t) {});
  return true;
}();

// Objects made by createSharedMemory() get descriptors from a range the C
// runtime never hands out.
inline constexpr int kSharedMemoryFdBase = 0x40000000;

struct SharedMemory {
  HANDLE section = nullptr;
  std::uint64_t size = 0;
  std::string name; // of the section, empty for an unnamed one
};

inline std::mutex sharedMemoryMutex;
inline std::unordered_map<int, SharedMemory> sharedMemories;
inline int nextSharedMemoryFd = kSharedMemoryFdBase;

inline bool findSharedMemory(int hostFd, SharedMemory &result) {
  if (hostFd < kSharedMemoryFdBase) {
    return false;
  }

  std::lock_guard lock(sharedMemoryMutex);
  auto it = sharedMemories.find(hostFd);
  if (it == sharedMemories.end()) {
    return false;
  }
  result = it->second;
  return true;
}

// Pages are committed when they are first mapped, so a huge object only
// costs the memory that is used.
inline HANDLE createSection(std::uint64_t size, const char *name = nullptr) {
  return CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr,
                            PAGE_EXECUTE_READWRITE | SEC_RESERVE,
                            static_cast<DWORD>(size >> 32),
                            static_cast<DWORD>(size), name);
}

// On Linux a shared memory object is a file in a tmpfs directory, which
// other host processes (the GPU process) open by its path. Here it is a
// section named after the path.
inline std::string sharedMemoryName(const char *path) {
  std::uint64_t hash = 14695981039346656037ull; // FNV-1a
  for (auto p = path; *p != 0; ++p) {
    char c = *p == '\\' ? '/' : *p;
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
    hash ^= static_cast<unsigned char>(c);
    hash *= 1099511628211ull;
  }

  char name[64];
  std::snprintf(name, sizeof(name), "Local\\rpcsx-shm-%016llx",
                static_cast<unsigned long long>(hash));
  return name;
}

inline std::uint64_t sectionSize(HANDLE section) {
  struct SectionBasicInformation {
    void *baseAddress;
    ULONG allocationAttributes;
    LARGE_INTEGER maximumSize;
  };
  using NtQuerySection = LONG(NTAPI *)(HANDLE, int, void *, ULONG, ULONG *);
  static const auto query = reinterpret_cast<NtQuerySection>(
      GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySection"));

  SectionBasicInformation info{};
  if (query == nullptr || query(section, 0, &info, sizeof(info), nullptr) < 0) {
    return 0;
  }
  return static_cast<std::uint64_t>(info.maximumSize.QuadPart);
}

inline int registerSharedMemory(SharedMemory memory) {
  std::lock_guard lock(sharedMemoryMutex);
  auto fd = nextSharedMemoryFd++;
  sharedMemories[fd] = std::move(memory);
  return fd;
}

// The shared memory object at `path`, if a host process of the session
// created one; -1 otherwise.
inline int openSharedMemory(const char *path) {
  auto name = sharedMemoryName(path);
  HANDLE section = OpenFileMappingA(FILE_MAP_ALL_ACCESS | FILE_MAP_EXECUTE,
                                    FALSE, name.c_str());
  if (section == nullptr) {
    return -1;
  }
  return registerSharedMemory({section, sectionSize(section), name});
}

inline HANDLE osHandle(int hostFd) {
  if (hostFd < 0 || hostFd >= kSharedMemoryFdBase) {
    return INVALID_HANDLE_VALUE;
  }
  return reinterpret_cast<HANDLE>(_get_osfhandle(hostFd));
}

inline FileTime toFileTime(FILETIME time) {
  // FILETIME counts 100 ns intervals since 1601-01-01.
  constexpr std::int64_t kUnixEpoch = 116444736000000000;
  auto ticks = (static_cast<std::int64_t>(time.dwHighDateTime) << 32 |
                time.dwLowDateTime) -
               kUnixEpoch;
  return {ticks / 10'000'000, (ticks % 10'000'000) * 100};
}

inline DWORD toPageProtection(int prot, bool shared) {
  bool read = prot & 1;
  bool write = prot & 2;
  bool exec = prot & 4;

  if (write) {
    // Private writable views are copy-on-write, like MAP_PRIVATE.
    if (exec) {
      return shared ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_WRITECOPY;
    }
    return shared ? PAGE_READWRITE : PAGE_WRITECOPY;
  }

  if (exec) {
    return read ? PAGE_EXECUTE_READ : PAGE_EXECUTE;
  }

  return read ? PAGE_READONLY : PAGE_NOACCESS;
}

template <typename Transfer>
std::int64_t transferFile(int hostFd, std::span<const IoVec> buffers,
                          std::int64_t offset, Transfer transfer) {
  auto handle = osHandle(hostFd);
  if (handle == INVALID_HANDLE_VALUE) {
    errno = EBADF;
    return -1;
  }

  std::int64_t total = 0;
  for (auto buffer : buffers) {
    auto data = static_cast<char *>(buffer.base);
    auto rest = buffer.size;

    while (rest > 0) {
      auto chunk = static_cast<DWORD>(std::min<std::size_t>(rest, 1u << 30));
      DWORD done = 0;
      OVERLAPPED overlapped{};
      OVERLAPPED *position = nullptr;

      if (offset >= 0) {
        auto at = static_cast<std::uint64_t>(offset + total);
        overlapped.Offset = static_cast<DWORD>(at);
        overlapped.OffsetHigh = static_cast<DWORD>(at >> 32);
        position = &overlapped;
      }

      if (!transfer(handle, data, chunk, &done, position)) {
        auto error = GetLastError();
        if (error == ERROR_HANDLE_EOF || error == ERROR_BROKEN_PIPE) {
          return total;
        }
        if (total != 0) {
          return total;
        }
        errno = errnoFromWin32(error);
        return -1;
      }

      total += done;
      if (done != chunk) {
        return total;
      }

      data += done;
      rest -= done;
    }
  }

  return total;
}
} // namespace detail

namespace detail {
#pragma comment(lib, "ws2_32.lib")

// Sockets (rpcsx/host/Socket.hpp) are descriptors too, and a forked process
// gets them from its parent before it made any Winsock call.
inline bool startWinsock() {
  static const bool started = [] {
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  return started;
}

// Whether `events` (POLLRDNORM or POLLWRNORM) are ready on the descriptor;
// what select() with no timeout says on Linux.
inline bool isReady(int hostFd, short events) {
  if (hostFd >= kSharedMemoryFdBase) {
    return true;
  }

  auto handle = osHandle(hostFd);
  if (handle == INVALID_HANDLE_VALUE) {
    return false;
  }

  switch (GetFileType(handle)) {
  case FILE_TYPE_DISK:
    return true;

  case FILE_TYPE_CHAR:
    return events == POLLWRNORM || WaitForSingleObject(handle, 0) == WAIT_OBJECT_0;

  case FILE_TYPE_PIPE: {
    // Sockets are pipes to GetFileType(). A listening socket is readable
    // when a connection waits, as on Linux.
    startWinsock();
    WSAPOLLFD poll{};
    poll.fd = reinterpret_cast<SOCKET>(handle);
    poll.events = events;
    auto result = WSAPoll(&poll, 1, 0);
    if (result != SOCKET_ERROR) {
      return result > 0;
    }

    if (events == POLLWRNORM) {
      return true;
    }
    DWORD available = 0;
    if (!PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr)) {
      return true; // broken: a read returns at once
    }
    return available != 0;
  }

  default:
    return false;
  }
}
} // namespace detail

inline bool isReadReady(int hostFd) {
  return detail::isReady(hostFd, POLLRDNORM);
}
inline bool isWriteReady(int hostFd) {
  return detail::isReady(hostFd, POLLWRNORM);
}

inline int openFile(const char *path, unsigned flags, unsigned mode) {
  if ((flags & kOpenTruncate) == 0) {
    if (int fd = detail::openSharedMemory(path); fd >= 0) {
      return fd;
    }
  }

  DWORD access = 0;
  int crtFlags = 0;
  switch (flags & kOpenAccessMask) {
  case kOpenWriteOnly:
    access = GENERIC_WRITE;
    crtFlags = _O_WRONLY;
    break;
  case kOpenReadWrite:
    access = GENERIC_READ | GENERIC_WRITE;
    crtFlags = _O_RDWR;
    break;
  default:
    access = GENERIC_READ;
    crtFlags = _O_RDONLY;
    break;
  }

  if (flags & kOpenAppend) {
    crtFlags |= _O_APPEND;
  }

  DWORD disposition = OPEN_EXISTING;
  if ((flags & kOpenCreate) && (flags & kOpenExclusive)) {
    disposition = CREATE_NEW;
  } else if ((flags & kOpenCreate) && (flags & kOpenTruncate)) {
    disposition = CREATE_ALWAYS;
  } else if (flags & kOpenCreate) {
    disposition = OPEN_ALWAYS;
  } else if (flags & kOpenTruncate) {
    disposition = TRUNCATE_EXISTING;
  }

  auto widePath = detail::widen(path);
  auto attributes = GetFileAttributesW(widePath.c_str());
  bool isDirectory = attributes != INVALID_FILE_ATTRIBUTES &&
                     (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;

  if ((flags & kOpenDirectory) && attributes != INVALID_FILE_ATTRIBUTES &&
      !isDirectory) {
    errno = ENOTDIR;
    return -1;
  }

  DWORD fileFlags = FILE_ATTRIBUTE_NORMAL;
  if (isDirectory) {
    // Directories can only be opened to read their metadata.
    access = GENERIC_READ;
    fileFlags = FILE_FLAG_BACKUP_SEMANTICS;
    crtFlags = _O_RDONLY;
  } else if ((mode & 0222) == 0 && (flags & kOpenCreate)) {
    fileFlags = FILE_ATTRIBUTE_READONLY;
  }

  if (flags & kOpenSync) {
    fileFlags |= FILE_FLAG_WRITE_THROUGH;
  }

  auto handle = CreateFileW(
      widePath.c_str(), access,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      disposition, fileFlags, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    detail::setErrnoFromLastError();
    return -1;
  }

  auto fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), crtFlags);
  if (fd < 0) {
    CloseHandle(handle);
    errno = EMFILE;
  }
  return fd;
}

namespace detail {
// Windows locks belong to a handle and do not replace each other as POSIX
// ones do. POSIX locks belong to the process and file: two descriptors of one
// file never conflict (SQLite opens one database twice in a process). So the
// locks of each file are taken through one handle of its own and tracked to
// emulate that.
struct FileLock {
  std::uint64_t begin;
  std::uint64_t end;
  int type;
};
struct LockedFile {
  HANDLE owner = nullptr;
  std::vector<FileLock> held;
};
inline std::mutex fileLockMutex;
inline std::map<std::pair<std::uint64_t, std::uint64_t>, LockedFile> fileLocks;
} // namespace detail

inline bool closeFile(int hostFd) {
  if (hostFd >= detail::kSharedMemoryFdBase) {
    std::lock_guard lock(detail::sharedMemoryMutex);
    auto it = detail::sharedMemories.find(hostFd);
    if (it == detail::sharedMemories.end()) {
      errno = EBADF;
      return false;
    }

    // Views keep the section alive until they are unmapped.
    if (it->second.section != nullptr) {
      CloseHandle(it->second.section);
    }
    detail::sharedMemories.erase(it);
    return true;
  }

  return _close(hostFd) == 0;
}

inline std::int64_t readFile(int hostFd, std::span<const IoVec> buffers,
                             std::int64_t offset) {
  return detail::transferFile(
      hostFd, buffers, offset,
      [](HANDLE handle, void *data, DWORD size, DWORD *done,
         OVERLAPPED *position) {
        return ReadFile(handle, data, size, done, position) != FALSE;
      });
}

inline std::int64_t writeFile(int hostFd, std::span<const IoVec> buffers,
                              std::int64_t offset) {
  return detail::transferFile(
      hostFd, buffers, offset,
      [](HANDLE handle, void *data, DWORD size, DWORD *done,
         OVERLAPPED *position) {
        return WriteFile(handle, data, size, done, position) != FALSE;
      });
}

inline int createSharedMemory(const char *path, std::uint64_t size) {
  auto name = detail::sharedMemoryName(path);
  HANDLE section = nullptr;
  if (size != 0) {
    section = detail::createSection(size, name.c_str());
    if (section == nullptr) {
      detail::setErrnoFromLastError();
      return -1;
    }
  }

  // An empty file at the path, for the code that waits for it to appear (the
  // GPU process waits for the direct memory).
  HANDLE marker = CreateFileA(path, GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE |
                                  FILE_SHARE_DELETE,
                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
  if (marker != INVALID_HANDLE_VALUE) {
    CloseHandle(marker);
  }

  return detail::registerSharedMemory({section, size, std::move(name)});
}

inline bool truncateFile(int hostFd, std::uint64_t size) {
  if (hostFd >= detail::kSharedMemoryFdBase) {
    // A section cannot be resized or have its pages discarded, so a new
    // zero-filled one replaces it. Existing views keep the old memory, as
    // they do on Linux for pages past a shrunk end.
    std::lock_guard lock(detail::sharedMemoryMutex);
    auto it = detail::sharedMemories.find(hostFd);
    if (it == detail::sharedMemories.end()) {
      errno = EBADF;
      return false;
    }

    // The old section goes first, so that its name is free for the new one
    // unless another process still has it open.
    if (it->second.section != nullptr) {
      CloseHandle(it->second.section);
      it->second.section = nullptr;
    }

    auto &name = it->second.name;
    HANDLE section = nullptr;
    if (size != 0) {
      section = detail::createSection(size, name.empty() ? nullptr
                                                         : name.c_str());
      if (section == nullptr) {
        detail::setErrnoFromLastError();
        return false;
      }
      if (!name.empty() && GetLastError() == ERROR_ALREADY_EXISTS) {
        std::fprintf(stderr,
                     "rpcsx: shared memory %s is still open elsewhere, it "
                     "keeps its contents\n",
                     name.c_str());
        size = detail::sectionSize(section);
      }
    }

    it->second.section = section;
    it->second.size = size;
    return true;
  }

  // Guest memory is backed by huge files that are mostly holes, as ftruncate()
  // makes them on Linux. NTFS only leaves holes in sparse files.
  DWORD returned;
  DeviceIoControl(detail::osHandle(hostFd), FSCTL_SET_SPARSE, nullptr, 0,
                  nullptr, 0, &returned, nullptr);

  // _chsize_s() would grow the file by writing zeros; setting the end of the
  // file directly leaves the new range as a hole.
  FILE_END_OF_FILE_INFO info{};
  info.EndOfFile.QuadPart = static_cast<LONGLONG>(size);
  if (!SetFileInformationByHandle(detail::osHandle(hostFd), FileEndOfFileInfo,
                                  &info, sizeof(info))) {
    errno = detail::errnoFromWin32(GetLastError());
    return false;
  }
  return true;
}

inline bool redirectStandardOutput(const char *path) {
  int fd = openFile(path, kOpenWriteOnly | kOpenCreate | kOpenTruncate, 0666);
  if (fd < 0) {
    return false;
  }

  std::fflush(stdout);
  std::fflush(stderr);
  _dup2(fd, 1);
  _dup2(fd, 2);
  _close(fd);

  // Windows has no line buffering, and processes are often ended with
  // TerminateProcess, which drops what is buffered: the log would lose its
  // last lines, the ones that tell what happened.
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  return true;
}

inline bool statFile(int hostFd, FileStat &result) {
  if (detail::SharedMemory memory; detail::findSharedMemory(hostFd, memory)) {
    result = {};
    result.mode = 0100000 | 0600; // S_IFREG
    result.nlink = 1;
    result.size = static_cast<std::int64_t>(memory.size);
    result.blockSize = 4096;
    return true;
  }

  auto handle = detail::osHandle(hostFd);
  if (handle == INVALID_HANDLE_VALUE) {
    errno = EBADF;
    return false;
  }

  result = {};

  BY_HANDLE_FILE_INFORMATION info;
  if (!GetFileInformationByHandle(handle, &info)) {
    // Consoles and pipes have no file information.
    auto type = GetFileType(handle);
    if (type == FILE_TYPE_CHAR) {
      result.mode = 0020000 | 0666; // S_IFCHR
      return true;
    }
    if (type == FILE_TYPE_PIPE) {
      result.mode = 0010000 | 0666; // S_IFIFO
      return true;
    }

    detail::setErrnoFromLastError();
    return false;
  }

  bool isDirectory = info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
  bool isReadOnly = info.dwFileAttributes & FILE_ATTRIBUTE_READONLY;

  result.dev = info.dwVolumeSerialNumber;
  result.ino = static_cast<std::uint64_t>(info.nFileIndexHigh) << 32 |
               info.nFileIndexLow;
  result.mode = isDirectory ? 0040000 | 0755 // S_IFDIR
                            : 0100000 | (isReadOnly ? 0444 : 0644); // S_IFREG
  result.nlink = info.nNumberOfLinks;
  result.size = static_cast<std::int64_t>(
      static_cast<std::uint64_t>(info.nFileSizeHigh) << 32 |
      info.nFileSizeLow);
  result.blockSize = 4096;
  result.blocks = (result.size + 511) / 512;
  result.accessTime = detail::toFileTime(info.ftLastAccessTime);
  result.modifyTime = detail::toFileTime(info.ftLastWriteTime);
  result.changeTime = detail::toFileTime(info.ftLastWriteTime);
  return true;
}

namespace detail {
inline void *mapSharedMemory(void *address, std::size_t size, int prot,
                             const SharedMemory &memory, std::uint64_t offset) {
  if (memory.section == nullptr || offset + size > memory.size) {
    errno = EINVAL;
    return nullptr;
  }

  if (address != nullptr) {
    if (!rx::mem::mapSection(address, size, prot, memory.section, offset,
                             true)) {
      setErrnoFromLastError();
      return nullptr;
    }
    return address;
  }

  auto result = MapViewOfFile(memory.section,
                              FILE_MAP_ALL_ACCESS | FILE_MAP_EXECUTE,
                              static_cast<DWORD>(offset >> 32),
                              static_cast<DWORD>(offset), size);
  if (result == nullptr ||
      VirtualAlloc(result, size, MEM_COMMIT, PAGE_EXECUTE_READWRITE) ==
          nullptr) {
    setErrnoFromLastError();
    if (result != nullptr) {
      UnmapViewOfFile(result);
    }
    return nullptr;
  }

  rx::mem::protect(result, size, prot);
  return result;
}

inline void *mapFileFixed(void *address, std::size_t size, int prot,
                          bool shared, int hostFd, HANDLE handle,
                          std::uint64_t offset) {
  auto length = fileSize(hostFd);
  std::uint64_t available =
      length > 0 && static_cast<std::uint64_t>(length) > offset
          ? static_cast<std::uint64_t>(length) - offset
          : 0;

  if (!shared) {
    // MAP_PRIVATE: a private copy of the file contents. Later writes to the
    // file do not show through, which guest code does not rely on.
    if (rx::mem::map(address, size, rx::mem::kProtRead | rx::mem::kProtWrite,
                     0) == rx::mem::kMapFailed) {
      setErrnoFromLastError();
      return nullptr;
    }

    auto toRead = std::min<std::uint64_t>(size, available);
    if (toRead != 0 &&
        readFile(hostFd, address, toRead, static_cast<std::int64_t>(offset)) <
            0) {
      auto error = errno;
      rx::mem::unmap(address, size);
      errno = error;
      return nullptr;
    }

    rx::mem::protect(address, size, prot);
    return address;
  }

  // Only whole pages of the file can be views: a view of a section must not
  // pass its end, and the section of a file is as long as the file. The last
  // partial page is a copy.
  // shortcut: writes to that last page of a shared mapping do not reach the
  // file; make the section longer (extending a writable file) if that matters.
  auto page = rx::mem::pageSize;
  std::size_t fileLength = std::min<std::uint64_t>(size, available / page * page);

  if (fileLength != 0) {
    auto section =
        CreateFileMappingW(handle, nullptr, PAGE_READWRITE, 0, 0, nullptr);
    if (section == nullptr) {
      section =
          CreateFileMappingW(handle, nullptr, PAGE_READONLY, 0, 0, nullptr);
    }
    if (section == nullptr) {
      setErrnoFromLastError();
      return nullptr;
    }

    bool mapped =
        rx::mem::mapSection(address, fileLength, prot, section, offset, false);
    CloseHandle(section);
    if (!mapped) {
      setErrnoFromLastError();
      return nullptr;
    }
  }

  // Past the end of the file Linux raises SIGBUS; here the pages read as
  // zeros.
  if (fileLength < size) {
    auto tail = static_cast<char *>(address) + fileLength;
    if (rx::mem::map(tail, size - fileLength,
                     rx::mem::kProtRead | rx::mem::kProtWrite,
                     0) == rx::mem::kMapFailed) {
      setErrnoFromLastError();
      return nullptr;
    }
    auto toRead = std::min<std::uint64_t>(size, available) - fileLength;
    if (toRead != 0 &&
        readFile(hostFd, tail, toRead,
                 static_cast<std::int64_t>(offset + fileLength)) < 0) {
      return nullptr;
    }
    rx::mem::protect(tail, size - fileLength, prot);
  }

  return address;
}
} // namespace detail

inline void *mapFile(void *address, std::size_t size, int prot, bool shared,
                     int hostFd, std::uint64_t offset) {
  if (detail::SharedMemory memory; detail::findSharedMemory(hostFd, memory)) {
    return detail::mapSharedMemory(address, size, prot, memory, offset);
  }

  auto handle = detail::osHandle(hostFd);
  if (handle == INVALID_HANDLE_VALUE) {
    errno = EBADF;
    return nullptr;
  }

  if (address != nullptr) {
    return detail::mapFileFixed(address, size, prot, shared, hostFd, handle,
                                offset);
  }

  auto mapping = CreateFileMappingW(
      handle, nullptr, detail::toPageProtection(prot | 1, shared), 0, 0,
      nullptr);
  if (mapping == nullptr) {
    detail::setErrnoFromLastError();
    return nullptr;
  }

  DWORD access = 0;
  if (prot & 2) {
    access |= shared ? FILE_MAP_WRITE : FILE_MAP_COPY;
  } else {
    access |= FILE_MAP_READ;
  }
  if (prot & 4) {
    access |= FILE_MAP_EXECUTE;
  }

  auto result = MapViewOfFile(mapping, access, static_cast<DWORD>(offset >> 32),
                              static_cast<DWORD>(offset), size);
  if (result == nullptr) {
    detail::setErrnoFromLastError();
  }

  // The view keeps the section alive.
  CloseHandle(mapping);
  return result;
}

inline bool unmapFile(void *address, std::size_t size) {
  if (!rx::mem::unmap(address, size)) {
    detail::setErrnoFromLastError();
    return false;
  }
  return true;
}
// A descriptor of this process for a forked host process (rpcsx/spawn.hpp):
// on Linux fork() copies the descriptor table, here the child duplicates the
// handles of its parent into the same descriptor numbers.
struct InheritedFd {
  int fd;
  std::uint64_t handle; // in the parent process
  std::uint64_t size;   // of a shared memory object
};

template <typename Fn> void forEachInheritableFd(Fn &&fn) {
  // The standard streams of a forked process are its own.
  // Most numbers are not open: no report for them from the process-wide
  // invalid parameter handler.
  auto previous = _set_thread_local_invalid_parameter_handler(
      [](const wchar_t *, const wchar_t *, const wchar_t *, unsigned,
         uintptr_t) {});
  constexpr int kMaxCrtFds = 8192;
  for (int fd = 3; fd < kMaxCrtFds; ++fd) {
    auto handle = _get_osfhandle(fd);
    if (handle != -1 && handle != -2) {
      fn(InheritedFd{fd, static_cast<std::uint64_t>(handle), 0});
    }
  }
  _set_thread_local_invalid_parameter_handler(previous);

  std::lock_guard lock(detail::sharedMemoryMutex);
  for (auto &[fd, memory] : detail::sharedMemories) {
    fn(InheritedFd{
        fd, reinterpret_cast<std::uint64_t>(memory.section), memory.size});
  }
}

// `parentProcess` needs PROCESS_DUP_HANDLE access. Call before this process
// opens descriptors of its own, which could take the numbers.
inline bool adoptInheritedFd(void *parentProcess, const InheritedFd &entry) {
  HANDLE handle = nullptr;
  if (entry.handle != 0 &&
      !DuplicateHandle(static_cast<HANDLE>(parentProcess),
                       reinterpret_cast<HANDLE>(entry.handle),
                       GetCurrentProcess(), &handle, 0, FALSE,
                       DUPLICATE_SAME_ACCESS)) {
    detail::setErrnoFromLastError();
    return false;
  }

  if (entry.fd >= detail::kSharedMemoryFdBase) {
    std::lock_guard lock(detail::sharedMemoryMutex);
    detail::sharedMemories[entry.fd] = {handle, entry.size, {}};
    detail::nextSharedMemoryFd =
        std::max(detail::nextSharedMemoryFd, entry.fd + 1);
    return true;
  }

  int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY);
  if (fd < 0) {
    CloseHandle(handle);
    errno = EMFILE;
    return false;
  }
  if (fd != entry.fd) {
    // _dup2 duplicates the handle again.
    int result = _dup2(fd, entry.fd);
    _close(fd);
    if (result != 0) {
      return false;
    }
  }
  return true;
}
namespace detail {
inline bool lockRange(HANDLE handle, std::uint64_t begin, std::uint64_t end,
                      int type) {
  OVERLAPPED overlapped{};
  overlapped.Offset = static_cast<DWORD>(begin);
  overlapped.OffsetHigh = static_cast<DWORD>(begin >> 32);
  auto size = end - begin;
  DWORD flags = LOCKFILE_FAIL_IMMEDIATELY |
                (type == 2 ? LOCKFILE_EXCLUSIVE_LOCK : 0);
  return LockFileEx(handle, flags, 0, static_cast<DWORD>(size),
                    static_cast<DWORD>(size >> 32), &overlapped);
}

inline void unlockRange(HANDLE handle, std::uint64_t begin,
                        std::uint64_t end) {
  OVERLAPPED overlapped{};
  overlapped.Offset = static_cast<DWORD>(begin);
  overlapped.OffsetHigh = static_cast<DWORD>(begin >> 32);
  auto size = end - begin;
  UnlockFileEx(handle, 0, static_cast<DWORD>(size),
               static_cast<DWORD>(size >> 32), &overlapped);
}

inline std::uint64_t lockEnd(std::uint64_t offset, std::uint64_t length) {
  // Windows cannot lock the very last byte offset; POSIX "to the end".
  constexpr std::uint64_t kMax = ~std::uint64_t(0) >> 1;
  return length == 0 || length > kMax - offset ? kMax : offset + length;
}
} // namespace detail

namespace detail {
// The lock state of hostFd's file, or nullptr with errno set. Call with
// fileLockMutex held.
inline LockedFile *lockedFile(int hostFd) {
  HANDLE handle = osHandle(hostFd);
  BY_HANDLE_FILE_INFORMATION info;
  if (handle == INVALID_HANDLE_VALUE ||
      !GetFileInformationByHandle(handle, &info)) {
    errno = EBADF;
    return nullptr;
  }
  auto &file = fileLocks[{info.dwVolumeSerialNumber,
                          (std::uint64_t(info.nFileIndexHigh) << 32) |
                              info.nFileIndexLow}];
  if (file.owner == nullptr &&
      !DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(),
                       &file.owner, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
    file.owner = nullptr;
    errno = EBADF;
    return nullptr;
  }
  return &file;
}
} // namespace detail

inline bool lockFile(int hostFd, std::uint64_t offset, std::uint64_t length,
                     int type) {
  auto begin = offset;
  auto end = detail::lockEnd(offset, length);
  std::lock_guard guard(detail::fileLockMutex);
  auto file = detail::lockedFile(hostFd);
  if (file == nullptr) {
    return false;
  }
  HANDLE handle = file->owner;
  auto &held = file->held;

  // Release this process's locks on the range, keeping the parts outside.
  std::vector<detail::FileLock> removed;
  std::vector<detail::FileLock> kept;
  for (auto &lock : held) {
    if (lock.end <= begin || lock.begin >= end) {
      kept.push_back(lock);
      continue;
    }
    detail::unlockRange(handle, lock.begin, lock.end);
    removed.push_back(lock);
    if (lock.begin < begin &&
        detail::lockRange(handle, lock.begin, begin, lock.type)) {
      kept.push_back({lock.begin, begin, lock.type});
    }
    if (lock.end > end && detail::lockRange(handle, end, lock.end, lock.type)) {
      kept.push_back({end, lock.end, lock.type});
    }
  }

  if (type != 0 && !detail::lockRange(handle, begin, end, type)) {
    // Put back what was held on the range, as a failed F_SETLK changes
    // nothing.
    for (auto &lock : removed) {
      auto partBegin = std::max(lock.begin, begin);
      auto partEnd = std::min(lock.end, end);
      if (detail::lockRange(handle, partBegin, partEnd, lock.type)) {
        kept.push_back({partBegin, partEnd, lock.type});
      }
    }
    held = std::move(kept);
    errno = EAGAIN;
    return false;
  }

  if (type != 0) {
    kept.push_back({begin, end, type});
  }
  held = std::move(kept);
  return true;
}

inline bool canLockFile(int hostFd, std::uint64_t offset, std::uint64_t length,
                        int type) {
  if (type == 0) {
    return true;
  }

  auto begin = offset;
  auto end = detail::lockEnd(offset, length);
  std::lock_guard guard(detail::fileLockMutex);
  auto file = detail::lockedFile(hostFd);
  if (file == nullptr) {
    return true;
  }
  for (auto &lock : file->held) {
    if (lock.begin < end && lock.end > begin) {
      // shortcut: a range this process locks counts as free, without
      // checking other processes on it; SQLite only asks about ranges it
      // does not hold.
      return true;
    }
  }

  if (!detail::lockRange(file->owner, begin, end, type)) {
    return false;
  }
  detail::unlockRange(file->owner, begin, end);
  return true;
}
} // namespace rpcsx::host
