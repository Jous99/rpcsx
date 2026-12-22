#pragma once

// Host Unix domain stream sockets, used for guest AF_UNIX sockets whose path
// lives on a host directory, and host IPv4 sockets for guest AF_INET ones.
//
// Like rpcsx/host/File.hpp, failures return -1 or false with errno set.

#include <cstddef>
#include <cstdint>
#include <optional>

namespace rpcsx::host {
// Creates an unbound AF_UNIX stream socket.
inline int createUnixSocket();

// Creates a pair of connected AF_UNIX stream sockets.
inline bool createUnixSocketPair(int (&fds)[2]);

// `path` is a host path (UTF-8). Fails with ENAMETOOLONG when it does not fit
// in a socket address.
inline bool bindUnixSocket(int hostFd, const char *path);
inline bool connectUnixSocket(int hostFd, const char *path);
inline bool listenSocket(int hostFd, int backlog);
inline int acceptSocket(int hostFd);
inline std::int64_t receiveSocket(int hostFd, void *data, std::size_t size,
                                  int flags);
// Host process id of the other end of a connected AF_UNIX socket, or -1.
inline std::int64_t getSocketPeerProcessId(int hostFd);

// Bytes waiting on a socket and whether the other end closed the connection;
// empty for descriptors that are not connected or datagram sockets.
struct SocketReadState {
  std::int64_t available = 0;
  bool closed = false;
};
inline std::optional<SocketReadState> socketReadState(int hostFd);

// IPv4 address and port, in network byte order.
struct InetAddress {
  std::uint32_t ip = 0;
  std::uint16_t port = 0;
};

// IPv4 sockets never block: calls that would fail with EWOULDBLOCK, and
// connectInetSocket() with EINPROGRESS.
inline int createInetSocket(bool stream);
inline bool bindInetSocket(int hostFd, InetAddress address);
inline bool connectInetSocket(int hostFd, InetAddress address);
inline int acceptInetSocket(int hostFd, InetAddress &from);
// `to` may be null on a connected socket.
inline std::int64_t sendInetSocket(int hostFd, const void *data,
                                   std::size_t size, const InetAddress *to);
inline std::int64_t receiveInetSocket(int hostFd, void *data, std::size_t size,
                                      bool peek, InetAddress &from);
// Address of the socket, or of the other end if `peer` is set.
inline bool getInetSocketName(int hostFd, bool peer, InetAddress &result);
// `how`: 0 receive, 1 send, 2 both.
inline bool shutdownSocket(int hostFd, int how);
// Waits until the socket is ready (or failed) for up to `timeoutMs`.
inline bool waitSocket(int hostFd, bool write, int timeoutMs);
// Returns and clears the pending error (an errno value) of the socket.
inline int takeSocketError(int hostFd);
// `level` and `name` are the host's.
inline bool setSocketOption(int hostFd, int level, int name, const void *value,
                            std::size_t size);
inline bool getSocketOption(int hostFd, int level, int name,
                            std::int32_t &value);
} // namespace rpcsx::host

#if defined(__linux__)
#include "rpcsx/host/linux/Socket.hpp"
#elif defined(_WIN32)
#include "rpcsx/host/windows/Socket.hpp"
#else
#error "rpcsx: host sockets are not implemented for this host OS"
#endif

