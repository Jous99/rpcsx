// IPv4 sockets of the guest on top of host sockets.
//
// The guest shares the address of the host, so what it binds and what it
// reports to others is true on the local network. DHCP is answered here with
// the host's configuration. Names of PSN servers do not resolve, except the
// one of the connection test, which leads to serveWeb() (see inet-packets.hpp).

#include "inet-socket.hpp"
#include "inet-packets.hpp"
#include "orbis/netevent.hpp"
#include "io-device.hpp"
#include "orbis/SocketAddress.hpp"
#include "orbis/thread/Process.hpp"
#include "orbis/thread/Thread.hpp"
#include "orbis/uio.hpp"
#include "orbis/utils/Logs.hpp"
#include "rpcsx/host/File.hpp"
#include "rpcsx/host/Network.hpp"
#include "rpcsx/host/Socket.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

using rpcsx::host::InetAddress;

namespace orbis {
struct msghdr {
  ptr<void> name;
  uint32_t namelen;
  ptr<IoVec> iov;
  sint iovlen;
  ptr<void> control;
  uint32_t controllen;
  sint flags;
};
static_assert(sizeof(msghdr) == 48);
} // namespace orbis

namespace {
constexpr int kStream = 1;
constexpr int kAfInet = 2;

constexpr int kMsgPeek = 0x2;
constexpr int kMsgTrunc = 0x10;
constexpr int kMsgWaitAll = 0x40;
constexpr int kMsgDontWait = 0x80;

constexpr int kSolSocket = 0xffff;
constexpr int kSoSendTimeout = 0x1005;
constexpr int kSoReceiveTimeout = 0x1006;
constexpr int kSoError = 0x1007;
constexpr int kSoType = 0x1008;
// Sony's additions; libSceNet uses these timeouts and not the BSD ones.
constexpr int kSoSceSendTimeout = 0x1105;
constexpr int kSoSceReceiveTimeout = 0x1106;
constexpr int kSoSceAcceptTimeout = 0x1107;
constexpr int kSoSceConnectTimeout = 0x1108;
constexpr int kSoNonBlocking = 0x1200;
constexpr int kIpReceiveInterface = 20; // level 0

constexpr std::size_t kMaxPacket = 0x10000;
constexpr std::uint32_t kLoopback = std::endian::native == std::endian::little
                                        ? 0x0100007f
                                        : 0x7f000001;

constexpr std::uint16_t toNetwork(std::uint16_t value) {
  return std::endian::native == std::endian::little ? std::byteswap(value)
                                                    : value;
}

struct InetSocket : SocketFile {
  std::atomic<bool> nonBlocking{false};
  std::atomic<bool> dhcpClient{false};
  std::atomic<std::uint32_t> aborts{0};
  // Waits netabort() ends although they start later: 1 receives, 2 sends.
  std::atomic<int> abortNext{0};
  // Microseconds; 0 waits forever.
  std::atomic<std::uint64_t> sendTimeout{0};
  std::atomic<std::uint64_t> receiveTimeout{0};
  std::atomic<std::uint64_t> acceptTimeout{0};
  std::atomic<std::uint64_t> connectTimeout{0};

  bool isStream() const { return type == kStream; }
  bool blocks(int flags) const {
    return !nonBlocking && !noBlock() && (flags & kMsgDontWait) == 0;
  }
};

InetSocket *toInet(orbis::File *file) {
  return static_cast<InetSocket *>(file);
}

bool wouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN; }

orbis::ErrorCode readAddress(InetAddress &result, orbis::ptr<const void> from,
                             std::size_t size) {
  std::uint8_t raw[8];
  if (size < sizeof(raw)) {
    return orbis::ErrorCode::INVAL;
  }
  ORBIS_RET_ON_ERROR(orbis::ureadRaw(raw, from, sizeof(raw)));
  if (raw[1] != kAfInet) {
    return orbis::ErrorCode::AFNOSUPPORT;
  }
  std::memcpy(&result.port, raw + 2, 2);
  std::memcpy(&result.ip, raw + 4, 4);
  return {};
}

