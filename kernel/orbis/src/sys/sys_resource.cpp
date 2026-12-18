#include "rpcsx/host/Thread.hpp"
#include "sys/sysproto.hpp"
#include "thread/Process.hpp"
#include "thread/Thread.hpp"
#include "utils/Logs.hpp"
#include <cerrno>

namespace orbis {
struct rlimit {
  int64_t softLimit;
  int64_t hardLimit;
};
} // namespace orbis

orbis::SysResult orbis::sys_getpriority(Thread *thread, sint which, sint who) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_setpriority(Thread *thread, sint which, sint who,
                                        sint prio) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_rtprio_thread(Thread *thread, sint function,
                                          lwpid_t lwpid,
                                          ptr<struct rtprio> rtp) {
  ORBIS_LOG_ERROR(__FUNCTION__, function, lwpid, rtp->prio, rtp->type);
  thread->where();

  rx::Ref<Thread> targetThread;
  if (lwpid == thread->tid || lwpid == -1) {
    targetThread = thread;
  } else {
    targetThread = thread->tproc->threadsMap.get(lwpid - thread->tproc->pid);
    if (targetThread == nullptr) {
      return ErrorCode::SRCH;
    }
  }
  if (function == 0) {
    return orbis::uwrite(rtp, targetThread->prio);
  } else if (function == 1) {
    ORBIS_RET_ON_ERROR(orbis::uread(targetThread->prio, rtp));

    if (targetThread->getNativeHandle() == std::thread::native_handle_type{}) {
      // Host thread not started yet: keep the guest priority, skip the host
      // scheduler (calling pthread_setschedparam on a null handle crashed).
      return {};
    }

    if (rpcsx::host::setThreadPriority(targetThread->getNativeHandle(),
                                       targetThread->prio.prio)) {
      ORBIS_LOG_ERROR(__FUNCTION__, "set host priority", targetThread->tid,
                      targetThread->prio.prio, targetThread->prio.type);
    } else {
      ORBIS_LOG_ERROR(__FUNCTION__, "failed to set host priority",
                      targetThread->tid, targetThread->prio.prio,
                      targetThread->prio.type, errno);
    }
  }
  return {};
}
orbis::SysResult orbis::sys_rtprio(Thread *thread, sint function, pid_t pid,
                                   ptr<struct rtprio> rtp) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_setrlimit(Thread *thread, uint which,
                                      ptr<struct rlimit> rlp) {
  return ErrorCode::NOSYS;
}
orbis::SysResult orbis::sys_getrlimit(Thread *thread, uint which,
                                      ptr<struct rlimit> rlp) {
  switch (which) {
  case 0: { // cpu
    break;
  }
  case 1: { // fsize
    break;
  }
  case 2: { // data
    break;
  }
  case 3: { // stack
    // FreeBSD's amd64 defaults. Mono caps every managed thread's stack at
    // this hard limit: 4096 gave ShellUI's job threads 16 KiB stacks, and
    // the user list query overflowed one after the initial setup.
    rlp->softLimit = 8 * 1024 * 1024;
    rlp->hardLimit = 512 * 1024 * 1024;
    return {};
  }
  case 4: { // core
    break;
  }
  case 5: { // rss
    break;
  }
  case 6: { // memlock
    break;
  }
  case 7: { // nproc
    break;
  }
  case 8: { // nofile
    break;
  }
  case 9: { // sbsize
    break;
  }
  case 10: { // vmem
    break;
  }
  case 11: { // npts
    break;
  }
  case 12: { // swap
    break;
  }

  default:
    return ErrorCode::INVAL;
  }

  rlp->softLimit = 4096;
  rlp->hardLimit = 4096;

  return {};
}
orbis::SysResult orbis::sys_getrusage(Thread *thread, sint who,
                                      ptr<struct rusage> rusage) {
  return {};
}
