#include "io-device.hpp"
#include "inet-socket.hpp"
#include "orbis/KernelAllocator.hpp"
#include "orbis/SocketAddress.hpp"
#include "orbis/file.hpp"
#include "orbis/netevent.hpp"
#include "orbis/stat.hpp"
#include "orbis/thread/Process.hpp"
#include "orbis/thread/Thread.hpp"
#include "orbis/uio.hpp"
#include "orbis/utils/Logs.hpp"
#include "vfs.hpp"
#include "vm.hpp"
#include "rpcsx/host/File.hpp"
#include "rpcsx/host/Memory.hpp"
#include "rpcsx/host/Network.hpp"
#include "rpcsx/host/Socket.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <optional>
#include <rx/align.hpp>
#include <rx/mem.hpp>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

struct HostFile : orbis::File {
  bool closeOnExit = true;
  bool alignTruncate = false;

  ~HostFile() {
    if (hostFd > 0 && closeOnExit) {
      rpcsx::host::closeFile(hostFd);
    }
  }
};

static orbis::ErrorCode convertErrc(std::errc errc) {
  if (errc == std::errc{}) {
    return {};
  }

  switch (errc) {
  case std::errc::address_family_not_supported:
    return orbis::ErrorCode::AFNOSUPPORT;
  case std::errc::address_in_use:
    return orbis::ErrorCode::ADDRINUSE;
  case std::errc::address_not_available:
    return orbis::ErrorCode::ADDRNOTAVAIL;
  case std::errc::already_connected:
    return orbis::ErrorCode::ISCONN;
  case std::errc::argument_out_of_domain:
    return orbis::ErrorCode::DOM;
  case std::errc::bad_address:
    return orbis::ErrorCode::FAULT;
  case std::errc::bad_file_descriptor:
    return orbis::ErrorCode::BADF;
  case std::errc::bad_message:
    return orbis::ErrorCode::BADMSG;
  case std::errc::broken_pipe:
    return orbis::ErrorCode::PIPE;
  case std::errc::connection_aborted:
    return orbis::ErrorCode::CONNABORTED;
  case std::errc::connection_already_in_progress:
    return orbis::ErrorCode::ALREADY;
  case std::errc::connection_refused:
    return orbis::ErrorCode::CONNREFUSED;
  case std::errc::connection_reset:
    return orbis::ErrorCode::CONNRESET;
  case std::errc::cross_device_link:
    return orbis::ErrorCode::XDEV;
  case std::errc::destination_address_required:
    return orbis::ErrorCode::DESTADDRREQ;
  case std::errc::device_or_resource_busy:
    return orbis::ErrorCode::BUSY;
  case std::errc::directory_not_empty:
    return orbis::ErrorCode::NOTEMPTY;
  case std::errc::executable_format_error:
    return orbis::ErrorCode::NOEXEC;
  case std::errc::file_exists:
    return orbis::ErrorCode::EXIST;
  case std::errc::file_too_large:
    return orbis::ErrorCode::FBIG;
  case std::errc::filename_too_long:
    return orbis::ErrorCode::NAMETOOLONG;
  case std::errc::function_not_supported:
    return orbis::ErrorCode::NOSYS;
  case std::errc::host_unreachable:
    return orbis::ErrorCode::HOSTUNREACH;
  case std::errc::identifier_removed:
    return orbis::ErrorCode::IDRM;
  case std::errc::illegal_byte_sequence:
    return orbis::ErrorCode::ILSEQ;
  case std::errc::inappropriate_io_control_operation:
    return orbis::ErrorCode::NOTTY;
  case std::errc::interrupted:
    return orbis::ErrorCode::INTR;
  case std::errc::invalid_argument:
    return orbis::ErrorCode::INVAL;
  case std::errc::invalid_seek:
    return orbis::ErrorCode::SPIPE;
  case std::errc::io_error:
    return orbis::ErrorCode::IO;
  case std::errc::is_a_directory:
    return orbis::ErrorCode::ISDIR;
  case std::errc::message_size:
    return orbis::ErrorCode::MSGSIZE;
  case std::errc::network_down:
    return orbis::ErrorCode::NETDOWN;
  case std::errc::network_reset:
    return orbis::ErrorCode::NETRESET;
  case std::errc::network_unreachable:
    return orbis::ErrorCode::NETUNREACH;
  case std::errc::no_buffer_space:
    return orbis::ErrorCode::NOBUFS;
  case std::errc::no_child_process:
    return orbis::ErrorCode::CHILD;
  case std::errc::no_link:
    return orbis::ErrorCode::NOLINK;
  case std::errc::no_lock_available:
    return orbis::ErrorCode::NOLCK;
  case std::errc::no_message:
    return orbis::ErrorCode::NOMSG;
  case std::errc::no_protocol_option:
    return orbis::ErrorCode::NOPROTOOPT;
  case std::errc::no_space_on_device:
    return orbis::ErrorCode::NOSPC;
  case std::errc::no_such_device_or_address:
    return orbis::ErrorCode::NXIO;
  case std::errc::no_such_device:
    return orbis::ErrorCode::NODEV;
  case std::errc::no_such_file_or_directory:
    return orbis::ErrorCode::NOENT;
  case std::errc::no_such_process:
    return orbis::ErrorCode::SRCH;
  case std::errc::not_a_directory:
    return orbis::ErrorCode::NOTDIR;
  case std::errc::not_a_socket:
    return orbis::ErrorCode::NOTSOCK;
  case std::errc::not_connected:
    return orbis::ErrorCode::NOTCONN;
  case std::errc::not_enough_memory:
    return orbis::ErrorCode::NOMEM;
  case std::errc::not_supported:
    return orbis::ErrorCode::NOTSUP;
  case std::errc::operation_canceled:
    return orbis::ErrorCode::CANCELED;
  case std::errc::operation_in_progress:
    return orbis::ErrorCode::INPROGRESS;
  case std::errc::operation_not_permitted:
    return orbis::ErrorCode::PERM;
  case std::errc::operation_would_block:
    return orbis::ErrorCode::WOULDBLOCK;
  case std::errc::permission_denied:
    return orbis::ErrorCode::ACCES;
  case std::errc::protocol_error:
    return orbis::ErrorCode::PROTO;
  case std::errc::protocol_not_supported:
    return orbis::ErrorCode::PROTONOSUPPORT;
  case std::errc::read_only_file_system:
    return orbis::ErrorCode::ROFS;
  case std::errc::resource_deadlock_would_occur:
    return orbis::ErrorCode::DEADLK;
  case std::errc::result_out_of_range:
    return orbis::ErrorCode::RANGE;
  case std::errc::text_file_busy:
    return orbis::ErrorCode::TXTBSY;
  case std::errc::timed_out:
    return orbis::ErrorCode::TIMEDOUT;
  case std::errc::too_many_files_open_in_system:
    return orbis::ErrorCode::NFILE;
  case std::errc::too_many_files_open:
    return orbis::ErrorCode::MFILE;
  case std::errc::too_many_links:
    return orbis::ErrorCode::MLINK;
  case std::errc::too_many_symbolic_link_levels:
    return orbis::ErrorCode::LOOP;
  case std::errc::value_too_large:
    return orbis::ErrorCode::OVERFLOW;
  case std::errc::wrong_protocol_type:
    return orbis::ErrorCode::PROTOTYPE;
  default:
    return orbis::ErrorCode::FAULT;
  }
}