orbis::ErrorCode writeAddress(InetAddress address, orbis::ptr<void> to,
                              orbis::uint32_t &size) {
  std::uint8_t raw[16]{sizeof(raw), kAfInet};
  std::memcpy(raw + 2, &address.port, 2);
  std::memcpy(raw + 4, &address.ip, 4);
  auto count = std::min<std::size_t>(size, sizeof(raw));
  size = sizeof(raw);
  return orbis::uwriteRaw(to, raw, count);
}

orbis::ErrorCode writeAddress(InetAddress address, orbis::ptr<void> to,
                              orbis::ptr<orbis::uint32_t> sizePtr) {
  if (to == nullptr || sizePtr == nullptr) {
    return {};
  }
  orbis::uint32_t size = 0;
  ORBIS_RET_ON_ERROR(orbis::uread(size, sizePtr));
  ORBIS_RET_ON_ERROR(writeAddress(address, to, size));
  return orbis::uwrite(sizePtr, size);
}

// Waits for up to `timeout` microseconds (0: forever).
//
// shortcut: the wait is polled in slices, because the host's socket wait
// cannot be woken. Between slices the thread takes its pending interrupts
// (Mono's garbage collector suspends every thread and waits for them) and
// notices netabort(). Wait on an event object if the wakeups ever show up in
// a profile.
orbis::ErrorCode waitReady(InetSocket *socket, bool write,
                           std::uint64_t timeout) {
  constexpr int kSliceMs = 5;
  auto start = std::chrono::steady_clock::now();
  auto aborts = socket->aborts.load();

  while (true) {
    {
      orbis::scoped_unblock_now unblock;
      if (rpcsx::host::waitSocket(socket->hostFd, write, kSliceMs)) {
        return {};
      }
    }
    int direction = write ? 2 : 1;
    if (socket->aborts != aborts ||
        (socket->abortNext.fetch_and(~direction) & direction) != 0) {
      return orbis::ErrorCode::NETABORT;
    }
    if (timeout != 0 && std::chrono::steady_clock::now() - start >=
                            std::chrono::microseconds(timeout)) {
      return orbis::ErrorCode::AGAIN;
    }
  }
}

orbis::ErrorCode readVectors(std::vector<orbis::IoVec> &result,
                             const orbis::msghdr &message) {
  if (message.iovlen < 0 || message.iovlen > 1024) {
    return orbis::ErrorCode::MSGSIZE;
  }
  result.resize(message.iovlen);
  return orbis::ureadRaw(result.data(), message.iov,
                         result.size() * sizeof(orbis::IoVec));
}

// Copies between a buffer and the part of `vectors` that starts at `offset`.
template <typename Copy>
orbis::ErrorCode copyVectors(std::span<const orbis::IoVec> vectors,
                             std::size_t offset, std::size_t size, Copy copy) {
  std::size_t done = 0;
  for (auto &vector : vectors) {
    if (done == size) {
      break;
    }
    if (offset >= vector.len) {
      offset -= vector.len;
      continue;
    }
    auto count = std::min<std::size_t>(vector.len - offset, size - done);
    ORBIS_RET_ON_ERROR(
        copy(static_cast<std::byte *>(vector.base) + offset, done, count));
    done += count;
    offset = 0;
  }
  return {};
}

std::size_t vectorsSize(std::span<const orbis::IoVec> vectors) {
  std::size_t result = 0;
  for (auto &vector : vectors) {
    result += vector.len;
  }
  return result;
}

void answerDhcp(InetSocket *socket, std::span<const std::uint8_t> request) {
  auto network = rpcsx::host::getNetworkInfo();
  InetAddress self;
  if (!network ||
      !rpcsx::host::getInetSocketName(socket->hostFd, false, self)) {
    return;
  }
  auto reply =
      inet::makeDhcpReply(request, {.address = network->address,
                                    .netmask = network->netmask,
                                    .gateway = network->gateway,
                                    .dns = {network->dns[0], network->dns[1]}});
  if (!reply.empty()) {
    ORBIS_LOG_WARNING("dhcp: answering the guest", int(reply[242]));
    rpcsx::host::sendInetSocket(socket->hostFd, reply.data(), reply.size(),
                                &self);
  }
}

