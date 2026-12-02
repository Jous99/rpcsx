#include "KernelAllocator.hpp"
#include "KernelContext.hpp"
#include "sys/sysproto.hpp"

#include "thread/Process.hpp"
#include "utils/Logs.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <vector>
#include <list>
#include <span>
#include <poll.h>
#include <sys/select.h>

orbis::SysResult orbis::sys_kqueue(Thread *thread) {
  auto queue = knew<KQueue>();
  if (queue == nullptr) {
    return ErrorCode::NOMEM;
  }

  auto fd = thread->tproc->fileDescriptors.insert(queue);
  ORBIS_LOG_TODO(__FUNCTION__, fd);
  thread->retval[0] = fd;
  return {};
}

orbis::SysResult orbis::sys_kqueueex(Thread *thread, ptr<char> name,
                                     sint flags) {
  auto queue = knew<KQueue>();
  if (queue == nullptr) {
    return ErrorCode::NOMEM;
  }

  auto fd = thread->tproc->fileDescriptors.insert(queue);
  if (name != nullptr) {
    queue->name = name;
  }
  ORBIS_LOG_TODO(__FUNCTION__, name, flags, fd);
  thread->retval[0] = fd;
  return {};
}

static bool isReadEventTriggered(int hostFd) {
  fd_set fds{};
  FD_SET(hostFd, &fds);
  timeval timeout{};
  if (::select(hostFd + 1, &fds, nullptr, nullptr, &timeout) < 0) {
    return false;
  }

  return FD_ISSET(hostFd, &fds);
}

static bool isWriteEventTriggered(int hostFd) {
  fd_set fds{};
  FD_SET(hostFd, &fds);
  timeval timeout{};
  if (::select(hostFd + 1, nullptr, &fds, nullptr, &timeout) < 0) {
    return false;
  }

  return FD_ISSET(hostFd, &fds);
}