// The calls both hosts have in common; the platform headers provide toSocket(),
// setErrnoFromSocket(), wrapSocket(), prepareInetSocket() and pollSocket().
namespace rpcsx::host {
namespace detail {
inline sockaddr_in toSockaddr(InetAddress address) {
  sockaddr_in result{};
  result.sin_family = AF_INET;
  result.sin_addr.s_addr = address.ip;
  result.sin_port = address.port;
  return result;
}

inline InetAddress fromSockaddr(const sockaddr_in &address) {
  return {.ip = address.sin_addr.s_addr, .port = address.sin_port};
}

template <typename T> T checkSocketResult(T result) {
  if (result < 0) {
    setErrnoFromSocket();
  }
  return result;
}
} // namespace detail

inline bool bindInetSocket(int hostFd, InetAddress address) {
  auto native = detail::toSockaddr(address);
  return detail::checkSocketResult(::bind(detail::toSocket(hostFd),
                                          reinterpret_cast<sockaddr *>(&native),
                                          sizeof(native))) == 0;
}

inline bool connectInetSocket(int hostFd, InetAddress address) {
  auto native = detail::toSockaddr(address);
  if (detail::checkSocketResult(::connect(
          detail::toSocket(hostFd), reinterpret_cast<sockaddr *>(&native),
          sizeof(native))) == 0) {
    return true;
  }
  if (errno == EWOULDBLOCK) { // Winsock's name for it
    errno = EINPROGRESS;
  }
  return false;
}

inline int acceptInetSocket(int hostFd, InetAddress &from) {
  sockaddr_in native{};
  socklen_t length = sizeof(native);
  auto socket = ::accept(detail::toSocket(hostFd),
                         reinterpret_cast<sockaddr *>(&native), &length);
  if (socket == static_cast<decltype(socket)>(-1)) {
    detail::setErrnoFromSocket();
    return -1;
  }
  from = detail::fromSockaddr(native);
  return detail::prepareInetSocket(socket, true);
}

inline std::int64_t sendInetSocket(int hostFd, const void *data,
                                   std::size_t size, const InetAddress *to) {
  sockaddr_in native{};
  if (to != nullptr) {
    native = detail::toSockaddr(*to);
  }
  return detail::checkSocketResult(static_cast<std::int64_t>(::sendto(
      detail::toSocket(hostFd), static_cast<const char *>(data),
      static_cast<int>(size), detail::kSendFlags,
      to == nullptr ? nullptr : reinterpret_cast<sockaddr *>(&native),
      to == nullptr ? 0 : sizeof(native))));
}

inline std::int64_t receiveInetSocket(int hostFd, void *data, std::size_t size,
                                      bool peek, InetAddress &from) {
  sockaddr_in native{};
  socklen_t length = sizeof(native);
  auto count = detail::checkSocketResult(static_cast<std::int64_t>(::recvfrom(
      detail::toSocket(hostFd), static_cast<char *>(data),
      static_cast<int>(size), peek ? MSG_PEEK : 0,
      reinterpret_cast<sockaddr *>(&native), &length)));
  if (count >= 0) {
    from = detail::fromSockaddr(native);
  }
  return count;
}

inline bool getInetSocketName(int hostFd, bool peer, InetAddress &result) {
  sockaddr_in native{};
  socklen_t length = sizeof(native);
  auto socket = detail::toSocket(hostFd);
  auto address = reinterpret_cast<sockaddr *>(&native);
  if (detail::checkSocketResult(
          peer ? ::getpeername(socket, address, &length)
               : ::getsockname(socket, address, &length)) != 0) {
    return false;
  }
  result = detail::fromSockaddr(native);
  return true;
}

inline bool shutdownSocket(int hostFd, int how) {
  return detail::checkSocketResult(
             ::shutdown(detail::toSocket(hostFd), how)) == 0;
}

inline bool setSocketOption(int hostFd, int level, int name, const void *value,
                            std::size_t size) {
  return detail::checkSocketResult(
             ::setsockopt(detail::toSocket(hostFd), level, name,
                          static_cast<const char *>(value),
                          static_cast<socklen_t>(size))) == 0;
}

inline bool getSocketOption(int hostFd, int level, int name,
                            std::int32_t &value) {
  value = 0;
  socklen_t length = sizeof(value);
  return detail::checkSocketResult(
             ::getsockopt(detail::toSocket(hostFd), level, name,
                          reinterpret_cast<char *>(&value), &length)) == 0;
}

inline bool waitSocket(int hostFd, bool write, int timeoutMs) {
  return detail::pollSocket(hostFd, write, timeoutMs);
}

inline std::optional<SocketReadState> socketReadState(int hostFd) {
  if (!detail::isSocket(hostFd)) {
    return {};
  }

  auto available = detail::socketBytesAvailable(hostFd);
  if (available < 0) {
    return {};
  }
  if (available > 0) {
    return SocketReadState{.available = available};
  }

  // Readable with nothing to read: the stream ended or failed, unless it is a
  // listening socket with a connection waiting.
  if (!detail::pollSocket(hostFd, false, 0)) {
    return SocketReadState{};
  }
  int type = 0;
  socklen_t length = sizeof(type);
  if (::getsockopt(detail::toSocket(hostFd), SOL_SOCKET, SO_TYPE,
                   reinterpret_cast<char *>(&type), &length) != 0 ||
      type != SOCK_STREAM) {
    return SocketReadState{};
  }
  int listening = 0;
  length = sizeof(listening);
  if (::getsockopt(detail::toSocket(hostFd), SOL_SOCKET, SO_ACCEPTCONN,
                   reinterpret_cast<char *>(&listening), &length) == 0 &&
      listening) {
    return SocketReadState{.available = 1};
  }
  return SocketReadState{.closed = true};
}
} // namespace rpcsx::host
