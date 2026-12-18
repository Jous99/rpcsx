#pragma once

// Linux implementation of rpcsx/host/Socket.hpp. Include that header instead.

#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>

namespace rpcsx::host {
inline constexpr bool kHasUnixSockets = true;

inline int createUnixSocket() { return ::socket(AF_UNIX, SOCK_STREAM, 0); }

inline bool createUnixSocketPair(int (&fds)[2]) {
  return ::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0;
}

namespace detail {
inline bool toUnixAddress(const char *path, sockaddr_un &result) {
  result = {.sun_family = AF_UNIX};
  if (std::strlen(path) >= sizeof(result.sun_path)) {
    errno = ENAMETOOLONG;
    return false;
  }

  std::strncpy(result.sun_path, path, sizeof(result.sun_path));
  return true;
}
} // namespace detail

inline bool bindUnixSocket(int hostFd, const char *path) {
  sockaddr_un address;
  return detail::toUnixAddress(path, address) &&
         ::bind(hostFd, reinterpret_cast<sockaddr *>(&address),
                sizeof(address)) == 0;
}

inline bool connectUnixSocket(int hostFd, const char *path) {
  sockaddr_un address;
  return detail::toUnixAddress(path, address) &&
         ::connect(hostFd, reinterpret_cast<sockaddr *>(&address),
                   sizeof(address)) == 0;
}

inline bool listenSocket(int hostFd, int backlog) {
  return ::listen(hostFd, backlog) == 0;
}

inline int acceptSocket(int hostFd) {
  sockaddr_un address{.sun_family = AF_UNIX};
  socklen_t length = sizeof(address);
  return ::accept(hostFd, reinterpret_cast<sockaddr *>(&address), &length);
}

inline std::int64_t receiveSocket(int hostFd, void *data, std::size_t size,
                                  int flags) {
  return ::recvfrom(hostFd, data, size, flags, nullptr, nullptr);
}

inline std::int64_t getSocketPeerProcessId(int hostFd) {
  ucred credentials{};
  socklen_t size = sizeof(credentials);
  if (::getsockopt(hostFd, SOL_SOCKET, SO_PEERCRED, &credentials, &size) != 0) {
    return -1;
  }
  return credentials.pid;
}
} // namespace rpcsx::host
