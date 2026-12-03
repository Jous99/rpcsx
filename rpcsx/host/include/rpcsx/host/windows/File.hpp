#pragma once

// Windows implementation of rpcsx/host/File.hpp. Include that header instead.
//
// Descriptors are C runtime descriptors wrapping Win32 file handles, so the
// standard streams (0, 1, 2) work as they do on Linux. Files are opened with
// full sharing so they can be renamed or deleted while open, as on POSIX.

#include "rpcsx/host/windows/Windows.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <string>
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

inline HANDLE osHandle(int hostFd) {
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

// TODO(windows-port): report readiness for pipes and sockets once they are
// ported; until then kqueue filters on host files stay idle.
inline bool isReadReady(int) { return false; }
inline bool isWriteReady(int) { return false; }

inline int openFile(const char *path, unsigned flags, unsigned mode) {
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

inline bool closeFile(int hostFd) { return _close(hostFd) == 0; }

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

inline bool truncateFile(int hostFd, std::uint64_t size) {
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
  return true;
}

inline bool statFile(int hostFd, FileStat &result) {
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

inline void *mapFile(void *address, std::size_t size, int prot, bool shared,
                     int hostFd, std::uint64_t offset) {
  if (address != nullptr) {
    // TODO(windows-port): mapping over reserved guest memory needs
    // placeholder views (VirtualAlloc2 + MapViewOfFile3).
    static bool reported = false;
    if (!reported) {
      reported = true;
      std::fputs("rpcsx: mapping guest memory at a fixed address is not "
                 "implemented on Windows yet (see the Windows port roadmap in "
                 "README.md)\n",
                 stderr);
    }
    errno = ENOSYS;
    return nullptr;
  }

  auto handle = detail::osHandle(hostFd);
  if (handle == INVALID_HANDLE_VALUE) {
    errno = EBADF;
    return nullptr;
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

inline bool unmapFile(void *address, std::size_t) {
  if (!UnmapViewOfFile(address)) {
    detail::setErrnoFromLastError();
    return false;
  }
  return true;
}
} // namespace rpcsx::host