namespace orbis {
static SysResult keventChange(KQueue *kq, KEvent &change, Thread *thread) {
  auto nodeIt = kq->notes.end();
  for (auto it = kq->notes.begin(); it != kq->notes.end(); ++it) {
    if (it->event.ident == change.ident && it->event.filter == change.filter) {
      nodeIt = it;
      break;
    }
  }

  if (change.flags & kEvDelete) {
    if (nodeIt == kq->notes.end()) {
      return orbis::ErrorCode::NOENT;
    }

    kq->notes.erase(nodeIt);
    nodeIt = kq->notes.end();
  }

  std::unique_lock<rx::shared_mutex> noteLock;
  if (change.flags & kEvAdd) {
    if (nodeIt == kq->notes.end()) {
      auto &note = kq->notes.emplace_front();
      note.event.flags &= ~(kEvAdd | kEvDelete | kEvDisable | kEvEnable);
      note.queue = kq;
      note.event = change;
      note.enabled = true;
      nodeIt = kq->notes.begin();

      if (change.filter == kEvFiltProc) {
        auto process = findProcessById(change.ident);
        if (process == nullptr) {
          return ErrorCode::SRCH;
        }

        noteLock = std::unique_lock(nodeIt->mutex);

        std::unique_lock lock(process->event.mutex);
        process->event.notes.insert(&*nodeIt);
        nodeIt->linked = process;
        if ((change.fflags & orbis::kNoteExit) != 0 &&
            process->exitStatus.has_value()) {
          note.event.data = *process->exitStatus;
          note.triggered = true;
          kq->cv.notify_all(kq->mtx);
        }
      } else if (change.filter == kEvFiltRead ||
                 change.filter == kEvFiltWrite) {
        auto fd = thread->tproc->fileDescriptors.get(change.ident);

        if (fd == nullptr) {
          return ErrorCode::BADF;
        }

        nodeIt->file = fd;

        if (auto eventEmitter = fd->event) {
          eventEmitter->subscribe(&*nodeIt);
          nodeIt->triggered = change.filter != kEvFiltRead ||
                              fd->readTriggeredOnSubscribe;
          kq->cv.notify_all(kq->mtx);
        } else if (note.file->hostFd < 0) {
          ORBIS_LOG_ERROR("Unimplemented event emitter", change.ident);
        }
      } else if (change.filter == kEvFiltGraphicsCore ||
                 change.filter == kEvFiltDisplay) {
        g_context->deviceEventEmitter->subscribe(&*nodeIt);
      }
    }
  }

  if (nodeIt == kq->notes.end()) {
    if (change.flags & kEvDelete) {
      return {};
    }

    return orbis::ErrorCode::NOENT;
  }

  if (change.filter == kEvFiltDisplay || change.filter == kEvFiltGraphicsCore) {
    change.flags |= kEvClear;
  }

  if (!noteLock.owns_lock()) {
    noteLock = std::unique_lock(nodeIt->mutex);
  }

  if (change.flags & kEvDisable) {
    nodeIt->enabled = false;
  }
  if (change.flags & kEvEnable) {
    nodeIt->enabled = true;
  }
  if (change.flags & kEvClear) {
    nodeIt->triggered = false;
  }

  if (change.filter == kEvFiltUser) {
    auto fflags = 0;
    switch (change.fflags & kNoteFFCtrlMask) {
    case kNoteFFAnd:
      fflags = nodeIt->event.fflags & change.fflags;
      break;
    case kNoteFFOr:
      fflags = nodeIt->event.fflags | change.fflags;
      break;
    case kNoteFFCopy:
      fflags = change.fflags;
      break;
    }

    nodeIt->event.fflags =
        (nodeIt->event.fflags & ~kNoteFFlagsMask) | (fflags & kNoteFFlagsMask);

    if (change.fflags & kNoteTrigger) {
      nodeIt->event.udata = change.udata;
      nodeIt->triggered = true;
      kq->cv.notify_all(kq->mtx);
    }
  } else if (change.filter == kEvFiltDisplay && change.ident >> 48 == 0x6301) {
    nodeIt->triggered = true;
    kq->cv.notify_all(kq->mtx);
  } else if (change.filter == kEvFiltGraphicsCore && change.ident == 0x84) {
    nodeIt->triggered = true;
    nodeIt->event.data |= 1000ull << 16; // clock

    kq->cv.notify_all(kq->mtx);
  } else if (g_context->fwType == FwType::Ps5 &&
             change.filter == kEvFiltGraphicsCore && change.ident == 0) {
    nodeIt->triggered = true;
    kq->cv.notify_all(kq->mtx);
  }

  return {};
}

static orbis::ErrorCode ureadTimespec(orbis::timespec &ts,
                                      orbis::ptr<const orbis::timespec> addr) {
  orbis::ErrorCode error = uread(ts, addr);
  if (error != orbis::ErrorCode{})
    return error;
  if (ts.sec < 0 || ts.nsec < 0 || ts.nsec > 1000000000) {
    return orbis::ErrorCode::INVAL;
  }

  return {};
}
} // namespace orbis