// Answers web requests one at a time, for as long as the process runs.
void serveWeb(int listener) {
  while (true) {
    InetAddress from;
    if (!rpcsx::host::waitSocket(listener, false, 1000)) {
      continue;
    }
    int client = rpcsx::host::acceptInetSocket(listener, from);
    if (client < 0) {
      continue;
    }
    std::string request;
    char buffer[1024];
    while (request.size() < 16 * 1024 &&
           !request.contains("\r\n\r\n") &&
           rpcsx::host::waitSocket(client, false, 5000)) {
      auto count = rpcsx::host::receiveInetSocket(client, buffer,
                                                  sizeof(buffer), false, from);
      if (count <= 0) {
        break;
      }
      request.append(buffer, count);
    }
    ORBIS_LOG_WARNING("web: answering the guest",
                      request.substr(0, request.find('\r')));
    auto reply = inet::makeWebReply(!request.starts_with("HEAD "));
    rpcsx::host::sendInetSocket(client, reply.data(), reply.size(), nullptr);
    rpcsx::host::shutdownSocket(client, 1);
    rpcsx::host::waitSocket(client, false, 1000); // the guest closes first
    rpcsx::host::closeFile(client);
  }
}

// Loopback address of this process's web server; port 0 if it cannot start.
InetAddress localWebServer() {
  static const InetAddress address = [] {
    InetAddress result{.ip = kLoopback, .port = 0};
    int listener = rpcsx::host::createInetSocket(true);
    if (listener < 0 || !rpcsx::host::bindInetSocket(listener, result) ||
        !rpcsx::host::listenSocket(listener, 8) ||
        !rpcsx::host::getInetSocketName(listener, false, result)) {
      return InetAddress{};
    }
    std::thread(serveWeb, listener).detach();
    return result;
  }();
  return address;
}

orbis::ErrorCode sendVectors(InetSocket *socket,
                             std::span<const orbis::IoVec> vectors, int flags,
                             const InetAddress *to, std::size_t &sent) {
  auto total = vectorsSize(vectors);
  if (!socket->isStream() && total > kMaxPacket) {
    return orbis::ErrorCode::MSGSIZE;
  }

  std::vector<std::uint8_t> buffer(std::min(total, kMaxPacket));
  sent = 0;
  do {
    auto size = std::min(total - sent, buffer.size());
    ORBIS_RET_ON_ERROR(copyVectors(
        vectors, sent, size,
        [&](std::byte *guest, std::size_t at, std::size_t count) {
          return orbis::ureadRaw(buffer.data() + at, guest, count);
        }));

    if (socket->dhcpClient && to != nullptr && to->port == toNetwork(67)) {
      answerDhcp(socket, {buffer.data(), size});
      sent = size;
      return {};
    }

    auto count = rpcsx::host::sendInetSocket(socket->hostFd, buffer.data(),
                                             size, to);
    if (count >= 0) {
      sent += count;
      continue;
    }

    auto error = orbis::ErrorCode::AGAIN;
    if (!wouldBlock()) {
      error = convertErrno();
    } else if (socket->blocks(flags)) {
      error = waitReady(socket, true, socket->sendTimeout);
      if (error == orbis::ErrorCode{}) {
        continue;
      }
    }
    // What was sent counts; the next call reports the error.
    return sent != 0 ? orbis::ErrorCode{} : error;
  } while (sent < total);
  return {};
}

