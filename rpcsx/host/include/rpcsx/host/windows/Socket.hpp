#pragma once

// Windows implementation of rpcsx/host/Socket.hpp. Include that header instead.
//
// Windows 10 has AF_UNIX stream sockets (afunix.h). They are created without
// WSA_FLAG_OVERLAPPED and wrapped in C runtime descriptors, so ReadFile and
// WriteFile (rpcsx/host/File.hpp) work on them as on any other descriptor,
// and they are handed to other host processes like files.

#include "rpcsx/host/File.hpp"
#include <winsock2.h>
#include <afunix.h>
#include <mstcpip.h>
#include <ws2tcpip.h>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace rpcsx::host {
inline constexpr bool kHasUnixSockets = true;

namespace detail {
inline int errnoFromWinsock(int error) {
  switch (error) {
  case WSAEINTR:
    return EINTR;
  case WSAEBADF:
  case WSAENOTSOCK:
    return EBADF;
  case WSAEACCES:
    return EACCES;
  case WSAEFAULT:
    return EFAULT;
  case WSAEINVAL:
    return EINVAL;
  case WSAEMFILE:
    return EMFILE;
  case WSAEWOULDBLOCK:
    return EWOULDBLOCK;
  case WSAEINPROGRESS:
    return EINPROGRESS;
  case WSAEALREADY:
    return EALREADY;
  case WSAEMSGSIZE:
    return EMSGSIZE;
  case WSAEOPNOTSUPP:
    return EOPNOTSUPP;
  case WSAEAFNOSUPPORT:
    return EAFNOSUPPORT;
  case WSAEADDRINUSE:
    return EADDRINUSE;
  case WSAEADDRNOTAVAIL:
    return EADDRNOTAVAIL;
  case WSAENETDOWN:
    return ENETDOWN;
  case WSAECONNABORTED:
    return ECONNABORTED;
  case WSAECONNRESET:
    return ECONNRESET;
  case WSAENOBUFS:
    return ENOBUFS;
  case WSAEISCONN:
    return EISCONN;
  case WSAENOTCONN:
    return ENOTCONN;
  case WSAETIMEDOUT:
    return ETIMEDOUT;
  case WSAECONNREFUSED:
    return ECONNREFUSED;
  case WSAENAMETOOLONG:
    return ENAMETOOLONG;
  case WSAESHUTDOWN:
    return EPIPE;
  case WSAENETUNREACH:
    return ENETUNREACH;
  case WSAENETRESET:
    return ENETRESET;
  case WSAEHOSTUNREACH:
  case WSAEHOSTDOWN:
    return EHOSTUNREACH;
  case WSAEDESTADDRREQ:
    return EDESTADDRREQ;
  case WSAENOPROTOOPT:
    return ENOPROTOOPT;
  case WSAEPROTONOSUPPORT:
    return EPROTONOSUPPORT;
  default:
    return EIO;
  }
}

inline void setErrnoFromWinsock() { errno = errnoFromWinsock(WSAGetLastError()); }

inline SOCKET toSocket(int hostFd) {
  // Sockets of a forked process come from its parent.
  startWinsock();
  return reinterpret_cast<SOCKET>(osHandle(hostFd));
}

inline SOCKET openUnixSocket() {
  if (!startWinsock()) {
    errno = ENOSYS;
    return INVALID_SOCKET;
  }

  // Not overlapped, so that ReadFile and WriteFile wait for the data.
  auto socket = WSASocketW(AF_UNIX, SOCK_STREAM, 0, nullptr, 0, 0);
  if (socket == INVALID_SOCKET) {
    setErrnoFromWinsock();
  }
  return socket;
}

inline int wrapSocket(SOCKET socket) {
  int fd = _open_osfhandle(static_cast<intptr_t>(socket), _O_BINARY | _O_RDWR);
  if (fd < 0) {
    closesocket(socket);
    errno = EMFILE;
  }
  return fd;
}

inline bool toUnixAddress(const char *path, sockaddr_un &result) {
  result = {};
  result.sun_family = AF_UNIX;
  if (std::strlen(path) >= sizeof(result.sun_path)) {
    errno = ENAMETOOLONG;
    return false;
  }

  std::strncpy(result.sun_path, path, sizeof(result.sun_path));
  return true;
}
} // namespace detail