orbis::ErrorCode convertErrorCode(const std::error_code &code) {
  if (!code) {
    return {};
  }
  // std::filesystem reports host errors (Win32 codes on Windows); their
  // portable condition is an errno value.
  return convertErrc(
      static_cast<std::errc>(code.default_error_condition().value()));
}

void createHostSymlink(const std::filesystem::path &target,
                       const std::filesystem::path &linkPath,
                       std::error_code &ec) {
#ifdef _WIN32
  // Symbolic links need an administrator or Developer Mode on Windows, and
  // links to directories (the nullfs mounts of the guest) are what the guest
  // makes: a junction does that without privileges.
  ec.clear();
  if (!std::filesystem::is_directory(target, ec)) {
    std::filesystem::create_symlink(target, linkPath, ec);
    return;
  }

  std::filesystem::create_directory_symlink(target, linkPath, ec);
  if (!ec) {
    return;
  }

  auto absoluteTarget = std::filesystem::absolute(target, ec);
  if (ec) {
    return;
  }
  absoluteTarget.make_preferred();

  if (!std::filesystem::create_directory(linkPath, ec)) {
    if (!ec) {
      ec = std::make_error_code(std::errc::file_exists);
    }
    return;
  }

  HANDLE handle = CreateFileW(linkPath.c_str(), GENERIC_WRITE, 0, nullptr,
                              OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT |
                                  FILE_FLAG_BACKUP_SEMANTICS,
                              nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    ec.assign(static_cast<int>(GetLastError()), std::system_category());
    std::filesystem::remove(linkPath);
    return;
  }

  // REPARSE_DATA_BUFFER for IO_REPARSE_TAG_MOUNT_POINT: the NT path
  // ("\??\C:\...") and the displayed path, each NUL-terminated.
  std::wstring substitute = L"\\??\\" + absoluteTarget.wstring();
  std::wstring print = absoluteTarget.wstring();
  auto substituteBytes = static_cast<WORD>(substitute.size() * sizeof(WCHAR));
  auto printBytes = static_cast<WORD>(print.size() * sizeof(WCHAR));

  struct MountPointHeader {
    DWORD reparseTag;
    WORD reparseDataLength;
    WORD reserved;
    WORD substituteNameOffset;
    WORD substituteNameLength;
    WORD printNameOffset;
    WORD printNameLength;
  };

  std::vector<std::byte> buffer(sizeof(MountPointHeader) + substituteBytes +
                                printBytes + 2 * sizeof(WCHAR));
  auto header = reinterpret_cast<MountPointHeader *>(buffer.data());
  header->reparseTag = IO_REPARSE_TAG_MOUNT_POINT;
  header->reparseDataLength =
      static_cast<WORD>(buffer.size() - offsetof(MountPointHeader, reserved) -
                        sizeof(WORD));
  header->substituteNameOffset = 0;
  header->substituteNameLength = substituteBytes;
  header->printNameOffset = static_cast<WORD>(substituteBytes + sizeof(WCHAR));
  header->printNameLength = printBytes;
  auto names = reinterpret_cast<WCHAR *>(header + 1);
  std::memcpy(names, substitute.c_str(), substituteBytes + sizeof(WCHAR));
  std::memcpy(reinterpret_cast<std::byte *>(names) +
                  header->printNameOffset,
              print.c_str(), printBytes + sizeof(WCHAR));

  DWORD returned = 0;
  if (!DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, buffer.data(),
                       static_cast<DWORD>(buffer.size()), nullptr, 0,
                       &returned, nullptr)) {
    ec.assign(static_cast<int>(GetLastError()), std::system_category());
    CloseHandle(handle);
    std::filesystem::remove(linkPath);
    return;
  }

  CloseHandle(handle);
  ec.clear();
