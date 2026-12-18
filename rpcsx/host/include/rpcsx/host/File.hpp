#pragma once

// Host files backing guest files and devices.
//
// Files are named by host descriptors: POSIX descriptors on Linux, C runtime
// descriptors on Windows. Functions that can fail return -1, nullptr or false
// and leave the reason in errno, so callers can keep converting errno to Orbis
// error codes the same way on every host.

#include <cstddef>
#include <cstdint>
#include <span>

namespace rpcsx::host {
// Whether a read or a write on `hostFd` would complete without blocking.
inline bool isReadReady(int hostFd);
inline bool isWriteReady(int hostFd);

enum OpenFlags : unsigned {
  kOpenReadOnly = 0,
  kOpenWriteOnly = 1,
  kOpenReadWrite = 2,
  kOpenAccessMask = 3,

  kOpenAppend = 1u << 2,
  kOpenNonBlock = 1u << 3,
  kOpenSync = 1u << 4,
  kOpenAsync = 1u << 5,
  kOpenTruncate = 1u << 6,
  kOpenCreate = 1u << 7,
  kOpenExclusive = 1u << 8,
  kOpenDirectory = 1u << 9,
};

// Opens `path` (UTF-8) with OpenFlags. Directories can be opened read-only.
// `mode` is the POSIX permission of a created file.
inline int openFile(const char *path, unsigned flags, unsigned mode = 0600);
inline bool closeFile(int hostFd);

struct IoVec {
  void *base;
  std::size_t size;
};

// Reads or writes the buffers in order, starting at `offset`. A negative offset
// uses (and advances) the current file position, for pipes and terminals.
// Returns the number of bytes transferred; it is short at the end of the file.
inline std::int64_t readFile(int hostFd, std::span<const IoVec> buffers,
                             std::int64_t offset);
inline std::int64_t writeFile(int hostFd, std::span<const IoVec> buffers,
                              std::int64_t offset);

inline std::int64_t readFile(int hostFd, void *data, std::size_t size,
                             std::int64_t offset = -1) {
  IoVec vec{data, size};
  return readFile(hostFd, std::span(&vec, 1), offset);
}

inline std::int64_t writeFile(int hostFd, const void *data, std::size_t size,
                              std::int64_t offset = -1) {
  IoVec vec{const_cast<void *>(data), size};
  return writeFile(hostFd, std::span(&vec, 1), offset);
}

inline bool truncateFile(int hostFd, std::uint64_t size);

// POSIX record locks, which the guest's SQLite relies on between processes.
// `type` is 0 (unlock), 1 (shared) or 2 (exclusive); `length` 0 means to the
// end of the file. A new lock replaces this descriptor's locks on the range.
// Never waits: returns false with errno EAGAIN when another process holds a
// conflicting lock.
inline bool lockFile(int hostFd, std::uint64_t offset, std::uint64_t length,
                     int type);
// Whether lockFile() would succeed, ignoring this descriptor's own locks.
inline bool canLockFile(int hostFd, std::uint64_t offset, std::uint64_t length,
                        int type);

// Creates the zero-filled memory object at `path` that guest memory, direct
// memory and similar areas are mapped from with mapFile(). It is a file of
// `size` bytes on Linux and a paging-file section on Windows, so it only
// supports mapFile(), truncateFile(), statFile() and closeFile(). Returns a
// host descriptor, or -1.
inline int createSharedMemory(const char *path, std::uint64_t size);

// Sends the standard output and error of this process to a new file at `path`.
inline bool redirectStandardOutput(const char *path);

struct FileTime {
  std::int64_t sec;
  std::int64_t nsec;
};

struct FileStat {
  std::uint64_t dev;
  std::uint64_t ino;
  std::uint32_t mode; // POSIX st_mode
  std::uint32_t nlink;
  std::uint32_t uid;
  std::uint32_t gid;
  std::uint64_t rdev;
  std::int64_t size;
  std::int64_t blocks;
  std::int64_t blockSize;
  FileTime accessTime;
  FileTime modifyTime;
  FileTime changeTime;
};

inline bool statFile(int hostFd, FileStat &result);

inline std::int64_t fileSize(int hostFd) {
  FileStat stat;
  return statFile(hostFd, stat) ? stat.size : -1;
}

// Maps `size` bytes of the file at `offset` with rx::mem::kProt* protection.
// With an `address` the mapping replaces what is there; without one the host
// picks the address. Returns the mapping, or nullptr.
inline void *mapFile(void *address, std::size_t size, int prot, bool shared,
                     int hostFd, std::uint64_t offset);
inline bool unmapFile(void *address, std::size_t size);
} // namespace rpcsx::host

#if defined(__linux__)
#include "rpcsx/host/linux/File.hpp"
#elif defined(_WIN32)
#include "rpcsx/host/windows/File.hpp"
#else
#error "rpcsx: host files are not implemented for this host OS"
#endif