orbis::ErrorCode receiveVectors(InetSocket *socket,
                                std::span<const orbis::IoVec> vectors,
                                int flags, InetAddress &from,
                                std::size_t &received, bool &truncated) {
  auto total = vectorsSize(vectors);
  bool peek = (flags & kMsgPeek) != 0;
  bool all = socket->isStream() && !peek && (flags & kMsgWaitAll) != 0;
  std::vector<std::uint8_t> buffer(
      socket->isStream() ? std::min(total, kMaxPacket) : kMaxPacket);
  received = 0;
  truncated = false;

  if (socket->isStream() && total == 0) {
    return {};
  }

  while (true) {
    auto count = rpcsx::host::receiveInetSocket(
        socket->hostFd, buffer.data(),
        socket->isStream() ? std::min(total - received, buffer.size())
                           : buffer.size(),
        peek, from);
    if (count < 0) {
      // Winsock fails on a UDP socket with no port yet; the guest just waits.
      bool unbound = !socket->isStream() && errno == EINVAL;
      auto error = orbis::ErrorCode::AGAIN;
      if (!wouldBlock() && !unbound) {
        error = convertErrno();
      } else if (socket->blocks(flags)) {
        error = waitReady(socket, false, socket->receiveTimeout);
        if (error == orbis::ErrorCode{}) {
          continue;
        }
      }
      return received != 0 ? orbis::ErrorCode{} : error;
    }

    std::size_t size = count;
    if (!socket->isStream()) {
      if (from.port == toNetwork(53)) {
        std::string name;
        size = inet::filterDnsReply({buffer.data(), size}, name);
        if (!name.empty()) {
          ORBIS_LOG_WARNING("dns: blocked a PSN name", socket->name, name,
                            inet::isLocalHost(name));
        }
      }
      if (socket->dhcpClient) {
        if (auto network = rpcsx::host::getNetworkInfo()) {
          from = {.ip = network->gateway != 0 ? network->gateway
                                              : network->address,
                  .port = toNetwork(67)};
        }
      }
      truncated = size > total;
      size = std::min(size, total);
    }

    ORBIS_RET_ON_ERROR(copyVectors(
        vectors, received, size,
        [&](std::byte *guest, std::size_t at, std::size_t bytes) {
          return orbis::uwriteRaw(guest, buffer.data() + at, bytes);
        }));
    received += size;
    if (!all || size == 0 || received == total) {
      return {};
    }
  }
}

rx::Ref<orbis::File> wrapInetSocket(int hostFd, orbis::kstring name, int type,
                                    int prot);

orbis::ErrorCode inet_ioctl(orbis::File *file, std::uint64_t request,
                            void *argp, orbis::Thread *thread) {
  auto socket = toInet(file);
  switch (request) {
  case 0x8004667e: { // FIONBIO
    orbis::sint value = 0;
    ORBIS_RET_ON_ERROR(orbis::uread(value, orbis::ptr<orbis::sint>(argp)));
    socket->nonBlocking = value != 0;
    return {};
  }
  case 0x4004667f: { // FIONREAD
    auto state = rpcsx::host::socketReadState(socket->hostFd);
    return orbis::uwrite(orbis::ptr<orbis::sint>(argp),
                         orbis::sint(state ? state->available : 0));
  }
  }
  return socketIoctl(file, request, argp, thread);
}

// shortcut: read() holds the file lock while it waits, so a write() from
// another thread waits too, and sys_read reports EAGAIN as end of file.
// libSceNet uses recvfrom/sendto; fix sys_read when a program needs it.
orbis::ErrorCode inet_read(orbis::File *file, orbis::Uio *uio,
                           orbis::Thread *) {
  InetAddress from;
  std::size_t received = 0;
  bool truncated = false;
  auto error = receiveVectors(toInet(file), {uio->iov, uio->iovcnt}, 0, from,
                              received, truncated);
  uio->offset += received;
  return error;
}

orbis::ErrorCode inet_write(orbis::File *file, orbis::Uio *uio,
                            orbis::Thread *) {
  std::size_t sent = 0;
  auto error =
      sendVectors(toInet(file), {uio->iov, uio->iovcnt}, 0, nullptr, sent);
  uio->offset += sent;
  return error;
}

orbis::ErrorCode inet_poll(orbis::File *file, std::uint32_t events,
                           orbis::Thread *) {
  // FreeBSD's POLLIN (1) and POLLOUT (4).
  if (((events & 1) && rpcsx::host::waitSocket(file->hostFd, false, 0)) ||
      ((events & 4) && rpcsx::host::waitSocket(file->hostFd, true, 0))) {
    return {};
  }
  return orbis::ErrorCode::AGAIN;
}

orbis::ErrorCode inet_bind(orbis::File *file, orbis::SocketAddress *address,
                           std::size_t addressLen, orbis::Thread *) {
  auto socket = toInet(file);
  InetAddress target;
  ORBIS_RET_ON_ERROR(readAddress(target, address, addressLen));

  bool dhcp = !socket->isStream() && target.port == toNetwork(68);
  if (dhcp) {
    // The host has its own DHCP client on this port; see answerDhcp().
    target = {.ip = kLoopback, .port = 0};
  }
  if (!rpcsx::host::bindInetSocket(socket->hostFd, target)) {
    auto error = convertErrno();
    ORBIS_LOG_ERROR(__FUNCTION__, socket->name, int(toNetwork(target.port)),
                    error);
    return error;
  }
  socket->dhcpClient = dhcp;
  return {};
}