#else
  std::filesystem::create_symlink(target, linkPath, ec);
#endif
}

orbis::ErrorCode convertErrno() {
  switch (auto error = errno) {
  case EPERM:
    return orbis::ErrorCode::PERM;
  case ENOENT:
    return orbis::ErrorCode::NOENT;
  case EBADF:
    return orbis::ErrorCode::BADF;
  case EIO:
    return orbis::ErrorCode::IO;
  case EACCES:
    return orbis::ErrorCode::ACCES;
  case EEXIST:
    return orbis::ErrorCode::EXIST;
  case EBUSY:
    return orbis::ErrorCode::BUSY;
  case ENOTDIR:
    return orbis::ErrorCode::NOTDIR;
  case EISDIR:
    return orbis::ErrorCode::ISDIR;
  case EFBIG:
    return orbis::ErrorCode::FBIG;
  case ENOSPC:
    return orbis::ErrorCode::NOSPC;
  case ESPIPE:
    return orbis::ErrorCode::SPIPE;
  case EPIPE:
    return orbis::ErrorCode::PIPE;
  case EINVAL:
    return orbis::ErrorCode::INVAL;

  default:
    ORBIS_LOG_ERROR("Unconverted errno", error);
  }

  return orbis::ErrorCode::IO;
}

static std::vector<rpcsx::host::IoVec> toHostIoVec(orbis::Uio *uio) {
  std::vector<rpcsx::host::IoVec> vec;
  for (auto entry : std::span(uio->iov, uio->iovcnt)) {
    vec.push_back({.base = entry.base, .size = entry.len});
  }
  return vec;
}

static orbis::ErrorCode host_fd_read(int hostFd, orbis::Uio *uio) {
  auto vec = toHostIoVec(uio);

  auto cnt = rpcsx::host::readFile(hostFd, vec, uio->offset);
  if (cnt < 0) {
    // Not seekable (pipe, terminal): read at the current position.
    cnt = rpcsx::host::readFile(hostFd, vec, -1);
    if (cnt < 0) {
      return convertErrno();
    }
  }

  uio->resid -= cnt;
  uio->offset += cnt;
  return {};
}

static orbis::ErrorCode host_fd_write(int hostFd, orbis::Uio *uio) {
  auto vec = toHostIoVec(uio);

  auto cnt = rpcsx::host::writeFile(hostFd, vec, uio->offset);
  if (cnt < 0) {
    // Not seekable (pipe, terminal): write at the current position.
    cnt = rpcsx::host::writeFile(hostFd, vec, -1);
    if (cnt < 0) {
      return convertErrno();
    }
  }

  uio->resid -= cnt;
  uio->offset += cnt;
  return {};
}

static orbis::ErrorCode host_read(orbis::File *file, orbis::Uio *uio,
                                  orbis::Thread *) {
  auto hostFile = static_cast<HostFile *>(file);
  if (!hostFile->dirEntries.empty())
    return orbis::ErrorCode::ISDIR;

  return host_fd_read(hostFile->hostFd, uio);
}

static orbis::ErrorCode host_write(orbis::File *file, orbis::Uio *uio,
                                   orbis::Thread *) {
  auto hostFile = static_cast<HostFile *>(file);
  if (!hostFile->dirEntries.empty())
    return orbis::ErrorCode::ISDIR;

  return host_fd_write(hostFile->hostFd, uio);
}

