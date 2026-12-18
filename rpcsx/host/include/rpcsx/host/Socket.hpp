#pragma once

// Host Unix domain stream sockets, used for guest AF_UNIX sockets whose path
// lives on a host directory.
//
// Like rpcsx/host/File.hpp, failures return -1 or false with errno set.

#include <cstddef>
#include <cstdint>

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
} // namespace rpcsx::host

#if defined(__linux__)
#include "rpcsx/host/linux/Socket.hpp"
#elif defined(_WIN32)
#include "rpcsx/host/windows/Socket.hpp"
#else
#error "rpcsx: host sockets are not implemented for this host OS"
#endif
