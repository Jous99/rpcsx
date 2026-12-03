// Linux fault handling: guest and host faults arrive as signals.

#include "backtrace.hpp"
#include "fault.hpp"
#include "orbis/KernelContext.hpp"
#include "orbis/thread/Process.hpp"
#include "orbis/thread/Thread.hpp"
#include "orbis/ucontext.hpp"
#include "rpcsx/host/Context.hpp"
#include "thread.hpp"
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <immintrin.h>
#include <optional>
#include <unistd.h>

static int g_gpuPid;
extern bool allowMonoDebug;

__attribute__((no_stack_protector)) static void
handle_signal(int sig, siginfo_t *info, void *ucontext) {
  if (auto hostFs = _readgsbase_u64()) {
    _writefsbase_u64(hostFs);
  }

  auto signalAddress = reinterpret_cast<std::uintptr_t>(info->si_addr);

  if (sig == SIGSEGV &&
      handleGpuCacheFault(signalAddress, rpcsx::host::isWriteFault(
                                             *rpcsx::host::nativeContext(
                                                 ucontext)))) {
    _writefsbase_u64(orbis::g_currentThread->fsBase);
    return;
  }

  if (orbis::g_currentThread != nullptr) {
    orbis::g_currentThread->tproc->exitStatus = sig;
    orbis::g_currentThread->tproc->event.emit(orbis::kEvFiltProc,
                                              orbis::kNoteExit, sig);
  }

  if (g_gpuPid > 0) {
    // stop gpu thread
    // ::kill(g_gpuPid, SIGINT);
  }

  allowMonoDebug = true;
  if (sig != SIGINT) {
    char buf[128] = "";
    int len = snprintf(buf, sizeof(buf), " [%s] %u: Signal %u, address=%p\n",
                       orbis::g_currentThread ? "guest" : "host",
                       orbis::g_currentThread ? orbis::g_currentThread->tid
                                              : ::gettid(),
                       sig, info->si_addr);
    write(2, buf, len);

    if (std::size_t printed =
            rx::printAddressLocation(buf, sizeof(buf), orbis::g_currentThread,
                                     (std::uint64_t)info->si_addr)) {
      printed += std::snprintf(buf + printed, sizeof(buf) - printed, "\n");
      write(2, buf, printed);
    }

    if (orbis::g_currentThread) {
      rx::printStackTrace(rpcsx::host::nativeContext(ucontext),
                          orbis::g_currentThread, 2);
    } else {
      rx::printStackTrace(rpcsx::host::nativeContext(ucontext), 2);
    }

    if (orbis::g_currentThread != nullptr) {
      auto toGuestSigno = [](int sig) -> std::optional<orbis::Signal> {
        switch (sig) {
        case SIGSEGV:
          return orbis::kSigSegv;

        case SIGBUS:
          return orbis::kSigBus;

        case SIGFPE:
          return orbis::kSigFpe;

        default:
          return std::nullopt;
        }
      };

      if (auto guestSigno = toGuestSigno(sig)) {
        auto context = rpcsx::host::nativeContext(ucontext);
        bool inGuestCode =
            rpcsx::host::readRegister(context, orbis::RegisterId::rip) <
            orbis::kMaxAddress;

        if (inGuestCode) {
          if (rx::thread::invokeSignalHandler(orbis::g_currentThread,
                                              *guestSigno, context)) {
            return;
          }
        }
      }
    }
  }

  struct sigaction act{};
  sigset_t mask;
  sigemptyset(&mask);

  act.sa_handler = SIG_DFL;
  act.sa_flags = SA_SIGINFO | SA_ONSTACK;
  act.sa_mask = mask;

  if (sigaction(sig, &act, NULL)) {
    perror("Error sigaction:");
    std::exit(-1);
  }

  if (sig == SIGINT) {
    std::raise(SIGINT);
  }
}

void setupSigHandlers() {
  rx::thread::setupSignalStack();

  struct sigaction act{};
  act.sa_sigaction = handle_signal;
  act.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;

  if (sigaction(SIGSYS, &act, NULL)) {
    perror("Error sigaction:");
    exit(-1);
  }

  if (sigaction(SIGILL, &act, NULL)) {
    perror("Error sigaction:");
    exit(-1);
  }

  if (sigaction(SIGSEGV, &act, NULL)) {
    perror("Error sigaction:");
    exit(-1);
  }

  if (sigaction(SIGBUS, &act, NULL)) {
    perror("Error sigaction:");
    exit(-1);
  }

  if (sigaction(SIGABRT, &act, NULL)) {
    perror("Error sigaction:");
    exit(-1);
  }

  if (sigaction(SIGFPE, &act, NULL)) {
    perror("Error sigaction:");
    exit(-1);
  }
}