inline int createUnixSocket() {
  auto socket = detail::openUnixSocket();
  if (socket == INVALID_SOCKET) {
    return -1;
  }
  return detail::wrapSocket(socket);
}

// Winsock has no socketpair(): the pair is connected through a listening
// socket bound to a temporary path, which is removed right away.
inline bool createUnixSocketPair(int (&fds)[2]) {
  static std::atomic<unsigned> counter{0};

  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  char directory[MAX_PATH + 1];
  auto length = GetTempPathA(sizeof(directory), directory);
  if (length == 0 || length >= sizeof(directory)) {
    std::strcpy(directory, ".\\");
  }
  int written = std::snprintf(address.sun_path, sizeof(address.sun_path),
                              "%srpcsx-%lu-%u.sock", directory,
                              static_cast<unsigned long>(GetCurrentProcessId()),
                              counter.fetch_add(1));
  if (written < 0 || static_cast<std::size_t>(written) >=
                         sizeof(address.sun_path)) {
    // A long temporary directory: fall back to the current one.
    std::snprintf(address.sun_path, sizeof(address.sun_path),
                  "rpcsx-%lu-%u.sock",
                  static_cast<unsigned long>(GetCurrentProcessId()),
                  counter.fetch_add(1));
  }
  DeleteFileA(address.sun_path);

  auto listener = detail::openUnixSocket();
  if (listener == INVALID_SOCKET) {
    return false;
  }

  SOCKET client = INVALID_SOCKET;
  SOCKET server = INVALID_SOCKET;
  bool ok = false;

  if (::bind(listener, reinterpret_cast<sockaddr *>(&address),
             sizeof(address)) == 0 &&
      ::listen(listener, 1) == 0) {
    client = detail::openUnixSocket();
    if (client != INVALID_SOCKET &&
        ::connect(client, reinterpret_cast<sockaddr *>(&address),
                  sizeof(address)) == 0) {
      server = ::accept(listener, nullptr, nullptr);
      ok = server != INVALID_SOCKET;
    }
  }

  if (!ok) {
    detail::setErrnoFromWinsock();
  }

  closesocket(listener);
  DeleteFileA(address.sun_path);

  if (!ok) {
    if (client != INVALID_SOCKET) {
      closesocket(client);
    }
    return false;
  }

  fds[0] = detail::wrapSocket(client);
  if (fds[0] < 0) {
    closesocket(server);
    return false;
  }
  fds[1] = detail::wrapSocket(server);
  if (fds[1] < 0) {
    _close(fds[0]);
    return false;
  }
  return true;
}

inline bool bindUnixSocket(int hostFd, const char *path) {
  sockaddr_un address;
  if (!detail::toUnixAddress(path, address)) {
    return false;
  }
  if (::bind(detail::toSocket(hostFd), reinterpret_cast<sockaddr *>(&address),
             sizeof(address)) != 0) {
    detail::setErrnoFromWinsock();
    return false;
  }
  return true;
}

inline bool connectUnixSocket(int hostFd, const char *path) {
  sockaddr_un address;
  if (!detail::toUnixAddress(path, address)) {
    return false;
  }
  if (::connect(detail::toSocket(hostFd),
                reinterpret_cast<sockaddr *>(&address),
                sizeof(address)) != 0) {
    detail::setErrnoFromWinsock();
    return false;
  }
  return true;
}

inline bool listenSocket(int hostFd, int backlog) {
  if (::listen(detail::toSocket(hostFd), backlog) != 0) {
    detail::setErrnoFromWinsock();
    return false;
  }
  return true;
}