static orbis::ErrorCode host_mmap(orbis::File *file, void **address,
                                  std::uint64_t size, std::int32_t prot,
                                  std::int32_t flags, std::int64_t offset,
                                  orbis::Thread *thread) {
  auto hostFile = static_cast<HostFile *>(file);
  if (!hostFile->dirEntries.empty())
    return orbis::ErrorCode::ISDIR;

  auto result = vm::map(*address, size, prot, flags,
                        vm::kMapInternalReserveOnly, hostFile->device.get(), offset);

  if (result == (void *)-1) {
    return orbis::ErrorCode::NOMEM;
  }

  size = rx::alignUp(size, vm::kPageSize);

  result = rpcsx::host::mapFile(result, size, prot & vm::kMapProtCpuAll,
                                 (flags & vm::kMapFlagPrivate) == 0,
                                 hostFile->hostFd, offset);
  if (result == nullptr) {
    auto errc = convertErrno();
    std::printf("Failed to map file at %p-%p\n", *address,
                (char *)*address + size);
    return errc;
  }

  std::printf("file mapped at %p-%p:%llx\n", result, (char *)result + size,
              static_cast<unsigned long long>(offset));

  auto fileSize = rpcsx::host::fileSize(hostFile->hostFd);
  if (fileSize >= 0 && static_cast<std::uint64_t>(fileSize) < offset + size) {
    std::size_t rest = std::min(offset + size - fileSize, vm::kPageSize);

    if (rest > rx::mem::pageSize) {
      auto fillSize = rx::alignUp(rest, rx::mem::pageSize) - rx::mem::pageSize;

      std::printf("adding dummy mapping %p-%p, file ends at %p\n",
                  (char *)result + size - fillSize, (char *)result + size,
                  (char *)result + (fileSize - offset));

      if (!rpcsx::host::mapAnonymousFixed((char *)result + size - fillSize,
                                          fillSize,
                                          prot & vm::kMapProtCpuAll)) {
        std::printf("failed to add dummy mapping %p-%p\n", result,
                    (char *)result + size);
      }
    }
  }

  *address = result;
  return {};
}

static orbis::ErrorCode host_stat(orbis::File *file, orbis::Stat *sb,
                                  orbis::Thread *thread) {
  auto hostFile = static_cast<HostFile *>(file);
  rpcsx::host::FileStat hostStat;
  if (!rpcsx::host::statFile(hostFile->hostFd, hostStat)) {
    return convertErrno();
  }

  auto toTimespec = [](rpcsx::host::FileTime time) {
    return orbis::timespec{
        .sec = static_cast<uint64_t>(time.sec),
        .nsec = static_cast<uint64_t>(time.nsec),
    };
  };

  sb->dev = hostStat.dev; // TODO
  sb->ino = hostStat.ino;
  sb->mode = hostStat.mode;
  sb->nlink = hostStat.nlink;
  sb->uid = hostStat.uid;
  sb->gid = hostStat.gid;
  sb->rdev = hostStat.rdev;
  sb->atim = toTimespec(hostStat.accessTime);
  sb->mtim = toTimespec(hostStat.modifyTime);
  sb->ctim = toTimespec(hostStat.modifyTime);
  sb->size = hostStat.size;
  sb->blocks = hostStat.blocks;
  sb->blksize = hostStat.blockSize;
  // TODO
  sb->flags = 0;
  sb->gen = 0;
  sb->lspare = 0;
  sb->birthtim = toTimespec(hostStat.modifyTime);

  return {};
}

static orbis::ErrorCode host_truncate(orbis::File *file, std::uint64_t len,
                                      orbis::Thread *thread) {
  auto hostFile = static_cast<HostFile *>(file);
  if (!hostFile->dirEntries.empty()) {
    return orbis::ErrorCode::ISDIR;
  }

  if (hostFile->alignTruncate) {
    len = rx::alignUp(len, vm::kPageSize);
  }

  if (!rpcsx::host::truncateFile(hostFile->hostFd, len)) {
    return convertErrno();
  }

  return {};
}