orbis::ErrorCode inet_listen(orbis::File *file, int backlog, orbis::Thread *) {
  if (!rpcsx::host::listenSocket(file->hostFd, backlog)) {
    return convertErrno();
  }
  return {};
}

orbis::ErrorCode inet_accept(orbis::File *file, orbis::SocketAddress *address,
                             std::uint32_t *addressLen,
                             orbis::Thread *thread) {
  auto socket = toInet(file);
  InetAddress from;
  int fd;
  while ((fd = rpcsx::host::acceptInetSocket(socket->hostFd, from)) < 0) {
    if (!wouldBlock()) {
      return convertErrno();
    }
    if (!socket->blocks(0)) {
      return orbis::ErrorCode::AGAIN;
    }
    ORBIS_RET_ON_ERROR(waitReady(socket, false, socket->acceptTimeout));
  }

  auto accepted = wrapInetSocket(fd, socket->name, socket->type, socket->prot);
  ORBIS_RET_ON_ERROR(writeAddress(from, address, addressLen));
  thread->retval[0] = thread->tproc->fileDescriptors.insert(accepted);
  return {};
}

orbis::ErrorCode inet_connect(orbis::File *file, orbis::SocketAddress *address,
                              std::uint32_t addressLen, orbis::Thread *) {
  auto socket = toInet(file);
  InetAddress target;
  ORBIS_RET_ON_ERROR(readAddress(target, address, addressLen));

  auto ip = reinterpret_cast<const std::uint8_t *>(&target.ip);
  ORBIS_LOG_WARNING(__FUNCTION__, socket->name, int(ip[0]), int(ip[1]),
                    int(ip[2]), int(ip[3]), int(toNetwork(target.port)));

  // DNS over TCP would go around the PSN filter of receiveVectors().
  if (socket->isStream() && target.port == toNetwork(53)) {
    return orbis::ErrorCode::CONNREFUSED;
  }
  if (std::memcmp(&target.ip, inet::kLocalWebServer, 4) == 0) {
    if (!socket->isStream() || target.port != toNetwork(80)) {
      return orbis::ErrorCode::CONNREFUSED;
    }
    target = localWebServer();
    if (target.port == 0) {
      return orbis::ErrorCode::CONNREFUSED;
    }
  }
  if (rpcsx::host::connectInetSocket(socket->hostFd, target)) {
    return {};
  }
  if (errno != EINPROGRESS) {
    return convertErrno();
  }
  if (!socket->blocks(0)) {
    return orbis::ErrorCode::INPROGRESS;
  }

  auto error = waitReady(socket, true, socket->connectTimeout);
  if (error == orbis::ErrorCode::AGAIN) {
    return orbis::ErrorCode::TIMEDOUT;
  }
  ORBIS_RET_ON_ERROR(error);
  if (int hostError = rpcsx::host::takeSocketError(socket->hostFd)) {
    errno = hostError;
    return convertErrno();
  }
  return {};
}

orbis::ErrorCode inet_getsockname(orbis::File *file,
                                  orbis::SocketAddress *address,
                                  std::uint32_t *addressLen, bool peer,
                                  orbis::Thread *) {
  auto socket = toInet(file);
  InetAddress result;
  if (socket->dhcpClient && !peer) {
    result.port = toNetwork(68);
  } else if (!rpcsx::host::getInetSocketName(socket->hostFd, peer, result) &&
             (peer || errno != EINVAL)) { // EINVAL: not bound yet, on Windows
    return convertErrno();
  }
  return writeAddress(result, address, addressLen);
}

orbis::ErrorCode inet_netabort(orbis::File *file, orbis::sint flags,
                               orbis::Thread *) {
  toInet(file)->abortNext |= flags & 3;
  ++toInet(file)->aborts;
  return {};
}

