// Windows implementation of rx::thread (see thread.hpp).
//
// The conversions between the guest context (orbis::UContext) and the host
// CONTEXT are complete. Running guest code is not: on Linux guest syscalls
// are caught with Syscall User Dispatch and the guest TLS lives in the fs
// base, and Windows has neither. Both need the guest modules to be rewritten
// when they are loaded (milestone 2 of the Windows port, see README.md).

#include "thread.hpp"
#include "orbis/thread/Process.hpp"
#include "orbis/thread/Thread.hpp"
#include "orbis/utils/Logs.hpp"
#include "rpcsx/host/Context.hpp"
#include "rx/align.hpp"
#include "rx/mem.hpp"
#include "rx/print.hpp"

#include <bit>
#include <cstdio>
#include <cstdlib>

namespace {
[[noreturn]] void notImplemented(const char *what) {
  rx::println(stderr,
              "rpcsx: {} is not implemented on Windows yet (see the Windows "
              "port roadmap in README.md)",
              what);
  std::abort();
}
} // namespace

std::size_t rx::thread::getSigAltStackSize() {
  static auto size = rx::alignUp(64u * 1024 * 1024, rx::mem::pageSize);
  return size;
}

void rx::thread::initialize() {
  // TODO(windows-port): install the vectored exception handler that plays
  // the role of the SIGSYS/SIGUSR1 handlers.
}

void rx::thread::deinitialize() {}

// Windows runs exception handlers on the faulting thread's stack, so there is
// no alternate signal stack to set up. The buffers are still allocated
// because callers own and free them.
void *rx::thread::setupSignalStack(void *address) { return address; }

void *rx::thread::setupSignalStack() {
  return std::malloc(getSigAltStackSize());
}

void rx::thread::setupThisThread() {
  // TODO(windows-port): nothing to enable per thread until guest syscalls are
  // rewritten at load time.
}

bool rx::thread::catchGuestSyscalls() {
  // TODO(windows-port): guest syscall instructions are rewritten when modules
  // are loaded instead; nothing to enable per thread.
  return true;
}

// TODO(windows-port): no host interrupts are delivered yet (see
// rpcsx::host::interruptThread), so there is nothing to hold back.
void rx::thread::blockInterrupts() {}
void rx::thread::unblockInterrupts() {}

void rx::thread::copyContext(orbis::MContext &dst,
                             const rpcsx::host::NativeContext &context) {
  auto &src = context.cpu;
  dst.rdi = src.Rdi;
  dst.rsi = src.Rsi;
  dst.rdx = src.Rdx;
  dst.rcx = src.Rcx;
  dst.r8 = src.R8;
  dst.r9 = src.R9;
  dst.rax = src.Rax;
  dst.rbx = src.Rbx;
  dst.rbp = src.Rbp;
  dst.r10 = src.R10;
  dst.r11 = src.R11;
  dst.r12 = src.R12;
  dst.r13 = src.R13;
  dst.r14 = src.R14;
  dst.r15 = src.R15;
  dst.fs = src.SegFs;
  dst.gs = src.SegGs;
  dst.rip = src.Rip;
  dst.cs = src.SegCs;
  dst.rflags = src.EFlags;
  dst.rsp = src.Rsp;
  dst.len = sizeof(orbis::MContext);
}

void rx::thread::copyContext(orbis::Thread *thread, orbis::UContext &dst,
                             const rpcsx::host::NativeContext &src) {
  dst = {};
  dst.stack.sp = thread->stackStart;
  dst.stack.size = (char *)thread->stackEnd - (char *)thread->stackStart;
  dst.stack.align = 16;
  dst.sigmask = thread->sigMask;
  copyContext(dst.mcontext, src);
}

void rx::thread::setContext(orbis::Thread *thread, const orbis::UContext &src) {
  auto &context = rpcsx::host::nativeContext(thread->context)->cpu;
  thread->stackStart = src.stack.sp;
  thread->stackEnd = (char *)thread->stackStart + src.stack.size;
  thread->setSigMask(src.sigmask);

  context.Rdi = src.mcontext.rdi;
  context.Rsi = src.mcontext.rsi;
  context.Rdx = src.mcontext.rdx;
  context.Rcx = src.mcontext.rcx;
  context.R8 = src.mcontext.r8;
  context.R9 = src.mcontext.r9;
  context.Rax = src.mcontext.rax;
  context.Rbx = src.mcontext.rbx;
  context.Rbp = src.mcontext.rbp;
  context.R10 = src.mcontext.r10;
  context.R11 = src.mcontext.r11;
  context.R12 = src.mcontext.r12;
  context.R13 = src.mcontext.r13;
  context.R14 = src.mcontext.r14;
  context.R15 = src.mcontext.r15;
  context.Rip = src.mcontext.rip;
  context.EFlags = static_cast<DWORD>(src.mcontext.rflags);
  context.Rsp = src.mcontext.rsp;
}

bool rx::thread::invokeSignalHandler(orbis::Thread *thread, int guestSignal,
                                     rpcsx::host::NativeContext *context) {
  auto it = thread->tproc->sigActions.find(guestSignal);

  if (it == thread->tproc->sigActions.end()) {
    return false;
  }

  auto guestContext =
      context ? context : rpcsx::host::nativeContext(thread->context);

  auto sigact = it->second;
  thread->setSigMask(sigact.mask);
  auto handlerPtr = reinterpret_cast<std::uintptr_t>(sigact.handler);

  auto rsp = guestContext->cpu.Rsp;
  rsp -= 128; // redzone
  rsp -= sizeof(orbis::SigFrame);

  auto &sigFrame = *std::bit_cast<orbis::SigFrame *>(rsp);
  sigFrame = {};

  copyContext(thread, sigFrame.context, *guestContext);
  sigFrame.info.signo = guestSignal;
  sigFrame.handler = handlerPtr;

  guestContext->cpu.Rdi = guestSignal; // arg1, signo
  guestContext->cpu.Rsi =
      std::bit_cast<std::uintptr_t>(&sigFrame.info); // arg2, siginfo
  guestContext->cpu.Rdx =
      std::bit_cast<std::uintptr_t>(&sigFrame.context); // arg3, ucontext
  guestContext->cpu.Rcx = 0;                            // arg4, si_addr
  guestContext->cpu.Rip = handlerPtr;
  guestContext->cpu.Rsp = rx::alignDown(static_cast<std::uint64_t>(rsp), 16);
  return true;
}

void rx::thread::invoke(orbis::Thread *thread) {
  orbis::g_currentThread = thread;
  notImplemented("running guest code");
}
