#pragma once

// Linux implementation of rpcsx/host/File.hpp. Include that header instead.

#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>
#include <vector>

namespace rpcsx::host {
inline bool isReadReady(int hostFd) {
  fd_set fds{};
  FD_SET(hostFd, &fds);
  timeval timeout{};
  if (::select(hostFd + 1, &fds, nullptr, nullptr, &timeout) < 0) {
    return false;
  }

  return FD_ISSET(hostFd, &fds);
}

inline bool isWriteReady(int hostFd) {
  fd_set fds{};
  FD_SET(hostFd, &fds);
  timeval timeout{};
  if (::select(hostFd + 1, nullptr, &fds, nullptr, &timeout) < 0) {
    return false;
  }

  return FD_ISSET(hostFd, &fds);
}

inline int openFile(const char *path, unsigned flags, unsigned mode) {
  int hostFlags = 0;
  switch (flags & kOpenAccessMask) {
  case kOpenWriteOnly:
    hostFlags = O_WRONLY;
    break;
  case kOpenReadWrite:
    hostFlags = O_RDWR;
    break;
  default:
    hostFlags = O_RDONLY;
    break;
  }

  if (flags & kOpenAppend) {
    hostFlags |= O_APPEND;
  }
  if (flags & kOpenNonBlock) {
    hostFlags |= O_NONBLOCK;
  }
  if (flags & kOpenSync) {
    hostFlags |= O_FSYNC;
  }
  if (flags & kOpenAsync) {
    hostFlags |= O_ASYNC;
  }
  if (flags & kOpenTruncate) {
    hostFlags |= O_TRUNC;
  }
  if (flags & kOpenCreate) {
    hostFlags |= O_CREAT;
  }
  if (flags & kOpenExclusive) {
    hostFlags |= O_EXCL;
  }
  if (flags & kOpenDirectory) {
    hostFlags |= O_DIRECTORY;
  }

  return ::open(path, hostFlags, mode);
}

inline bool closeFile(int hostFd) { return ::close(hostFd) == 0; }

namespace detail {
inline std::vector<iovec> toIovec(std::span<const IoVec> buffers) {
  std::vector<iovec> result;
  result.reserve(buffers.size());
  for (auto buffer : buffers) {
    result.push_back({.iov_base = buffer.base, .iov_len = buffer.size});
  }
  return result;
}
} // namespace detail

inline std::int64_t readFile(int hostFd, std::span<const IoVec> buffers,
                             std::int64_t offset) {
  auto vec = detail::toIovec(buffers);
  if (offset < 0) {
    return ::readv(hostFd, vec.data(), vec.size());
  }
  return ::preadv(hostFd, vec.data(), vec.size(), offset);
}

inline std::int64_t writeFile(int hostFd, std::span<const IoVec> buffers,
                              std::int64_t offset) {
  auto vec = detail::toIovec(buffers);
  if (offset < 0) {
    return ::writev(hostFd, vec.data(), vec.size());
  }
  return ::pwritev(hostFd, vec.data(), vec.size(), offset);
}

inline bool truncateFile(int hostFd, std::uint64_t size) {
  return ::ftruncate(hostFd, size) == 0;
}

inline int createSharedMemory(const char *path, std::uint64_t size) {
  int fd = ::open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) {
    return -1;
  }

  if (::ftruncate(fd, size) != 0) {
    int error = errno;
    ::close(fd);
    errno = error;
    return -1;
  }
  return fd;
}

inline bool redirectStandardOutput(const char *path) {
  int fd = ::open(path, O_CREAT | O_TRUNC | O_WRONLY, 0666);
  if (fd < 0) {
    return false;
  }

  ::dup2(fd, 1);
  ::dup2(fd, 2);
  ::close(fd);
  return true;
}

inline bool statFile(int hostFd, FileStat &result) {
  struct stat hostStat;
  if (::fstat(hostFd, &hostStat) != 0) {
    return false;
  }

  result = {
      .dev = hostStat.st_dev,
      .ino = hostStat.st_ino,
      .mode = hostStat.st_mode,
      .nlink = static_cast<std::uint32_t>(hostStat.st_nlink),
      .uid = hostStat.st_uid,
      .gid = hostStat.st_gid,
      .rdev = hostStat.st_rdev,
      .size = hostStat.st_size,
      .blocks = hostStat.st_blocks,
      .blockSize = hostStat.st_blksize,
      .accessTime = {hostStat.st_atim.tv_sec, hostStat.st_atim.tv_nsec},
      .modifyTime = {hostStat.st_mtim.tv_sec, hostStat.st_mtim.tv_nsec},
      .changeTime = {hostStat.st_ctim.tv_sec, hostStat.st_ctim.tv_nsec},
  };
  return true;
}

inline void *mapFile(void *address, std::size_t size, int prot, bool shared,
                     int hostFd, std::uint64_t offset) {
  int flags = shared ? MAP_SHARED : MAP_PRIVATE;
  if (address != nullptr) {
    flags |= MAP_FIXED;
  }

  auto result = ::mmap(address, size, prot, flags, hostFd, offset);
  return result == MAP_FAILED ? nullptr : result;
}

inline bool unmapFile(void *address, std::size_t size) {
  return ::munmap(address, size) == 0;
}
namespace detail {
inline bool fileLockCommand(int hostFd, int command, std::uint64_t offset,
                            std::uint64_t length, int &type) {
  struct flock lock{};
  lock.l_type = type == 0 ? F_UNLCK : type == 1 ? F_RDLCK : F_WRLCK;
  lock.l_whence = SEEK_SET;
  lock.l_start = static_cast<off_t>(offset);
  lock.l_len = static_cast<off_t>(length);
  if (::fcntl(hostFd, command, &lock) != 0) {
    return false;
  }
  type = lock.l_type == F_UNLCK ? 0 : lock.l_type == F_RDLCK ? 1 : 2;
  return true;
}
} // namespace detail

inline bool lockFile(int hostFd, std::uint64_t offset, std::uint64_t length,
                     int type) {
  if (detail::fileLockCommand(hostFd, F_SETLK, offset, length, type)) {
    return true;
  }
  if (errno == EACCES) {
    errno = EAGAIN;
  }
  return false;
}

inline bool canLockFile(int hostFd, std::uint64_t offset, std::uint64_t length,
                        int type) {
  return detail::fileLockCommand(hostFd, F_GETLK, offset, length, type) &&
         type == 0;
}
} // namespace rpcsx::host