orbis::ErrorCode inet_sendto(orbis::File *file, const void *buf,
                             orbis::size_t len, orbis::sint flags,
                             orbis::caddr_t to, orbis::sint tolen,
                             orbis::Thread *thread) {
  InetAddress target;
  if (to != nullptr) {
    ORBIS_RET_ON_ERROR(readAddress(target, to, tolen));
  }
  orbis::IoVec vector{.base = const_cast<void *>(buf), .len = len};
  std::size_t sent = 0;
  ORBIS_RET_ON_ERROR(sendVectors(toInet(file), {&vector, 1}, flags,
                                 to != nullptr ? &target : nullptr, sent));
  thread->retval[0] = sent;
  return {};
}

orbis::ErrorCode inet_sendmsg(orbis::File *file, orbis::msghdr *msg,
                              orbis::sint flags, orbis::Thread *thread) {
  orbis::msghdr message;
  ORBIS_RET_ON_ERROR(orbis::uread(message, orbis::ptr<orbis::msghdr>(msg)));
  std::vector<orbis::IoVec> vectors;
  ORBIS_RET_ON_ERROR(readVectors(vectors, message));
  InetAddress target;
  if (message.name != nullptr) {
    ORBIS_RET_ON_ERROR(readAddress(target, message.name, message.namelen));
  }
  std::size_t sent = 0;
  ORBIS_RET_ON_ERROR(sendVectors(toInet(file), vectors, flags,
                                 message.name != nullptr ? &target : nullptr,
                                 sent));
  thread->retval[0] = sent;
  return {};
}

orbis::ErrorCode inet_recvfrom(orbis::File *file, void *buf, orbis::size_t len,
                               orbis::sint flags, orbis::SocketAddress *from,
                               orbis::uint32_t *fromlenaddr,
                               orbis::Thread *thread) {
  orbis::IoVec vector{.base = buf, .len = len};
  InetAddress source;
  std::size_t received = 0;
  bool truncated = false;
  ORBIS_RET_ON_ERROR(receiveVectors(toInet(file), {&vector, 1}, flags, source,
                                    received, truncated));
  ORBIS_RET_ON_ERROR(writeAddress(source, from, fromlenaddr));
  thread->retval[0] = received;
  return {};
}

orbis::ErrorCode inet_recvmsg(orbis::File *file, orbis::msghdr *msg,
                              orbis::sint flags, orbis::Thread *thread) {
  orbis::msghdr message;
  ORBIS_RET_ON_ERROR(orbis::uread(message, orbis::ptr<orbis::msghdr>(msg)));
  std::vector<orbis::IoVec> vectors;
  ORBIS_RET_ON_ERROR(readVectors(vectors, message));
  InetAddress source;
  std::size_t received = 0;
  bool truncated = false;
  ORBIS_RET_ON_ERROR(receiveVectors(toInet(file), vectors, flags, source,
                                    received, truncated));
  if (message.name != nullptr) {
    ORBIS_RET_ON_ERROR(writeAddress(source, message.name, message.namelen));
  }

  // IP_RECVIF: the interface the datagram came in on. libSceNet ignores DHCP
  // answers without it.
  struct ReceivedInterface {
    std::uint32_t len = sizeof(ReceivedInterface);
    std::int32_t level = 0;
    std::int32_t type = kIpReceiveInterface;
    std::uint32_t padding = 0;
    std::uint8_t addressLen = 8; // sockaddr_dl without its data
    std::uint8_t family = 18;    // AF_LINK
    std::uint16_t index = orbis::kNetEth0Index;
    std::uint32_t unused = 0;
  } control;
  static_assert(sizeof(control) == 24);

  bool wantsInterface = false;
  {
    std::lock_guard lock(file->mtx);
    auto option = toInet(file)->options.find(kIpReceiveInterface);
    wantsInterface =
        option != toInet(file)->options.end() && !option->second.empty() &&
        option->second[0] != std::byte{};
  }
  if (wantsInterface && message.control != nullptr &&
      message.controllen >= sizeof(control)) {
    ORBIS_RET_ON_ERROR(
        orbis::uwriteRaw(message.control, &control, sizeof(control)));
    message.controllen = sizeof(control);
  } else {
    message.controllen = 0;
  }
  message.flags = truncated ? kMsgTrunc : 0;
  ORBIS_RET_ON_ERROR(orbis::uwrite(orbis::ptr<orbis::msghdr>(msg), message));
  thread->retval[0] = received;
  return {};
}

