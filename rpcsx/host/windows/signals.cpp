// Windows fault handling: guest and host faults arrive as exceptions.
//
// A vectored exception handler sees them first, like the Linux signal
// handlers. Accesses to pages watched by the GPU cache are resolved here;
// everything else is reported and left to the default handling.
// Faults of guest code then go to the guest signal handlers, if any.

#include "backtrace.hpp"
#include "fault.hpp"
#include "orbis/thread/Thread.hpp"
#include "rpcsx/host/Context.hpp"
#include "rpcsx/host/Memory.hpp"
#include "orbis/ucontext.hpp"
#include "rpcsx/host/windows/Windows.hpp"
#include "thread.hpp"
#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <optional>

static std::optional<int> toGuestSigno(DWORD exceptionCode) {
  switch (exceptionCode) {
  case EXCEPTION_ACCESS_VIOLATION:
    return orbis::kSigSegv;
  case EXCEPTION_ILLEGAL_INSTRUCTION:
  case EXCEPTION_PRIV_INSTRUCTION:
    return orbis::kSigIll;
  case EXCEPTION_INT_DIVIDE_BY_ZERO:
    return orbis::kSigFpe;
  default:
    return std::nullopt;
  }
}

static LONG CALLBACK handleException(EXCEPTION_POINTERS *exception) {
  auto record = exception->ExceptionRecord;

  if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
      record->NumberParameters >= 2) {
    // [0] is 0 for a read, 1 for a write, 8 for an execution.
    bool isWrite = record->ExceptionInformation[0] == 1;
    auto address = static_cast<std::uintptr_t>(record->ExceptionInformation[1]);

    if (rpcsx::host::commitSharedOnDemand(address)) {
      return EXCEPTION_CONTINUE_EXECUTION;
    }

    if (handleGpuCacheFault(address, isWrite)) {
      return EXCEPTION_CONTINUE_EXECUTION;
    }
  }

  switch (record->ExceptionCode) {
  case EXCEPTION_ACCESS_VIOLATION:
  case EXCEPTION_ILLEGAL_INSTRUCTION:
  case EXCEPTION_PRIV_INSTRUCTION:
  case EXCEPTION_INT_DIVIDE_BY_ZERO:
  case EXCEPTION_STACK_OVERFLOW: {
    bool isAccessViolation =
        record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
        record->NumberParameters >= 2;
    std::uint64_t accessType =
        isAccessViolation ? record->ExceptionInformation[0] : 0;
    auto faultAddress =
        isAccessViolation
            ? static_cast<std::uint64_t>(record->ExceptionInformation[1])
            : reinterpret_cast<std::uint64_t>(record->ExceptionAddress);

    if (auto guestSigno = toGuestSigno(record->ExceptionCode)) {
      if (orbis::g_currentThread != nullptr) {
        auto &c = *exception->ContextRecord;
        char text[1024];
        int n = std::snprintf(
            text, sizeof(text),
            " [guest] %u: fault %#lx at rip=%#llx, address=%#llx, access=%llu "
            "rax=%llx rbx=%llx rcx=%llx rdx=%llx rsi=%llx rdi=%llx rbp=%llx "
            "rsp=%llx ret=%llx code:",
            static_cast<unsigned>(orbis::g_currentThread->tid),
            static_cast<unsigned long>(record->ExceptionCode), c.Rip,
            static_cast<unsigned long long>(faultAddress),
            static_cast<unsigned long long>(accessType), c.Rax, c.Rbx, c.Rcx,
            c.Rdx, c.Rsi, c.Rdi, c.Rbp, c.Rsp,
            *reinterpret_cast<const unsigned long long *>(c.Rsp + 8));
        auto code = reinterpret_cast<const std::uint8_t *>(c.Rip);
        for (int i = -16; i < 16 && n < 1000; ++i) {
          n += std::snprintf(text + n, sizeof(text) - n,
                             i == 0 ? " [%02x]" : " %02x", code[i]);
        }
        text[n++] = '\n';
        std::fwrite(text, 1, n, stderr);
      }
      if (rx::thread::redirectGuestFault(*guestSigno, exception->ContextRecord,
                                         accessType)) {
        return EXCEPTION_CONTINUE_EXECUTION;
      }
    }

    // This handler runs on the stack of the faulting thread, which may be a
    // guest stack where reporting cannot run: report from the host stack.
    if (rx::thread::redirectGuestCrash(exception->ContextRecord,
                                       record->ExceptionCode, faultAddress)) {
      return EXCEPTION_CONTINUE_EXECUTION;
    }

    std::fprintf(stderr, " [%s] %u: Exception %#lx at %p, address=%#llx\n",
                 orbis::g_currentThread ? "guest" : "host",
                 orbis::g_currentThread
                     ? static_cast<unsigned>(orbis::g_currentThread->tid)
                     : static_cast<unsigned>(GetCurrentThreadId()),
                 static_cast<unsigned long>(record->ExceptionCode),
                 record->ExceptionAddress,
                 static_cast<unsigned long long>(faultAddress));

    rpcsx::host::NativeContext context;
    context.cpu = *exception->ContextRecord;
    rx::printStackTrace(&context, orbis::g_currentThread, 2);
    break;
  }

  case EXCEPTION_BREAKPOINT:
    // An int3 ends the process silently (0x80000003): say where it was.
    std::fprintf(stderr, " [%s] %u: breakpoint at %p (rpcsx.exe+%#llx)\n",
                 orbis::g_currentThread ? "guest" : "host",
                 orbis::g_currentThread
                     ? static_cast<unsigned>(orbis::g_currentThread->tid)
                     : static_cast<unsigned>(GetCurrentThreadId()),
                 record->ExceptionAddress,
                 static_cast<unsigned long long>(
                     static_cast<char *>(record->ExceptionAddress) -
                     reinterpret_cast<char *>(GetModuleHandleW(nullptr))));
    std::fflush(stderr);
    break;

  default:
    // C++ exceptions, debugger breakpoints and the like.
    break;
  }

  return EXCEPTION_CONTINUE_SEARCH;
}

static void printHostStackTrace(const char *reason) {
  std::fprintf(stderr, "rpcsx: %s\n", reason);
  rpcsx::host::NativeContext context;
  RtlCaptureContext(&context.cpu);
  rx::printStackTrace(&context, orbis::g_currentThread, 2);
}

void setupSigHandlers() {
  static bool installed = false;
  if (installed) {
    return;
  }
  installed = true;

  AddVectoredExceptionHandler(1, handleException);

  // abort() and C runtime checks end the process with a fail-fast that no
  // exception handler sees, so report them here.
  std::signal(SIGABRT, [](int) { printHostStackTrace("abort() called"); });
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  _set_invalid_parameter_handler([](const wchar_t *, const wchar_t *,
                                    const wchar_t *, unsigned, uintptr_t) {
    printHostStackTrace("invalid parameter passed to the C runtime");
  });
}