// Interface controls: a wired interface that is up, and has a link while the
// host has a network.
orbis::ErrorCode socketIoctl(orbis::File *file, std::uint64_t request,
                             void *argp, orbis::Thread *thread) {
  auto soc = static_cast<SocketFile *>(file);

  switch (request) {
  case 0xc0206911: { // SIOCGIFFLAGS
    constexpr std::uint16_t kIffUp = 0x1, kIffBroadcast = 0x2,
                            kIffRunning = 0x40, kIffMulticast = 0x8000;
    std::uint16_t flags = kIffUp | kIffBroadcast | kIffMulticast;
    if (rpcsx::host::isNetworkLinkUp()) {
      flags |= kIffRunning;
    }
    return orbis::uwrite(
        orbis::ptr<std::uint16_t>(static_cast<std::byte *>(argp) + 16), flags);
  }

  case 0xc0206921:   // SIOCGIFADDR
  case 0xc0206923:   // SIOCGIFBRDADDR
  case 0xc0206925: { // SIOCGIFNETMASK
    auto network = rpcsx::host::getNetworkInfo();
    if (!network) {
      return orbis::ErrorCode::ADDRNOTAVAIL;
    }
    std::uint32_t address = request == 0xc0206921 ? network->address
                            : request == 0xc0206925
                                ? network->netmask
                                : network->address | ~network->netmask;
    std::uint8_t result[16]{sizeof(result), 2};
    std::memcpy(result + 4, &address, sizeof(address));
    return orbis::uwriteRaw(static_cast<std::byte *>(argp) + 16, result,
                            sizeof(result));
  }

  case 0xc0206933: { // SIOCGIFMTU
    auto network = rpcsx::host::getNetworkInfo();
    return orbis::uwrite(
        orbis::ptr<std::int32_t>(static_cast<std::byte *>(argp) + 16),
        std::int32_t(network ? network->mtu : 1500));
  }

  case 0x80206910: { // SIOCSIFFLAGS
    // The kernel confirms every interface up/down with a network event;
    // SceNetCtl waits for it after sceNetConfigUp/DownInterface and never
    // got past its boot-time interface reset without it. With no cable, an
    // interface coming up also reports the link as down.
    constexpr std::uint16_t kIffUp = 0x1;
    std::uint16_t flags = 0;
    ORBIS_RET_ON_ERROR(orbis::uread(
        flags,
        orbis::ptr<std::uint16_t>(static_cast<std::byte *>(argp) + 16)));
    std::uint64_t events = (flags & kIffUp) ? orbis::kNetEventInterfaceUp
                                            : orbis::kNetEventInterfaceDown;
    if (flags & kIffUp) {
      events |= orbis::kNetEventEtherLinkChange;
    }
    ORBIS_LOG_WARNING("socket ioctl: SIOCSIFFLAGS", soc->name, flags, events);
    orbis::netQueueEvent(int(thread->tproc->pid), events,
                         orbis::kNetEth0Index);
    return {};
  }

  case 0x40049303: { // pid of the process at the other end
    // SceVencProxy connects to its own socket and aborts unless it reads
    // back its own pid.
    std::int32_t pid = -1;
    if (soc->hostFd >= 0) {
      auto hostPid = rpcsx::host::getSocketPeerProcessId(soc->hostFd);
      if (auto process = hostPid < 0 ? nullptr
                                     : orbis::findProcessByHostId(hostPid)) {
        pid = process->pid;
      }
    }
    if (pid < 0) {
      return orbis::ErrorCode::NOTCONN;
    }
    return orbis::uwrite(orbis::ptr<std::int32_t>(argp), pid);
  }

  case 0xc028697b:
  case 0x8028697b: { // Sony interface control: {ifname[16], cmd, len, buf}
    struct IfControl {
      char name[16];
      std::uint64_t cmd;
      std::uint64_t len;
      orbis::ptr<void> buf;
    };
    IfControl control;
    ORBIS_RET_ON_ERROR(
        orbis::uread(control, orbis::ptr<IfControl>(argp)));

    if (control.cmd == 0x40200001 && control.len >= 4) {
      // sceNetConfigEtherGetLinkMode: 0x1 link up, 0x2 full duplex, 0x40
      // 1000 Mbit/s.
      std::uint32_t mode = rpcsx::host::isNetworkLinkUp() ? 0x43 : 0;
      ORBIS_LOG_WARNING("socket ioctl: ether link mode", control.name, mode);
      return orbis::uwrite(orbis::ptr<std::uint32_t>(control.buf), mode);
    }

    ORBIS_LOG_ERROR("Unhandled socket interface control", control.name,
                    control.cmd, control.len, soc->name);
    return {};
  }
  }

  ORBIS_LOG_FATAL("Unhandled socket ioctl", request, soc->name);
  return {};
}

static orbis::ErrorCode socket_read(orbis::File *file, orbis::Uio *uio,
                                    orbis::Thread *) {
  auto socket = static_cast<SocketFile *>(file);

  if (socket->hostFd < 0) {
    while (true) {
      std::this_thread::sleep_for(std::chrono::days(1));
    }
    return orbis::ErrorCode::INVAL;
  }

  if (uio->iov->len) {
    ORBIS_LOG_FATAL(__FUNCTION__, file, uio->iov->len);
  }
  return host_fd_read(socket->hostFd, uio);
}

static orbis::ErrorCode socket_write(orbis::File *file, orbis::Uio *uio,
                                     orbis::Thread *) {
  auto socket = static_cast<SocketFile *>(file);

  if (socket->hostFd < 0) {
    for (auto io : std::span(uio->iov, uio->iovcnt)) {
      uio->offset += io.len;
    }
    return {};
  }

  ORBIS_LOG_FATAL(__FUNCTION__, file, uio->iov->len);
  return host_fd_write(socket->hostFd, uio);
}

static orbis::ErrorCode socket_bind(orbis::File *file,
                                    orbis::SocketAddress *address,
                                    std::size_t addressLen,
                                    orbis::Thread *thread) {
  auto socket = static_cast<SocketFile *>(file);

  if (socket->hostFd < 0) {
    return {};
  }

  if (address->family == 1) {
    auto vfsPath = std::string_view((const char *)address->data);
    auto [device, path] = vfs::get(vfsPath);

    if (auto hostDev = device.cast<HostFsDevice>()) {
      auto socketPath = std::filesystem::path(hostDev->hostPath);
      socketPath /= path;

      ORBIS_LOG_ERROR(__FUNCTION__, vfsPath, socketPath.string());

      if (!rpcsx::host::bindUnixSocket(socket->hostFd,
                                       socketPath.string().c_str())) {
        return convertErrno();
      }

      return {};
    }
  }

  return orbis::ErrorCode::NOTSUP;
}

static orbis::ErrorCode socket_listen(orbis::File *file, int backlog,
                                      orbis::Thread *thread) {
  auto socket = static_cast<SocketFile *>(file);

  if (socket->hostFd < 0) {
    return {};
  }

  if (!rpcsx::host::listenSocket(socket->hostFd, backlog)) {
    return convertErrno();
  }

  return {};
}

