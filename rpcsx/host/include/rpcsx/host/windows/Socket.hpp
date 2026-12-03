#pragma once

// Windows implementation of rpcsx/host/Socket.hpp. Include that header instead.
//
// TODO(windows-port): Windows 10 has AF_UNIX stream sockets (afunix.h), but
// Winsock sockets are not C runtime descriptors, so they need their own handle
// type in the guest socket files. Until then guest AF_UNIX sockets are
// unconnected placeholders, as other socket families already are.

#include <cerrno>

namespace rpcsx::host {
inline constexpr bool kHasUnixSockets = false;

inline int createUnixSocket() {
  errno = ENOSYS;
  return -1;
}

inline bool createUnixSocketPair(int (&)[2]) {
  errno = ENOSYS;
  return false;
}

inline bool bindUnixSocket(int, const char *) {
  errno = ENOSYS;
  return false;
}

inline bool connectUnixSocket(int, const char *) {
  errno = ENOSYS;
  return false;
}

inline bool listenSocket(int, int) {
  errno = ENOSYS;
  return false;
}

inline int acceptSocket(int) {
  errno = ENOSYS;
  return -1;
}

inline std::int64_t receiveSocket(int, void *, std::size_t, int) {
  errno = ENOSYS;
  return -1;
}
} // namespace rpcsx::host
