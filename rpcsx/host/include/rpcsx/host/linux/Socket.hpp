#pragma once

// Linux implementation of rpcsx/host/Socket.hpp. Include that header instead.

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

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

namespace detail {
inline constexpr int kSendFlags = MSG_NOSIGNAL;

inline int toSocket(int hostFd) { return hostFd; }
inline void setErrnoFromSocket() {}

inline int prepareInetSocket(int socket, bool) {
  ::fcntl(socket, F_SETFL, ::fcntl(socket, F_GETFL) | O_NONBLOCK);
  return socket;
}

inline bool pollSocket(int hostFd, bool write, int timeoutMs) {
  pollfd entry{.fd = hostFd, .events = short(write ? POLLOUT : POLLIN)};
  return ::poll(&entry, 1, timeoutMs) > 0;
}

inline bool isSocket(int hostFd) {
  struct stat info{};
  return ::fstat(hostFd, &info) == 0 && S_ISSOCK(info.st_mode);
}

inline std::int64_t socketBytesAvailable(int hostFd) {
  int count = 0;
  return ::ioctl(hostFd, FIONREAD, &count) == 0 ? count : -1;
}
} // namespace detail

inline int createInetSocket(bool stream) {
  int fd = ::socket(AF_INET, stream ? SOCK_STREAM : SOCK_DGRAM, 0);
  return fd < 0 ? fd : detail::prepareInetSocket(fd, stream);
}

inline int takeSocketError(int hostFd) {
  int error = 0;
  socklen_t length = sizeof(error);
  ::getsockopt(hostFd, SOL_SOCKET, SO_ERROR, &error, &length);
  return error;
}
} // namespace rpcsx::host