orbis::ErrorCode inet_shutdown(orbis::File *file, orbis::sint how,
                               orbis::Thread *) {
  if (how < 0 || how > 2) {
    return orbis::ErrorCode::INVAL;
  }
  if (!rpcsx::host::shutdownSocket(file->hostFd, how)) {
    return convertErrno();
  }
  return {};
}

// Options the host has to know about; `level` and `name` are translated.
bool toHostOption(int &level, int &name) {
  struct Option {
    int level, name, hostLevel, hostName;
  };
  static constexpr Option kOptions[] = {
      {kSolSocket, 0x8, SOL_SOCKET, SO_KEEPALIVE},
      {kSolSocket, 0x20, SOL_SOCKET, SO_BROADCAST},
      {kSolSocket, 0x1001, SOL_SOCKET, SO_SNDBUF},
      {kSolSocket, 0x1002, SOL_SOCKET, SO_RCVBUF},
      {0, 4, IPPROTO_IP, IP_TTL},
      {0, 9, IPPROTO_IP, IP_MULTICAST_IF},
      {0, 10, IPPROTO_IP, IP_MULTICAST_TTL},
      {0, 11, IPPROTO_IP, IP_MULTICAST_LOOP},
      {0, 12, IPPROTO_IP, IP_ADD_MEMBERSHIP},
      {0, 13, IPPROTO_IP, IP_DROP_MEMBERSHIP},
      {6, 1, IPPROTO_TCP, TCP_NODELAY},
  };
  for (auto &option : kOptions) {
    if (option.level == level && option.name == name) {
      level = option.hostLevel;
      name = option.hostName;
      return true;
    }
  }
  return false;
}

orbis::ErrorCode inet_setsockopt(orbis::File *file, orbis::sint level,
                                 orbis::sint name, const void *val,
                                 orbis::sint valsize, orbis::Thread *) {
  auto socket = toInet(file);
  if (valsize < 0 || valsize > 1024) {
    return orbis::ErrorCode::INVAL;
  }
  orbis::kvector<std::byte> option(valsize);
  ORBIS_RET_ON_ERROR(orbis::ureadRaw(option.data(), val, valsize));

  std::int32_t value = 0;
  std::memcpy(&value, option.data(), std::min<std::size_t>(valsize, 4));

  if (level == kSolSocket) {
    if (name == kSoNonBlocking) {
      socket->nonBlocking = value != 0;
    } else if (auto target =
                   name == kSoSendTimeout || name == kSoSceSendTimeout
                       ? &socket->sendTimeout
                   : name == kSoReceiveTimeout || name == kSoSceReceiveTimeout
                       ? &socket->receiveTimeout
                   : name == kSoSceAcceptTimeout  ? &socket->acceptTimeout
                   : name == kSoSceConnectTimeout ? &socket->connectTimeout
                                                  : nullptr) {
      // libSceNet passes microseconds, libkernel a timeval.
      std::uint64_t timeout = std::uint32_t(value);
      if (valsize == 16) {
        std::int64_t time[2];
        std::memcpy(time, option.data(), sizeof(time));
        if (time[0] < 0 || time[0] > INT32_MAX || time[1] < 0 ||
            time[1] >= 1'000'000) {
          return orbis::ErrorCode::DOM;
        }
        timeout = time[0] * 1'000'000 + time[1];
      }
      *target = timeout;
    }
  }

  // SO_REUSEADDR and SO_REUSEPORT let UDP sockets share a port. On TCP they
  // would take the port from another program on Windows, and are not needed.
  int hostLevel = level, hostName = name;
  if (level == kSolSocket && (name == 0x4 || name == 0x200)) {
    if (!socket->isStream()) {
      rpcsx::host::setSocketOption(socket->hostFd, SOL_SOCKET, SO_REUSEADDR,
                                   &value, sizeof(value));
    }
  } else if (toHostOption(hostLevel, hostName)) {
    // Multicast options may name the interface by index (0.0.0.n), and the
    // guest's indices are not the host's: use the default one.
    std::size_t interfaceAt = name == 9 ? 0 : 4;
    if (level == 0 && (name == 9 || name == 12 || name == 13) &&
        option.size() >= interfaceAt + 4 &&
        option[interfaceAt] == std::byte{}) {
      std::memset(option.data() + interfaceAt, 0, 4);
    }

    // One-byte values (IP_MULTICAST_TTL) are integers on the host.
    bool byte = valsize == 1;
    if (!rpcsx::host::setSocketOption(
            socket->hostFd, hostLevel, hostName,
            byte ? static_cast<const void *>(&value) : option.data(),
            byte ? sizeof(value) : valsize)) {
      auto error = convertErrno();
      ORBIS_LOG_ERROR(__FUNCTION__, socket->name, level, name, error);
      return error;
    }
  }

  std::lock_guard lock(file->mtx);
  socket->options[(level << 16) | name] = std::move(option);
  return {};
}

