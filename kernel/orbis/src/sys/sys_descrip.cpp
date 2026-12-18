#include "file.hpp"
#include "orbis/utils/Logs.hpp"
#include "rpcsx/host/File.hpp"
#include "stat.hpp"
#include "sys/sysproto.hpp"
#include "thread/Process.hpp"
#include "thread/Thread.hpp"
#include <cerrno>
#include <chrono>
#include <thread>

orbis::SysResult orbis::sys_getdtablesize(Thread *thread) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_dup2(Thread *thread, uint from, uint to) {
  auto file = thread->tproc->fileDescriptors.get(from);

  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  thread->tproc->fileDescriptors.close(to);
  thread->tproc->fileDescriptors.insert(to, file);
  return {};
}
orbis::SysResult orbis::sys_dup(Thread *thread, uint fd) {
  auto file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }
  thread->retval[0] = thread->tproc->fileDescriptors.insert(std::move(file));
  return {};
}
orbis::SysResult orbis::sys_fcntl(Thread *thread, sint fd, sint cmd,
                                  slong arg) {
  // Record locks: F_GETLK (11), F_SETLK (12), F_SETLKW (13). ShellCore and
  // ShellUI share SQLite databases, which went corrupt without them.
  if (cmd >= 11 && cmd <= 13) {
    struct Flock {
      slong start;
      slong len;
      sint pid;
      sshort type; // F_RDLCK 1, F_UNLCK 2, F_WRLCK 3
      sshort whence;
      sint sysid;
    };
    static_assert(sizeof(Flock) == 0x20);

    auto file = thread->tproc->fileDescriptors.get(fd);
    if (file == nullptr) {
      return ErrorCode::BADF;
    }
    Flock lock;
    ORBIS_RET_ON_ERROR(uread(lock, ptr<Flock>(arg)));
    if (file->hostFd < 0 || lock.whence != 0 /* SEEK_SET */) {
      if (cmd == 11) {
        lock.type = 2;
        return uwrite(ptr<Flock>(arg), lock);
      }
      return {};
    }

    int type = lock.type == 1 ? 1 : lock.type == 3 ? 2 : 0;
    if (cmd == 11) {
      if (rpcsx::host::canLockFile(file->hostFd, lock.start, lock.len, type)) {
        lock.type = 2;
      }
      return uwrite(ptr<Flock>(arg), lock);
    }

    while (!rpcsx::host::lockFile(file->hostFd, lock.start, lock.len, type)) {
      if (errno != EAGAIN) {
        return ErrorCode::INVAL;
      }
      if (cmd == 12) {
        return ErrorCode::AGAIN;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return {};
  }
  ORBIS_LOG_TODO(__FUNCTION__, fd, cmd, arg);
  return {};
}
orbis::SysResult orbis::sys_close(Thread *thread, sint fd) {
  // ORBIS_LOG_NOTICE(__FUNCTION__, fd);
  if (thread->tproc->fileDescriptors.close(fd)) {
    return {};
  }

  return ErrorCode::BADF;
}
orbis::SysResult orbis::sys_closefrom(Thread *thread, sint lowfd) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_fstat(Thread *thread, sint fd, ptr<Stat> ub) {
  rx::Ref<File> file = thread->tproc->fileDescriptors.get(fd);
  if (file == nullptr) {
    return ErrorCode::BADF;
  }

  auto stat = file->ops->stat;
  if (stat == nullptr) {
    return ErrorCode::NOTSUP;
  }

  std::lock_guard lock(file->mtx);
  Stat _ub;
  auto result = uread(_ub, ub);
  if (result != ErrorCode{}) {
    return result;
  }

  result = stat(file.get(), &_ub, thread);
  if (result != ErrorCode{}) {
    return result;
  }

  return uwrite(ub, _ub);
}
orbis::SysResult orbis::sys_nfstat(Thread *thread, sint fd,
                                   ptr<struct nstat> sb) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_fpathconf(Thread *thread, sint fd, sint name) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_flock(Thread *thread, sint fd, sint how) {
  return ErrorCode::NOSYS;
}
