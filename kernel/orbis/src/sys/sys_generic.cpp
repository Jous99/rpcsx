#include "file.hpp"
#include "orbis/utils/Logs.hpp"
#include "sys/sysproto.hpp"
#include "thread/Process.hpp"
#include "thread/Thread.hpp"
#include "uio.hpp"
#include <chrono>
#include <cstring>
#include <sstream>
#include <thread>

orbis::SysResult orbis::sys_read(Thread *thread, sint fd, ptr<void> buf,
                                 size_t nbyte) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto read = file->ops->read;
  if (read == nullptr) {
    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);
  IoVec vec{.base = (void *)buf, .len = nbyte};

  Uio io{
      .offset = file->nextOff,
      .iov = &vec,
      .iovcnt = 1,
      .segflg = UioSeg::UserSpace,
      .rw = UioRw::Read,
      .td = thread,
  };

  auto error = read(file.get(), &io, thread);
  if (error != ErrorCode{} && error != ErrorCode::AGAIN) {
    if (error == ErrorCode::BUSY) {
      return SysResult::notAnError(error);
    }

    return error;
  }

  auto cnt = io.offset - file->nextOff;
  file->nextOff = io.offset;

  // ORBIS_LOG_ERROR(__FUNCTION__, fd, buf, nbyte, cnt);
  thread->retval[0] = cnt;
  return {};
}
orbis::SysResult orbis::sys_pread(Thread *thread, sint fd, ptr<void> buf,
                                  size_t nbyte, off_t offset) {
  // ORBIS_LOG_ERROR(__FUNCTION__, fd, buf, nbyte, offset);
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto read = file->ops->read;
  if (read == nullptr) {
    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);
  IoVec vec{.base = (void *)buf, .len = nbyte};

  Uio io{
      .offset = static_cast<std::uint64_t>(offset),
      .iov = &vec,
      .iovcnt = 1,
      .segflg = UioSeg::UserSpace,
      .rw = UioRw::Read,
      .td = thread,
  };

  auto error = read(file.get(), &io, thread);
  if (error != ErrorCode{} && error != ErrorCode::AGAIN) {
    return error;
  }

  thread->retval[0] = io.offset - offset;
  return {};
}
orbis::SysResult orbis::sys_freebsd6_pread(Thread *thread, sint fd,
                                           ptr<void> buf, size_t nbyte, sint,
                                           off_t offset) {
  return sys_pread(thread, fd, buf, nbyte, offset);
}
orbis::SysResult orbis::sys_readv(Thread *thread, sint fd, ptr<IoVec> iovp,
                                  uint iovcnt) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto read = file->ops->read;
  if (read == nullptr) {
    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);

  Uio io{
      .offset = file->nextOff,
      .iov = iovp,
      .iovcnt = iovcnt,
      .segflg = UioSeg::UserSpace,
      .rw = UioRw::Read,
      .td = thread,
  };

  auto error = read(file.get(), &io, thread);
  if (error != ErrorCode{} && error != ErrorCode::AGAIN) {
    return error;
  }

  auto cnt = io.offset - file->nextOff;
  file->nextOff = io.offset;
  thread->retval[0] = cnt;
  return {};
}
orbis::SysResult orbis::sys_preadv(Thread *thread, sint fd, ptr<IoVec> iovp,
                                   uint iovcnt, off_t offset) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto read = file->ops->read;
  if (read == nullptr) {
    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);

  Uio io{
      .offset = static_cast<std::uint64_t>(offset),
      .iov = iovp,
      .iovcnt = iovcnt,
      .segflg = UioSeg::UserSpace,
      .rw = UioRw::Read,
      .td = thread,
  };

  auto error = read(file.get(), &io, thread);
  if (error != ErrorCode{} && error != ErrorCode::AGAIN) {
    return error;
  }

  thread->retval[0] = io.offset - offset;
  return {};
}
orbis::SysResult orbis::sys_write(Thread *thread, sint fd, ptr<const void> buf,
                                  size_t nbyte) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto write = file->ops->write;
  if (write == nullptr) {
    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);
  IoVec vec{.base = (void *)buf, .len = nbyte};

  Uio io{
      .offset = file->nextOff,
      .iov = &vec,
      .iovcnt = 1,
      .segflg = UioSeg::UserSpace,
      .rw = UioRw::Write,
      .td = thread,
  };

  auto error = write(file.get(), &io, thread);
  if (error != ErrorCode{} && error != ErrorCode::AGAIN) {
    return error;
  }

  auto cnt = io.offset - file->nextOff;
  file->nextOff = io.offset;

  thread->retval[0] = cnt;
  return {};
}
orbis::SysResult orbis::sys_pwrite(Thread *thread, sint fd, ptr<const void> buf,
                                   size_t nbyte, off_t offset) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto write = file->ops->write;
  if (write == nullptr) {
    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);
  IoVec vec{.base = (void *)buf, .len = nbyte};

  Uio io{
      .offset = static_cast<std::uint64_t>(offset),
      .iov = &vec,
      .iovcnt = 1,
      .segflg = UioSeg::UserSpace,
      .rw = UioRw::Write,
      .td = thread,
  };

  auto error = write(file.get(), &io, thread);
  if (error != ErrorCode{} && error != ErrorCode::AGAIN) {
    return error;
  }

  thread->retval[0] = io.offset - offset;
  return {};
}
orbis::SysResult orbis::sys_freebsd6_pwrite(Thread *thread, sint fd,
                                            ptr<const void> buf, size_t nbyte,
                                            sint, off_t offset) {
  return sys_pwrite(thread, fd, buf, nbyte, offset);
}
orbis::SysResult orbis::sys_writev(Thread *thread, sint fd, ptr<IoVec> iovp,
                                   uint iovcnt) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto write = file->ops->write;
  if (write == nullptr) {
    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);

  Uio io{
      .offset = file->nextOff,
      .iov = iovp,
      .iovcnt = iovcnt,
      .segflg = UioSeg::UserSpace,
      .rw = UioRw::Write,
      .td = thread,
  };

  auto error = write(file.get(), &io, thread);
  if (error != ErrorCode{} && error != ErrorCode::AGAIN) {
    return error;
  }

  auto cnt = io.offset - file->nextOff;
  file->nextOff = io.offset;

  thread->retval[0] = cnt;
  return {};
}
orbis::SysResult orbis::sys_pwritev(Thread *thread, sint fd, ptr<IoVec> iovp,
                                    uint iovcnt, off_t offset) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto write = file->ops->write;
  if (write == nullptr) {
    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);

  Uio io{
      .offset = static_cast<std::uint64_t>(offset),
      .iov = iovp,
      .iovcnt = iovcnt,
      .segflg = UioSeg::UserSpace,
      .rw = UioRw::Write,
      .td = thread,
  };
  auto error = write(file.get(), &io, thread);
  if (error != ErrorCode{} && error != ErrorCode::AGAIN) {
    return error;
  }

  thread->retval[0] = io.offset - offset;
  return {};
}
orbis::SysResult orbis::sys_ftruncate(Thread *thread, sint fd, off_t length) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto truncate = file->ops->truncate;
  if (truncate == nullptr) {
    return ErrorCode::NOTSUP;
  }

  ORBIS_LOG_WARNING(__FUNCTION__, fd, length);
  std::lock_guard lock(file->mtx);
  return truncate(file.get(), length, thread);
}
orbis::SysResult orbis::sys_freebsd6_ftruncate(Thread *thread, sint fd, sint,
                                               off_t length) {
  return sys_ftruncate(thread, fd, length);
}
orbis::SysResult orbis::sys_ioctl(Thread *thread, sint fd, ulong com,
                                  caddr_t data) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto ioctl = file->ops->ioctl;
  if (ioctl == nullptr) {
    if (auto device = file->device.get()) {
      return device->ioctl(com, data, thread);
    }

    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);
  return ioctl(file.get(), com, data, thread);
}
// select() over the descriptors whose file has a poll op (host sockets);
// any other descriptor never becomes ready. `timeout` < 0 waits forever.
static orbis::SysResult selectFiles(orbis::Thread *thread, orbis::sint nd,
                                   orbis::ptr<void> in, orbis::ptr<void> ou,
                                   orbis::ptr<void> ex,
                                   std::chrono::nanoseconds timeout) {
  using namespace orbis;
  if (nd < 0) {
    return ErrorCode::INVAL;
  }
  nd = std::min(nd, 1024);
  auto bytes = static_cast<std::size_t>((nd + 63) / 64) * 8;

  // FreeBSD poll events checked for the read and write sets.
  constexpr std::uint32_t kEvents[] = {1, 4};
  ptr<void> sets[] = {in, ou};
  std::byte want[2][128]{};
  for (int i = 0; i < 2; ++i) {
    if (sets[i] != nullptr) {
      ORBIS_RET_ON_ERROR(ureadRaw(want[i], sets[i], bytes));
    }
  }

  auto deadline = std::chrono::steady_clock::now() + timeout;
  while (true) {
    std::byte ready[2][128]{};
    int count = 0;
    for (int i = 0; i < 2; ++i) {
      for (sint fd = 0; fd < nd; ++fd) {
        if ((std::to_integer<int>(want[i][fd / 8]) & (1 << (fd % 8))) == 0) {
          continue;
        }
        auto file = thread->tproc->fileDescriptors.get(fd);
        if (file == nullptr) {
          return ErrorCode::BADF;
        }
        if (file->ops != nullptr && file->ops->poll != nullptr &&
            file->ops->poll(file.get(), kEvents[i], thread) == ErrorCode{}) {
          ready[i][fd / 8] |= std::byte(1 << (fd % 8));
          ++count;
        }
      }
    }

    if (count > 0 || (timeout.count() >= 0 &&
                      std::chrono::steady_clock::now() >= deadline)) {
      for (int i = 0; i < 2; ++i) {
        if (sets[i] != nullptr) {
          ORBIS_RET_ON_ERROR(uwriteRaw(sets[i], ready[i], bytes));
        }
      }
      if (ex != nullptr) {
        std::byte none[128]{};
        ORBIS_RET_ON_ERROR(uwriteRaw(ex, none, bytes));
      }
      thread->retval[0] = count;
      return {};
    }

    orbis::scoped_unblock_now unblock;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

orbis::SysResult orbis::sys_pselect(Thread *thread, sint nd, ptr<fd_set> in,
                                    ptr<fd_set> ou, ptr<fd_set> ex,
                                    ptr<const timespec> ts,
                                    ptr<const sigset_t> sm) {
  std::chrono::nanoseconds timeout{-1};
  if (ts != nullptr) {
    timespec value;
    ORBIS_RET_ON_ERROR(uread(value, ts));
    if (value.sec < 0 || value.nsec < 0 || value.nsec >= 1'000'000'000) {
      return ErrorCode::INVAL;
    }
    timeout = std::chrono::seconds(value.sec) +
              std::chrono::nanoseconds(value.nsec);
  }
  return selectFiles(thread, nd, in, ou, ex, timeout);
}
orbis::SysResult orbis::sys_select(Thread *thread, sint nd,
                                   ptr<struct fd_set_t> in,
                                   ptr<struct fd_set_t> out,
                                   ptr<struct fd_set_t> ex,
                                   ptr<struct timeval> tv) {
  std::chrono::nanoseconds timeout{-1};
  if (tv != nullptr) {
    timeval value;
    ORBIS_RET_ON_ERROR(uread(value, tv));
    if (value.tv_sec < 0 || value.tv_usec < 0 || value.tv_usec >= 1'000'000) {
      return ErrorCode::INVAL;
    }
    timeout = std::chrono::seconds(value.tv_sec) +
              std::chrono::microseconds(value.tv_usec);
  }
  return selectFiles(thread, nd, in, out, ex, timeout);
}
namespace orbis {
struct pollfd {
  sint fd;
  sshort events;
  sshort revents;
};
} // namespace orbis

// Same readiness rules as selectFiles(). fs_cleaner sleeps forever with
// poll(NULL, 0, -1); NOSYS made it exit, and SceSysCore then shut the
// system down for a missing daemon (CE-33021-9).
orbis::SysResult orbis::sys_poll(Thread *thread, ptr<struct pollfd> fds,
                                 uint nfds, sint timeout) {
  if (nfds > 1024) {
    return ErrorCode::INVAL;
  }

  auto deadline = std::chrono::steady_clock::now() +
                  std::chrono::milliseconds(timeout);
  while (true) {
    int count = 0;
    for (uint i = 0; i < nfds; ++i) {
      pollfd entry;
      ORBIS_RET_ON_ERROR(uread(entry, fds + i));
      entry.revents = 0;
      if (entry.fd >= 0) {
        auto file = thread->tproc->fileDescriptors.get(entry.fd);
        if (file == nullptr) {
          entry.revents = 0x20; // POLLNVAL
        } else if (file->ops != nullptr && file->ops->poll != nullptr) {
          for (sshort event : {sshort(1), sshort(4)}) {
            if ((entry.events & event) &&
                file->ops->poll(file.get(), event, thread) == ErrorCode{}) {
              entry.revents |= event;
            }
          }
        }
      }
      if (entry.revents != 0) {
        ++count;
      }
      ORBIS_RET_ON_ERROR(uwrite(fds + i, entry));
    }

    if (count > 0 ||
        (timeout >= 0 && std::chrono::steady_clock::now() >= deadline)) {
      thread->retval[0] = count;
      return {};
    }

    orbis::scoped_unblock_now unblock;
    std::this_thread::sleep_for(std::chrono::milliseconds(nfds ? 2 : 100));
  }
}
orbis::SysResult orbis::sys_openbsd_poll(Thread *thread, ptr<struct pollfd> fds,
                                         uint nfds, sint timeout) {
  return ErrorCode::NOSYS;
}

orbis::SysResult orbis::sys_nlm_syscall(Thread *thread, sint debug_level,
                                        sint grace_period, sint addr_count,
                                        ptr<ptr<char>> addrs) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_nfssvc(Thread *thread, sint flag, caddr_t argp) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_sysarch(Thread *thread, sint op, ptr<char> parms) {
  if (op == 129) {
    uint64_t fs;
    if (auto error = uread(fs, (ptr<uint64_t>)parms); error != ErrorCode{})
      return error;
    ORBIS_LOG_WARNING("sys_sysarch: set FS", (std::size_t)fs);
    thread->fsBase = fs;
    return {};
  }

  ORBIS_LOG_WARNING(__FUNCTION__, op, parms);
  return {};
}
orbis::SysResult orbis::sys_nnpfs_syscall(Thread *thread, sint operation,
                                          ptr<char> a_pathP, sint opcode,
                                          ptr<void> a_paramsP,
                                          sint a_followSymlinks) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_afs3_syscall(Thread *thread, slong syscall,
                                         slong param1, slong param2,
                                         slong param3, slong param4,
                                         slong param5, slong param6) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_gssd_syscall(Thread *thread, ptr<char> path) {
  return ErrorCode::NOSYS;
}