orbis::ErrorCode inet_getsockopt(orbis::File *file, orbis::sint level,
                                 orbis::sint name, void *val,
                                 orbis::sint *avalsize, orbis::Thread *) {
  auto socket = toInet(file);
  orbis::sint size = 0;
  ORBIS_RET_ON_ERROR(orbis::uread(size, orbis::ptr<orbis::sint>(avalsize)));
  if (size < 0) {
    return orbis::ErrorCode::INVAL;
  }

  std::vector<std::byte> option(sizeof(std::int32_t));
  auto setValue = [&](std::int32_t value) {
    std::memcpy(option.data(), &value, sizeof(value));
  };

  int hostLevel = level, hostName = name;
  if (level == kSolSocket && name == kSoError) {
    if (int hostError = rpcsx::host::takeSocketError(socket->hostFd)) {
      errno = hostError;
      setValue(int(convertErrno()));
    }
  } else if (level == kSolSocket && name == kSoType) {
    setValue(socket->type);
  } else if (level == kSolSocket && name == kSoNonBlocking) {
    setValue(socket->nonBlocking ? 1 : 0);
  } else if (toHostOption(hostLevel, hostName)) {
    std::int32_t value = 0;
    if (!rpcsx::host::getSocketOption(socket->hostFd, hostLevel, hostName,
                                      value)) {
      return convertErrno();
    }
    setValue(value);
  } else {
    std::lock_guard lock(file->mtx);
    auto it = socket->options.find((level << 16) | name);
    if (it != socket->options.end()) {
      option.assign(it->second.begin(), it->second.end());
    }
  }

  size = std::min<orbis::sint>(size, option.size());
  ORBIS_RET_ON_ERROR(orbis::uwriteRaw(val, option.data(), size));
  return orbis::uwrite(orbis::ptr<orbis::sint>(avalsize), size);
}

constexpr orbis::FileOps kInetOps = {
    .ioctl = inet_ioctl,
    .read = inet_read,
    .write = inet_write,
    .poll = inet_poll,
    .bind = inet_bind,
    .listen = inet_listen,
    .accept = inet_accept,
    .connect = inet_connect,
    .getsockname = inet_getsockname,
    .netabort = inet_netabort,
    .sendto = inet_sendto,
    .sendmsg = inet_sendmsg,
    .recvfrom = inet_recvfrom,
    .recvmsg = inet_recvmsg,
    .shutdown = inet_shutdown,
    .setsockopt = inet_setsockopt,
    .getsockopt = inet_getsockopt,
};

rx::Ref<orbis::File> wrapInetSocket(int hostFd, orbis::kstring name, int type,
                                    int prot) {
  auto socket = orbis::knew<InetSocket>();
  socket->name = std::move(name);
  socket->dom = kAfInet;
  socket->type = type;
  socket->prot = prot;
  socket->hostFd = hostFd;
  socket->ops = &kInetOps;
  return socket;
}
} // namespace

orbis::ErrorCode createInetSocket(rx::Ref<orbis::File> *file,
                                  orbis::kstring name, int type, int prot) {
  int fd = rpcsx::host::createInetSocket(type == kStream);
  if (fd < 0) {
    return convertErrno();
  }
  *file = wrapInetSocket(fd, std::move(name), type, prot);
  return {};
}