static orbis::ErrorCode socket_accept(orbis::File *file,
                                      orbis::SocketAddress *address,
                                      std::uint32_t *addressLen,
                                      orbis::Thread *thread) {
  auto socket = static_cast<SocketFile *>(file);

  if (socket->hostFd < 0) {
    ORBIS_LOG_ERROR(__FUNCTION__, socket->name, "wait forever");

    while (true) {
      std::this_thread::sleep_for(std::chrono::days(1));
    }
  }

  ORBIS_LOG_ERROR(__FUNCTION__, socket->name);

  if (socket->dom == 1 && socket->type == 1 && socket->prot == 0) {
    int result = rpcsx::host::acceptSocket(socket->hostFd);

    if (result < 0) {
      return convertErrno();
    }

    if (addressLen && address) {
      *addressLen = 2;
    }

    auto guestSocket = wrapSocket(result, "", 1, 1, 0);
    auto guestFd = thread->tproc->fileDescriptors.insert(guestSocket);
    thread->retval[0] = guestFd;
    ORBIS_LOG_ERROR(__FUNCTION__, socket->name, guestFd);
    return {};
  }

  return orbis::ErrorCode::NOTSUP;
}

static orbis::ErrorCode socket_connect(orbis::File *file,
                                       orbis::SocketAddress *address,
                                       std::uint32_t addressLen,
                                       orbis::Thread *thread) {
  auto socket = static_cast<SocketFile *>(file);

  if (socket->hostFd < 0) {
    return orbis::ErrorCode::CONNREFUSED;
  }

  if (address->family == 1) {
    auto vfsPath = std::string_view((const char *)address->data);
    auto [device, path] = vfs::get(vfsPath);

    if (auto hostDev = device.cast<HostFsDevice>()) {
      auto socketPath = std::filesystem::path(hostDev->hostPath);
      socketPath /= path;
      ORBIS_LOG_ERROR(__FUNCTION__, vfsPath, socketPath.string());

      if (!rpcsx::host::connectUnixSocket(socket->hostFd,
                                          socketPath.string().c_str())) {
        return convertErrno();
      }

      return {};
    }
  }

  return orbis::ErrorCode::NOTSUP;
}

orbis::ErrorCode socket_setsockopt(orbis::File *file, orbis::sint level,
                                   orbis::sint name, const void *val,
                                   orbis::sint valsize, orbis::Thread *thread) {
  ORBIS_LOG_ERROR(__FUNCTION__, level, name);
  auto socket = static_cast<SocketFile *>(file);
  orbis::kvector<std::byte> option(valsize);
  std::memcpy(option.data(), val, valsize);
  socket->options[name] = std::move(option);
  return {};
}

orbis::ErrorCode socket_getsockopt(orbis::File *file, orbis::sint level,
                                   orbis::sint name, void *val,
                                   orbis::sint *avalsize,
                                   orbis::Thread *thread) {
  ORBIS_LOG_ERROR(__FUNCTION__, level, name);
  auto socket = static_cast<SocketFile *>(file);
  auto &option = socket->options[name];
  if (option.size() > *avalsize) {
    return orbis::ErrorCode::INVAL;
  }

  *avalsize = option.size();
  std::memcpy(val, option.data(), option.size());
  return {};
}