orbis::SysResult orbis::sys_kevent(Thread *thread, sint fd,
                                   ptr<KEvent> changelist, sint nchanges,
                                   ptr<KEvent> eventlist, sint nevents,
                                   ptr<const timespec> timeout) {
  // ORBIS_LOG_TODO(__FUNCTION__, fd, changelist, nchanges, eventlist, nevents,
  //                timeout);
  auto kq = thread->tproc->fileDescriptors.get(fd).cast<KQueue>();
  if (kq == nullptr) {
    return orbis::ErrorCode::BADF;
  }

  {
    std::lock_guard lock(kq->mtx);

    if (nchanges != 0) {
      for (auto &changePtr : std::span(changelist, nchanges)) {
        KEvent change;
        ORBIS_RET_ON_ERROR(uread(change, &changePtr));
        if (change.filter != kEvFiltUser) {
          ORBIS_LOG_NOTICE(__FUNCTION__, fd, change.ident, change.filter,
                           change.flags, change.fflags, change.data,
                           change.udata);
        }
        if (traceGcEvents() && change.filter == kEvFiltGraphicsCore) {
          std::fprintf(stderr,
                       "[gcev] %.3f change pid %d fd %d ident %#llx flags %#x "
                       "queue %p\n",
                       gcEventNowMs(), int(thread->tproc->pid), fd,
                       (unsigned long long)change.ident, change.flags,
                       static_cast<void *>(kq.get()));
        }
        if (auto result = keventChange(kq.get(), change, thread);
            result.value() != 0) {
          return result;
        }
      }

      kq->cv.notify_all(kq->mtx);
    }
  }

  if (nevents == 0) {
    return {};
  }

  using clock = std::chrono::high_resolution_clock;
  clock::time_point timeoutPoint = clock::time_point::max();
  if (timeout != nullptr) {
    timespec _timeout;
    auto result = ureadTimespec(_timeout, timeout);
    if (result != ErrorCode{}) {
      return result;
    }

    __uint128_t nsec = _timeout.sec;
    nsec *= 1000'000'000;
    nsec += _timeout.nsec;

    // FreeBSD rounds kevent timeouts up to the scheduler tick. Honouring
    // sub-millisecond timeouts exactly turned ShellCore's SceNetCtl 100 us
    // polling into ~16k kevent calls per second.
    if (nsec != 0 && nsec < 1'000'000) {
      nsec = 1'000'000;
    }

    if (nsec < INT64_MAX) {
      auto now = clock::now();
      auto nowValue = now.time_since_epoch().count();

      if (nowValue <= nowValue + nsec) {
        timeoutPoint = now + std::chrono::nanoseconds(nsec);
      }
    }
  }

  std::vector<KEvent> result;
  result.reserve(nevents);

  ErrorCode errorCode{};

  // Host fds (sockets, pipes) a note waits on. They have no wakeup path into
  // kq->cv, so instead of spinning on them we block in ppoll() for a short
  // slice and re-check the queue afterwards.
  std::vector<::pollfd> hostPollFds;

  while (true) {
    bool canSleep = true;
    hostPollFds.clear();

    {
      std::lock_guard lock(kq->mtx);
      while (result.size() < nevents && !kq->triggeredEvents.empty()) {
        result.push_back(kq->triggeredEvents.back());
        kq->triggeredEvents.pop_back();
      }

      if (result.empty()) {
        for (auto it = kq->notes.begin(); it != kq->notes.end();) {
          auto &note = *it;
          bool erase = false;
          {
            std::lock_guard lock(note.mutex);

            if (!note.triggered) {
              if (note.event.filter == kEvFiltRead) {
                if (note.file->hostFd >= 0) {
                  if (isReadEventTriggered(note.file->hostFd)) {
                    note.triggered = true;
                  } else {
                    canSleep = false;
                    hostPollFds.push_back(::pollfd{note.file->hostFd, POLLIN, 0});
                  }
                }
              } else if (note.event.filter == kEvFiltWrite) {
                if (note.file->hostFd >= 0) {
                  if (isWriteEventTriggered(note.file->hostFd)) {
                    note.triggered = true;
                  } else {
                    canSleep = false;
                    hostPollFds.push_back(::pollfd{note.file->hostFd, POLLOUT, 0});
                  }
                }
              }
            }

            if (note.enabled && note.triggered) {
              result.push_back(note.event);

              // Display and graphics core events are edge triggered. So is
              // any note registered with EV_CLEAR (as in FreeBSD): without
              // this, user events and the 0x84 clock event stayed triggered
              // and every kevent() returned at once, spinning their waiters.
              // RPCSX_LEGACY_KEVENT=1 restores the old behaviour (0x84 and
              // EV_CLEAR notes stay triggered) for A/B testing.
              static const bool legacyKevent =
                  std::getenv("RPCSX_LEGACY_KEVENT") != nullptr;
              if (legacyKevent) {
                if (note.event.filter == kEvFiltDisplay ||
                    (note.event.filter == kEvFiltGraphicsCore &&
                     note.event.ident != 0x84)) {
                  note.triggered = false;
                }
              } else if (note.event.filter == kEvFiltDisplay ||
                         note.event.filter == kEvFiltGraphicsCore ||
                         (note.event.flags & kEvClear)) {
                note.triggered = false;
              }

              if (note.event.flags & kEvDispatch) {
                note.enabled = false;
              }

              if (note.event.flags & kEvOneshot) {
                erase = true;
              }

              if (note.event.filter == kEvFiltRead ||
                  note.event.filter == kEvFiltWrite) {
                note.triggered = false;
              }
            }
          }

          if (erase) {
            it = kq->notes.erase(it);
          } else {
            ++it;
          }
        }

        while (result.size() > nevents) {
          kq->triggeredEvents.push_back(result.back());
          result.pop_back();
        }
      }
    }

    if (!result.empty()) {
      break;
    }

    // Wait on host fds for at most this long, so events posted through kq->cv
    // meanwhile are still picked up quickly.
    constexpr auto kHostPollSlice = std::chrono::milliseconds(1);
    auto pollHostFds = [&](std::chrono::nanoseconds wait) {
      ::timespec ts{
          .tv_sec = static_cast<time_t>(wait.count() / 1'000'000'000),
          .tv_nsec = static_cast<long>(wait.count() % 1'000'000'000),
      };
      orbis::scoped_unblock unblock;
      ::ppoll(hostPollFds.data(), hostPollFds.size(), &ts, nullptr);
    };

    static const bool legacyKeventPoll =
        std::getenv("RPCSX_LEGACY_KEVENT") != nullptr;
    if (!canSleep && legacyKeventPoll) {
      if (timeoutPoint != clock::time_point::max()) {
        if (clock::now() >= timeoutPoint) {
          errorCode = ErrorCode::TIMEDOUT;
          break;
        }
      } else {
        std::this_thread::sleep_for(std::chrono::microseconds(30));
      }
      continue;
    }

    if (!canSleep) {
      auto wait = std::chrono::nanoseconds(kHostPollSlice);
      if (timeoutPoint != clock::time_point::max()) {
        auto now = clock::now();
        if (now >= timeoutPoint) {
          errorCode = ErrorCode::TIMEDOUT;
          break;
        }
        wait = std::min(wait, std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  timeoutPoint - now));
      }
      pollHostFds(wait);
      continue;
    }

    if (timeoutPoint != clock::time_point::max()) {
      std::lock_guard lock(kq->mtx);
      auto now = clock::now();

      if (now >= timeoutPoint) {
        errorCode = ErrorCode::TIMEDOUT;
        break;
      }

      auto waitTimeout = std::chrono::duration_cast<std::chrono::microseconds>(
          timeoutPoint - now);
      if (waitTimeout.count() > 1000) {
        orbis::scoped_unblock unblock;
        kq->cv.wait(kq->mtx, waitTimeout.count());
      } else {
        kq->cv.wait(kq->mtx, waitTimeout.count());
      }
    } else {
      std::lock_guard lock(kq->mtx);
      orbis::scoped_unblock unblock;
      kq->cv.wait(kq->mtx);
    }
  }

  // ORBIS_LOG_TODO(__FUNCTION__, "kevent wakeup", fd);

  // for (auto evt : result) {
  //   ORBIS_LOG_TODO(__FUNCTION__,
  //     evt.ident,
  //     evt.filter,
  //     evt.flags,
  //     evt.fflags,
  //     evt.data,
  //     evt.udata
  //   );
  // }

  static const bool profileKevent =
      std::getenv("RPCSX_SYSCALL_PROFILE") != nullptr;
  if (profileKevent) {
    thread_local std::uint64_t calls = 0;
    if (++calls % 200000 == 0) {
      timespec ts{};
      if (timeout != nullptr) {
        uread(ts, timeout);
      }
      ORBIS_LOG_ERROR("kevent sample", fd, nchanges, nevents,
                      timeout != nullptr, ts.sec, ts.nsec, result.size(),
                      result.empty() ? 0 : result[0].ident,
                      result.empty() ? 0 : result[0].filter);
    }
  }

  if (traceGcEvents()) {
    for (auto &event : result) {
      if (event.filter == kEvFiltGraphicsCore) {
        std::fprintf(stderr, "[gcev] %.3f return pid %d fd %d ident %#llx\n",
                     gcEventNowMs(), int(thread->tproc->pid), fd,
                     (unsigned long long)event.ident);
      }
    }
  }

  ORBIS_RET_ON_ERROR(
      uwriteRaw(eventlist, result.data(), result.size() * sizeof(KEvent)));
  thread->retval[0] = result.size();
  return {};
}
