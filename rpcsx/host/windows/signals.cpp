// Windows fault handling: guest and host faults arrive as exceptions.
//
// A vectored exception handler sees them first, like the Linux signal
// handlers. Accesses to pages watched by the GPU cache are resolved here;
// everything else is reported and left to the default handling.
// TODO(windows-port): deliver guest faults to guest signal handlers
// (rx::thread::invokeSignalHandler) once guest code runs on Windows.

#include "backtrace.hpp"
#include "fault.hpp"
#include "orbis/thread/Thread.hpp"
#include "rpcsx/host/Context.hpp"
#include "rpcsx/host/windows/Windows.hpp"
#include <cinttypes>
#include <cstdio>

static LONG CALLBACK handleException(EXCEPTION_POINTERS *exception) {
  auto record = exception->ExceptionRecord;

  if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
      record->NumberParameters >= 2) {
    // [0] is 0 for a read, 1 for a write, 8 for an execution.
    bool isWrite = record->ExceptionInformation[0] == 1;
    auto address = static_cast<std::uintptr_t>(record->ExceptionInformation[1]);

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
    std::fprintf(stderr, " [%s] %u: Exception %#lx, address=%p\n",
                 orbis::g_currentThread ? "guest" : "host",
                 orbis::g_currentThread
                     ? static_cast<unsigned>(orbis::g_currentThread->tid)
                     : static_cast<unsigned>(GetCurrentThreadId()),
                 static_cast<unsigned long>(record->ExceptionCode),
                 record->ExceptionAddress);

    rpcsx::host::NativeContext context;
    context.cpu = *exception->ContextRecord;
    rx::printStackTrace(&context, orbis::g_currentThread, 2);
    break;
  }

  default:
    // C++ exceptions, debugger breakpoints and the like.
    break;
  }

  return EXCEPTION_CONTINUE_SEARCH;
}

void setupSigHandlers() {
  static bool installed = false;
  if (!installed) {
    AddVectoredExceptionHandler(1, handleException);
    installed = true;
  }
}