orbis::ErrorCode socket_recvfrom(orbis::File *file, void *buf,
                                 orbis::size_t len, orbis::sint flags,
                                 orbis::SocketAddress *from,
                                 orbis::uint32_t *fromlenaddr,
                                 orbis::Thread *thread) {
  auto socket = static_cast<SocketFile *>(file);

  if (socket->hostFd < 0) {
    // Network sockets have no host backing yet, so nothing ever arrives.
    // Answering at once made polling loops (e.g. ShellCore's device
    // discovery) spin at 100% CPU; behave like a receive timeout instead.
    constexpr orbis::sint kMsgDontWait = 0x80;
    static const bool legacySocket =
        std::getenv("RPCSX_LEGACY_SOCKET") != nullptr;
    if (legacySocket) {
      return orbis::ErrorCode::CONNREFUSED;
    }
    if (!file->noBlock() && (flags & kMsgDontWait) == 0) {
      orbis::scoped_unblock unblock;
      std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    return orbis::ErrorCode::AGAIN;
  }

  if (socket->dom == 1 && socket->type == 1 && socket->prot == 0) {
    auto count = rpcsx::host::receiveSocket(socket->hostFd, buf, len, flags);
    if (count < 0) {
      return convertErrno();
    }
    thread->retval[0] = count;

    if (from && fromlenaddr) {
      from->len = 0;
      from->family = 1;
      *fromlenaddr = 2;
    }

    return {};
  }

  return orbis::ErrorCode::NOTSUP;
}

// select() readiness of a socket with a host descriptor; `events` is
// FreeBSD's POLLIN (1) / POLLOUT (4).
static orbis::ErrorCode socket_poll(orbis::File *file, std::uint32_t events,
                                    orbis::Thread *) {
  if (file->hostFd < 0) {
    return orbis::ErrorCode::AGAIN;
  }
  if (((events & 1) && rpcsx::host::isReadReady(file->hostFd)) ||
      ((events & 4) && rpcsx::host::isWriteReady(file->hostFd))) {
    return {};
  }
  return orbis::ErrorCode::AGAIN;
}

static const orbis::FileOps hostOps = {
    .read = host_read,
    .write = host_write,
    .truncate = host_truncate,
    .stat = host_stat,
    .mmap = host_mmap,
};

static const orbis::FileOps socketOps = {
    .ioctl = socketIoctl,
    .read = socket_read,
    .write = socket_write,
    .poll = socket_poll,
    .bind = socket_bind,
    .listen = socket_listen,
    .accept = socket_accept,
    .connect = socket_connect,
    .recvfrom = socket_recvfrom,
    .setsockopt = socket_setsockopt,
    .getsockopt = socket_getsockopt,
};

orbis::IoDevice *createHostIoDevice(orbis::kstring hostPath,
                                    orbis::kstring virtualPath) {
  while (hostPath.size() > 0 && hostPath.ends_with("/")) {
    hostPath.resize(hostPath.size() - 1);
  }

  return orbis::knew<HostFsDevice>(std::move(hostPath), std::move(virtualPath));
}

rx::Ref<orbis::File> wrapSocket(int hostFd, orbis::kstring name, int dom,
                                int type, int prot) {
  auto s = orbis::knew<SocketFile>();
  s->name = std::move(name);
  s->dom = dom;
  s->type = type;
  s->prot = prot;
  s->hostFd = hostFd;
  s->ops = &socketOps;
  return s;
}

orbis::ErrorCode createSocket(rx::Ref<orbis::File> *file, orbis::kstring name,
                              int dom, int type, int prot) {
  // ORBIS_LOG_ERROR(__FUNCTION__, name, dom, type, prot);
  // *file = orbis::createPipe();
  // return {};
  if (dom == 2 && (type == 1 || type == 2)) {
    return createInetSocket(file, std::move(name), type, prot);
  }

  int fd = -1;

  // AF_UNIX stream sockets are backed by host sockets where the host has them;
  // other sockets are unconnected placeholders.
  if (dom == 1 && type == 1 && prot == 0 && rpcsx::host::kHasUnixSockets) {
    fd = rpcsx::host::createUnixSocket();

    if (fd < 0) {
      return convertErrno();
    }
  }

  *file = wrapSocket(fd, std::move(name), dom, type, prot);
  return {};
}

static std::optional<std::string>
findFileInDir(const std::filesystem::path &dir, const char *name) {
  auto equalsIgnoreCase = [](std::string_view lhs, std::string_view rhs) {
    return std::ranges::equal(lhs, rhs, [](unsigned char a, unsigned char b) {
      return std::tolower(a) == std::tolower(b);
    });
  };

  for (auto entry : std::filesystem::directory_iterator(dir)) {
    auto entryName = entry.path().filename().string();
    if (equalsIgnoreCase(entryName, name)) {
      return entryName;
    }
  }
  return {};
}

static std::optional<std::filesystem::path>
toRealPath(const std::filesystem::path &inp) {
  if (inp.empty()) {
    return {};
  }

  std::filesystem::path result;
  for (auto elem : inp) {
    if (result.empty() || std::filesystem::exists(result / elem)) {
      result /= elem;
      continue;
    }

    auto icaseElem = findFileInDir(result, elem.string().c_str());
    if (!icaseElem) {
      return {};
    }

    result /= *icaseElem;
  }

  return result;
}

orbis::ErrorCode HostFsDevice::open(rx::Ref<orbis::File> *file,
                                    const char *path, std::uint32_t flags,
                                    std::uint32_t mode, orbis::Thread *thread) {
  auto realPath = hostPath + "/" + path;

  // The guest access mode values (read-only, write-only, read-write) match
  // the host ones.
  constexpr std::uint32_t kAccessMode =
      orbis::kOpenFlagWriteOnly | orbis::kOpenFlagReadWrite;
  unsigned realFlags = flags & kAccessMode;
  flags &= ~kAccessMode;

  static constexpr std::pair<std::uint32_t, unsigned> kFlagMap[] = {
      {orbis::kOpenFlagAppend, rpcsx::host::kOpenAppend},
      {orbis::kOpenFlagNonBlock, rpcsx::host::kOpenNonBlock},
      {orbis::kOpenFlagFsync, rpcsx::host::kOpenSync},
      {orbis::kOpenFlagAsync, rpcsx::host::kOpenAsync},
      {orbis::kOpenFlagTrunc, rpcsx::host::kOpenTruncate},
      {orbis::kOpenFlagCreat, rpcsx::host::kOpenCreate},
      {orbis::kOpenFlagExcl, rpcsx::host::kOpenExclusive},
      {orbis::kOpenFlagDirectory, rpcsx::host::kOpenDirectory},
  };

  for (auto [guestFlag, hostFlag] : kFlagMap) {
    if ((flags & guestFlag) != 0) {
      realFlags |= hostFlag;
      flags &= ~guestFlag;
    }
  }

  if (flags != 0) {
    ORBIS_LOG_NOTICE("host_open: unhandled open flags", flags);
  }

  auto openPath = std::filesystem::path(realPath);
  int hostFd = rpcsx::host::openFile(realPath.c_str(), realFlags, 0777);

  orbis::ErrorCode error{};
  if (hostFd < 0) {
    error = convertErrno();

    if (auto icaseRealPath = toRealPath(realPath)) {
      ORBIS_LOG_WARNING(__FUNCTION__, path, realPath.c_str(),
                        icaseRealPath->string());
      openPath = *icaseRealPath;
      hostFd = rpcsx::host::openFile(icaseRealPath->string().c_str(),
                                     realFlags, 0777);

      if (hostFd < 0) {
        ORBIS_LOG_ERROR("host_open failed", path, realPath.c_str(),
                        icaseRealPath->string(), error);
        return convertErrno();
      }
    }
  }
  if (hostFd < 0 && std::string_view(path).starts_with("system/common/font") &&
      (std::string_view(path).ends_with(".otf") ||
       std::string_view(path).ends_with(".ttf"))) {
    // Firmware dumps often lack some language fonts (the Korean
    // SCEPS4Yoongd-*), and ShellUI crashes when one is missing: use the base
    // font, which draws Latin text.
    auto fallback = hostPath + "/system/common/font/SST-Roman.otf";
    hostFd = rpcsx::host::openFile(fallback.c_str(), realFlags, 0777);
    if (hostFd >= 0) {
      ORBIS_LOG_WARNING("missing font, using SST-Roman.otf", path);
      openPath = fallback;
    }
  }
  if (hostFd < 0) {
    // A missing file is a normal answer (SQLite looks for journals often).
    if (error == orbis::ErrorCode::NOENT) {
      ORBIS_LOG_NOTICE("host_open failed", path, realPath.c_str(), error);
    } else {
      ORBIS_LOG_ERROR("host_open failed", path, realPath.c_str(), error);
    }
    return error;
  }

  orbis::kvector<orbis::Dirent> dirEntries;
  std::error_code ec;
  for (auto &hostEntry : std::filesystem::directory_iterator(openPath, ec)) {
    auto entryName = hostEntry.path().filename().string();

    if (entryName == ".rpcsx") {
      continue;
    }

    std::uint8_t type;
    if (hostEntry.is_symlink(ec) || hostEntry.is_directory(ec)) {
      type = orbis::kDtDir; // Assume symlinks to be dirs
    } else if (hostEntry.is_regular_file(ec)) {
      type = orbis::kDtReg;
    } else {
      ORBIS_LOG_ERROR("host_open: unknown directory entry type",
                      realPath.c_str(), entryName);
      continue;
    }

    auto &entry = dirEntries.emplace_back();
    entry.fileno = dirEntries.size(); // TODO
    entry.reclen = sizeof(entry);
    entry.namlen = entryName.length();
    entry.type = type;
    std::strncpy(entry.name, entryName.c_str(), sizeof(entry.name));
  }

  auto newFile = orbis::knew<HostFile>();
  newFile->hostFd = hostFd;
  newFile->dirEntries = std::move(dirEntries);
  newFile->ops = &hostOps;
  newFile->device = this;
  *file = newFile;
  return {};
}

orbis::ErrorCode HostFsDevice::unlink(const char *path, bool recursive,
                                      orbis::Thread *thread) {
  std::error_code ec;

  if (recursive) {
    std::filesystem::remove_all(hostPath + "/" + path, ec);
  } else {
    std::filesystem::remove(hostPath + "/" + path, ec);
  }

  return convertErrorCode(ec);
}

orbis::ErrorCode HostFsDevice::createSymlink(const char *linkPath,
                                             const char *target,
                                             orbis::Thread *thread) {
  std::error_code ec;
  createHostSymlink(std::filesystem::absolute(hostPath + "/" + linkPath),
                    hostPath + "/" + target, ec);
  return convertErrorCode(ec);
}

orbis::ErrorCode HostFsDevice::mkdir(const char *path, int mode,
                                     orbis::Thread *thread) {
  std::error_code ec;
  std::filesystem::create_directories(hostPath + "/" + path, ec);
  return convertErrorCode(ec);
}
orbis::ErrorCode HostFsDevice::rmdir(const char *path, orbis::Thread *thread) {
  std::error_code ec;
  std::filesystem::remove_all(hostPath + "/" + path, ec);
  return convertErrorCode(ec);
}
orbis::ErrorCode HostFsDevice::rename(const char *from, const char *to,
                                      orbis::Thread *thread) {
  std::error_code ec;
  std::filesystem::rename(hostPath + "/" + from, hostPath + "/" + to, ec);
  return convertErrorCode(ec);
}

orbis::File *createHostFile(int hostFd, rx::Ref<orbis::IoDevice> device,
                            bool alignTruncate) {
  auto newFile = orbis::knew<HostFile>();
  newFile->hostFd = hostFd;
  newFile->ops = &hostOps;
  newFile->device = device;
  newFile->alignTruncate = alignTruncate;
  return newFile;
}

struct FdWrapDevice : public orbis::IoDevice {
  int fd;

  orbis::ErrorCode open(rx::Ref<orbis::File> *file, const char *path,
                        std::uint32_t flags, std::uint32_t mode,
                        orbis::Thread *thread) override {
    *file = createHostFile(fd, this);
    static_cast<HostFile *>(file->get())->closeOnExit = false;
    return {};
  }
};

orbis::IoDevice *createFdWrapDevice(int fd) {
  auto result = orbis::knew<FdWrapDevice>();
  result->fd = fd;
  return result;
}