inline int acceptSocket(int hostFd) {
  auto socket = ::accept(detail::toSocket(hostFd), nullptr, nullptr);
  if (socket == INVALID_SOCKET) {
    detail::setErrnoFromWinsock();
    return -1;
  }
  return detail::wrapSocket(socket);
}

inline std::int64_t receiveSocket(int hostFd, void *data, std::size_t size,
                                  int flags) {
  // The guest passes FreeBSD flags: MSG_PEEK (0x2) is the same, MSG_WAITALL
  // is 0x40 there. Other flags (MSG_DONTWAIT, ...) have no Winsock
  // counterpart.
  int hostFlags = 0;
  if (flags & 0x2) {
    hostFlags |= MSG_PEEK;
  }
  if (flags & 0x40) {
    hostFlags |= MSG_WAITALL;
  }

  auto count = ::recv(detail::toSocket(hostFd), static_cast<char *>(data),
                      static_cast<int>(std::min<std::size_t>(size, INT32_MAX)),
                      hostFlags);
  if (count == SOCKET_ERROR) {
    detail::setErrnoFromWinsock();
    return -1;
  }
  return count;
}

inline std::int64_t getSocketPeerProcessId(int hostFd) {
  ULONG pid = 0;
  DWORD size = 0;
  if (::WSAIoctl(detail::toSocket(hostFd), SIO_AF_UNIX_GETPEERPID, nullptr, 0,
                 &pid, sizeof(pid), &size, nullptr, nullptr) != 0) {
    return -1;
  }
  return pid;
}

namespace detail {
inline constexpr int kSendFlags = 0;

inline void setErrnoFromSocket() { setErrnoFromWinsock(); }

inline int prepareInetSocket(SOCKET socket, bool stream) {
  u_long nonBlocking = 1;
  ioctlsocket(socket, FIONBIO, &nonBlocking);
  if (!stream) {
    // Otherwise an ICMP "port unreachable" makes later receives fail, which
    // does not happen to unconnected sockets on the guest.
    BOOL report = FALSE;
    DWORD size = 0;
    constexpr DWORD kUdpConnReset = _WSAIOW(IOC_VENDOR, 12);
    WSAIoctl(socket, kUdpConnReset, &report, sizeof(report), nullptr, 0,
             &size, nullptr, nullptr);
  }
  return wrapSocket(socket);
}

inline bool pollSocket(int hostFd, bool write, int timeoutMs) {
  WSAPOLLFD entry{};
  entry.fd = toSocket(hostFd);
  entry.events = write ? POLLWRNORM : POLLRDNORM;
  return WSAPoll(&entry, 1, timeoutMs) > 0;
}

inline bool isSocket(int hostFd) {
  if (hostFd >= kSharedMemoryFdBase) {
    return false;
  }
  int type = 0;
  int length = sizeof(type);
  return ::getsockopt(toSocket(hostFd), SOL_SOCKET, SO_TYPE,
                      reinterpret_cast<char *>(&type), &length) == 0;
}

inline std::int64_t socketBytesAvailable(int hostFd) {
  u_long count = 0;
  return ioctlsocket(toSocket(hostFd), FIONREAD, &count) == 0
             ? std::int64_t(count)
             : -1;
}
} // namespace detail

inline int createInetSocket(bool stream) {
  if (!detail::startWinsock()) {
    errno = ENOSYS;
    return -1;
  }
  auto socket = WSASocketW(AF_INET, stream ? SOCK_STREAM : SOCK_DGRAM, 0,
                           nullptr, 0, WSA_FLAG_OVERLAPPED);
  if (socket == INVALID_SOCKET) {
    detail::setErrnoFromWinsock();
    return -1;
  }
  return detail::prepareInetSocket(socket, stream);
}

inline int takeSocketError(int hostFd) {
  int error = 0;
  int length = sizeof(error);
  ::getsockopt(detail::toSocket(hostFd), SOL_SOCKET, SO_ERROR,
               reinterpret_cast<char *>(&error), &length);
  return error == 0 ? 0 : detail::errnoFromWinsock(error);
}
} // namespace rpcsx::host
