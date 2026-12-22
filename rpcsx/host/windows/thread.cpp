// Windows implementation of rx::thread (see thread.hpp).
//
// Linux runs guest code as it is: Syscall User Dispatch turns guest syscalls
// into SIGSYS, the guest TLS lives in the fs base, and SIGUSR1 suspends guest
// threads or delivers guest signals to them. Windows has none of these, so:
//
// - Syscalls. When a guest module is loaded, patchGuestCode() rewrites its
//   syscall instructions (0f 05) into ud2 (0f 0b). The vectored exception
//   handler recognizes them, saves the guest registers and moves the thread
//   to syscallEntry(), which runs on the host stack of the thread (the part
//   below rx::thread::invoke) and returns to guest code with
//   RtlRestoreContext. Nothing runs inside the exception handler or on the
//   guest stack, so syscalls may block, switch contexts or never return.
//
// - TLS. Guest code finds its thread control block with `mov reg, fs:[0]`.
//   Windows uses fs for nothing in 64-bit code but cannot set its base, so
//   patchGuestCode() rewrites these reads into `mov reg, gs:[TlsSlots[n]]`,
//   a TLS slot of the TEB that holds thread->fsBase while guest code runs.
//   Reads of other fields of the control block (fs:[disp]) jump to stubs
//   placed after the module image. Other uses of fs are reported.
//
// - Interrupts. interruptThread() suspends the thread and, when it is in
//   guest code or in a window opened by unblockInterrupts(), redirects it to
//   interruptEntry(), which does what the SIGUSR1 handler does on Linux.
//   Otherwise the interrupt waits until the thread reaches such a point.

#include <algorithm>
#include "thread.hpp"
#include "backtrace.hpp"
#include "orbis-config.hpp"
#include "orbis/sys/sysentry.hpp"
#include "orbis/thread/Process.hpp"
#include "orbis/thread/Thread.hpp"
#include "orbis/utils/Logs.hpp"
#include "rpcsx/host/Context.hpp"
#include "rpcsx/host/Thread.hpp"
#include "rx/align.hpp"
#include "rx/mem.hpp"
#include "rx/print.hpp"

#include <atomic>
#include <bit>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>

namespace {
// Offset of TEB::TlsSlots, the 64 TLS slots that TlsAlloc() hands out first.
constexpr std::uint32_t kTebTlsSlotsOffset = 0x1480;
constexpr std::uint32_t kTebTlsSlotCount = 64;

// The guest registers are restored with these: control and integer registers,
// x87/SSE state. The segment registers are left alone (loading gs would
// reset its base) and so is the extended (AVX) state.
// TODO(windows-port): save and restore the upper halves of the YMM registers
// (CONTEXT_XSTATE) across syscalls and interrupts.
constexpr DWORD kGuestContextFlags = CONTEXT_FULL;

[[noreturn]] void fatal(const char *message) {
  std::fprintf(stderr, "rpcsx: %s\n", message);
  std::abort();
}

// Set by claimGuestTlsSlot() before guestTlsSlot() first runs.
std::atomic<DWORD> gRequestedTlsSlot = TLS_OUT_OF_INDEXES;

DWORD guestTlsSlot() {
  static const DWORD slot = [] {
    DWORD requested = gRequestedTlsSlot.load();
    if (requested == TLS_OUT_OF_INDEXES) {
      DWORD slot = TlsAlloc();
      if (slot == TLS_OUT_OF_INDEXES || slot >= kTebTlsSlotCount) {
        fatal("no TEB TLS slot is free for the guest TLS");
      }
      return slot;
    }

    // TlsAlloc hands out the lowest free slot: take slots until it is the
    // requested one, then give the others back.
    DWORD taken[kTebTlsSlotCount];
    std::size_t count = 0;
    DWORD slot;
    while ((slot = TlsAlloc()) != requested) {
      if (slot == TLS_OUT_OF_INDEXES || slot > requested ||
          count == std::size(taken)) {
        fatal("the guest TLS slot of the parent process is not free");
      }
      taken[count++] = slot;
    }
    for (std::size_t i = 0; i < count; ++i) {
      TlsFree(taken[i]);
    }
    return slot;
  }();
  return slot;
}

void setGuestTls(orbis::Thread *thread) {
  TlsSetValue(guestTlsSlot(), reinterpret_cast<void *>(thread->fsBase));
}

// The patched syscall instructions, so that a ud2 the guest itself executes
// is not taken for a syscall.
std::shared_mutex gPatchedSyscallsMutex;
std::unordered_set<std::uintptr_t> gPatchedSyscalls;

bool isPatchedSyscall(std::uintptr_t address) {
  std::shared_lock lock(gPatchedSyscallsMutex);
  return gPatchedSyscalls.contains(address);
}

constexpr std::size_t kMaxPendingInterrupts = 64;

// Per host thread state of a thread that runs guest code.
struct HostState {
  DWORD threadId = 0;

  // Top of the host stack used while guest code runs: the part of the
  // thread's own stack below the frame of rx::thread::invoke.
  std::uintptr_t hostStackTop = 0;

  // Handed from the exception handler or an interrupter to the entry points.
  // Each entry point copies what it needs before anything can overwrite it.
  rpcsx::host::NativeContext savedContext;
  int savedSignal = 0;
  std::uint64_t savedFaultAddress = 0;

  // Interrupts (guest signals, suspension) that could not be delivered yet.
  std::mutex mutex;
  int pending[kMaxPendingInterrupts];
  std::size_t pendingCount = 0;

  // The thread is in a window opened by unblockInterrupts().
  std::atomic<bool> unblocked = false;

  // The thread is on its way back to guest code: interrupts that find it in
  // host code are retried until it gets there.
  std::atomic<bool> returningToGuest = false;

  // The address the thread waits on in rx::shared_atomic32, if any.
  std::atomic<const void *> waitAddress = nullptr;

  // Serializes interrupters.
  std::mutex interruptMutex;
};

thread_local HostState *tHostState = nullptr;

std::mutex gHostStatesMutex;
std::unordered_map<DWORD, HostState *> gHostStates;

HostState *currentHostState() {
  if (tHostState == nullptr) {
    auto state = new HostState();
    state->threadId = GetCurrentThreadId();
    {
      std::lock_guard lock(gHostStatesMutex);
      gHostStates[state->threadId] = state;
    }
    tHostState = state;
    rx::g_waitAddressSlot = &state->waitAddress;
  }
  return tHostState;
}

HostState *findHostState(DWORD threadId) {
  std::lock_guard lock(gHostStatesMutex);
  auto it = gHostStates.find(threadId);
  return it == gHostStates.end() ? nullptr : it->second;
}

// Moves `cpu` (a thread stopped in an exception handler or suspended) to
// `entry(state)`, running on `stackTop`.
void redirect(CONTEXT &cpu, void (*entry)(HostState *), HostState *state,
              std::uintptr_t stackTop) {
  auto rsp = rx::alignDown(stackTop, 16) - 8; // as if `entry` was called
  *reinterpret_cast<std::uint64_t *>(rsp) = 0; // ends stack walks here
  cpu.Rip = reinterpret_cast<DWORD64>(entry);
  cpu.Rsp = rsp;
  cpu.Rcx = reinterpret_cast<DWORD64>(state);
}

[[noreturn]] void restoreContext(CONTEXT &cpu) {
  cpu.ContextFlags = kGuestContextFlags;
  RtlRestoreContext(&cpu, nullptr);
  fatal("RtlRestoreContext returned");
}

// What SIGUSR1 does on Linux (handleSigUser): guestSignal -1 suspends the
// thread, -2 only interrupts what it is doing, others are guest signals.
// `guestContext` is the interrupted guest context, or null when the thread
// was in host code.
void handleInterrupt(orbis::Thread *thread, int guestSignal,
                     rpcsx::host::NativeContext *guestContext) {
  bool inGuestCode = guestContext != nullptr;

  // thread->unblock() saves thread->context for sys_thr_get_ucontext, and
  // signal handlers start from it: it must be the interrupted guest context.
  // Outside a syscall it is stale, and Mono's GC, given the same wrong
  // context on every try, kept suspending and resuming a thread forever:
  // ShellUI froze after the language was picked.
  auto prevContext = thread->context;
  if (inGuestCode) {
    thread->context = guestContext;
  }

  if (guestSignal == -1) {
    if (inGuestCode) {
      thread->unblock();
    }

    auto [value, locked] = thread->suspendFlags.fetch_op([](unsigned &value) {
      if ((value & ~orbis::kThreadSuspendFlag) != 0) {
        value |= orbis::kThreadSuspendFlag;
        return true;
      }

      return false;
    });

    if (locked) {
      thread->suspendFlags.notify_all();
      value |= orbis::kThreadSuspendFlag;

      while (true) {
        while ((value & ~orbis::kThreadSuspendFlag) != 0) {
          thread->suspendFlags.wait(value);
          value = thread->suspendFlags.load(std::memory_order::relaxed);
        }

        bool unlocked = thread->suspendFlags.op([](unsigned &value) {
          if ((value & ~orbis::kThreadSuspendFlag) == 0) {
            value &= ~orbis::kThreadSuspendFlag;
            return true;
          }

          return false;
        });

        if (unlocked) {
          thread->suspendFlags.notify_all();
          break;
        }
      }
    }

    if (inGuestCode) {
      thread->block();
    }
  } else if (guestSignal >= 0) {
    ORBIS_LOG_WARNING(__FUNCTION__, "handled signal", guestSignal, inGuestCode,
                      thread->tid);

    if (!rx::thread::invokeSignalHandler(thread, guestSignal, guestContext)) {
      // No handler: the signal counts as delivered.
      std::uint32_t prevValue = 1;
      if (thread->interruptedMtx.compare_exchange_strong(prevValue, 0)) {
        thread->interruptedMtx.notify_one();
      }

      guestSignal = -1;
    }
  }

  if (inGuestCode && guestSignal != -1) {
    std::uint32_t prevValue = 1;
    if (thread->interruptedMtx.compare_exchange_strong(prevValue, 0)) {
      thread->interruptedMtx.notify_one();
    }
  }

  thread->context = prevContext;
}

// Handles the interrupts that waited. With `returning`, the thread is
// about to go back to guest code (`guestContext`): marks it so that later
// interrupts wait for that instead of being queued.
void drainPending(HostState *state, orbis::Thread *thread,
                  rpcsx::host::NativeContext *guestContext, bool returning) {
  while (true) {
    int pending[kMaxPendingInterrupts];
    std::size_t count;

    {
      std::lock_guard lock(state->mutex);
      count = state->pendingCount;
      std::memcpy(pending, state->pending, count * sizeof(int));
      state->pendingCount = 0;

      if (count == 0) {
        if (returning) {
          state->returningToGuest.store(true, std::memory_order::release);
        }
        return;
      }
    }

    for (std::size_t i = 0; i < count; ++i) {
      handleInterrupt(thread, pending[i], guestContext);
    }
  }
}

[[noreturn]] void returnToGuest(HostState *state, orbis::Thread *thread,
                                rpcsx::host::NativeContext &guestContext) {
  drainPending(state, thread, &guestContext, true);
  setGuestTls(orbis::g_currentThread);
  restoreContext(guestContext.cpu);
}

// Runs a guest syscall; the exception handler moved the thread here.
[[noreturn]] void syscallEntry(HostState *state) {
  rpcsx::host::NativeContext context;
  context.cpu = state->savedContext.cpu;

  auto thread = orbis::g_currentThread;
  auto prevContext = std::exchange(thread->context, &context);
  orbis::syscall_entry(thread);
  thread = orbis::g_currentThread;
  thread->context = prevContext;

  returnToGuest(state, thread, context);
}

// Delivers a fault of guest code to the guest signal handler.
[[noreturn]] void faultEntry(HostState *state) {
  rpcsx::host::NativeContext context;
  context.cpu = state->savedContext.cpu;
  context.accessType = state->savedContext.accessType;
  int signo = state->savedSignal;

  auto thread = orbis::g_currentThread;
  if (!rx::thread::invokeSignalHandler(thread, signo, &context)) {
    fatal("guest signal handler disappeared");
  }

  returnToGuest(state, thread, context);
}

// Reports a fatal exception of a thread on a guest stack and ends the
// process, like the default action of the signal on Linux.
[[noreturn]] void crashEntry(HostState *state) {
  rpcsx::host::NativeContext context;
  context.cpu = state->savedContext.cpu;
  auto code = static_cast<DWORD>(state->savedSignal);
  auto thread = orbis::g_currentThread;

  // TerminateProcess below drops what is still buffered.
  std::fflush(stdout);
  std::fprintf(stderr, " [guest] %u: Exception %#lx at %#llx, address=%#llx\n",
               static_cast<unsigned>(thread->tid),
               static_cast<unsigned long>(code),
               static_cast<unsigned long long>(context.cpu.Rip),
               static_cast<unsigned long long>(state->savedFaultAddress));

  char buf[256];
  if (auto printed = rx::printAddressLocation(buf, sizeof(buf), thread,
                                              context.cpu.Rip)) {
    std::fprintf(stderr, "%.*s\n", static_cast<int>(printed), buf);
  }
  auto &cpu = context.cpu;
  std::fprintf(stderr,
               "  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx\n"
               "  rsi=%016llx rdi=%016llx rbp=%016llx rsp=%016llx\n"
               "  r8 =%016llx r9 =%016llx r10=%016llx r11=%016llx\n"
               "  r12=%016llx r13=%016llx r14=%016llx r15=%016llx\n"
               "  fs base=%016llx\n",
               cpu.Rax, cpu.Rbx, cpu.Rcx, cpu.Rdx, cpu.Rsi, cpu.Rdi, cpu.Rbp,
               cpu.Rsp, cpu.R8, cpu.R9, cpu.R10, cpu.R11, cpu.R12, cpu.R13,
               cpu.R14, cpu.R15,
               static_cast<unsigned long long>(thread->fsBase));

  MEMORY_BASIC_INFORMATION info{};
  if (VirtualQuery(reinterpret_cast<void *>(cpu.Rip), &info, sizeof(info)) &&
      info.State == MEM_COMMIT &&
      (info.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                       PAGE_READONLY | PAGE_READWRITE)) != 0 &&
      cpu.Rip + 16 <= reinterpret_cast<std::uintptr_t>(info.BaseAddress) +
                          info.RegionSize) {
    // Some code before the instruction as well, which tells what led there.
    auto regionBegin = reinterpret_cast<std::uintptr_t>(info.BaseAddress);
    auto from = cpu.Rip - std::min<std::uint64_t>(64, cpu.Rip - regionBegin);
    std::fprintf(stderr, "  code at %#llx:", static_cast<unsigned long long>(from));
    for (auto at = from; at < cpu.Rip + 16; ++at) {
      std::fprintf(stderr, at == cpu.Rip ? " [%02x" : " %02x",
                   *reinterpret_cast<const std::uint8_t *>(at));
    }
    std::fprintf(stderr, "\n");
  }

  rx::printStackTrace(&context, thread, 2);
  std::fflush(stderr);

  thread->tproc->exitStatus = code;
  thread->tproc->event.emit(orbis::kEvFiltProc, orbis::kNoteExit, code);
  TerminateProcess(GetCurrentProcess(), code);
  std::abort();
}

// An interrupter moved the thread here (see interruptThreadHook).
[[noreturn]] void interruptEntry(HostState *state) {
  rpcsx::host::NativeContext context;
  context.cpu = state->savedContext.cpu;
  int value = state->savedSignal;

  auto thread = orbis::g_currentThread;
  handleInterrupt(thread, value, &context);
  returnToGuest(state, thread, context);
}

bool interruptThreadHook(rpcsx::host::ThreadHandle handle, int value) {
  auto state = findHostState(GetThreadId(handle));
  if (state == nullptr) {
    errno = ESRCH;
    return false;
  }

  std::lock_guard interruptLock(state->interruptMutex);

  for (int attempt = 0;; ++attempt) {
    if (SuspendThread(handle) == static_cast<DWORD>(-1)) {
      errno = ESRCH;
      return false;
    }

    // Nothing below may allocate or print: the suspended thread could hold
    // the heap or stdio locks.
    CONTEXT cpu{};
    cpu.ContextFlags = kGuestContextFlags;
    if (!GetThreadContext(handle, &cpu)) {
      ResumeThread(handle);
      errno = EFAULT;
      return false;
    }

    bool inGuestCode = cpu.Rip < orbis::kMaxAddress;

    // Host code is never redirected: it may be inside ntdll holding a lock
    // (WaitOnAddress buckets, the heap), and a thread blocked in the kernel
    // would only run the new context once its wait ends. Its interrupts are
    // queued below instead.
    if (inGuestCode) {
      state->returningToGuest.store(false);
      state->savedContext.cpu = cpu;
      state->savedSignal = value;
      redirect(cpu, interruptEntry, state, state->hostStackTop);
      cpu.ContextFlags = kGuestContextFlags;
      bool ok = SetThreadContext(handle, &cpu);
      ResumeThread(handle);
      if (!ok) {
        errno = EFAULT;
      }
      return ok;
    }

    if (state->returningToGuest.load() && attempt < 1000) {
      // Between the last check for interrupts and guest code: let it get
      // there and try again.
      ResumeThread(handle);
      SwitchToThread();
      continue;
    }

    bool queued = false;
    {
      // The suspended thread may hold this lock (drainPending): never block
      // on it while the thread cannot run.
      std::unique_lock lock(state->mutex, std::try_to_lock);
      if (!lock.owns_lock()) {
        ResumeThread(handle);
        SwitchToThread();
        continue;
      }
      if (state->pendingCount < std::size(state->pending)) {
        state->pending[state->pendingCount++] = value;
        queued = true;
      }
    }
    ResumeThread(handle);
    if (queued) {
      // Wake its wait: the wait loop blocks and unblocks again, which runs
      // the queued interrupts (unblockInterrupts -> drainPending). Waiters
      // take spurious wakes; an alert instead corrupted WaitOnAddress.
      if (auto address = state->waitAddress.load()) {
        WakeByAddressAll(const_cast<void *>(address));
      }
    }
    if (!queued) {
      errno = EAGAIN;
    }
    return queued;
  }
}

LONG CALLBACK handleGuestException(EXCEPTION_POINTERS *exception) {
  auto record = exception->ExceptionRecord;
  auto &cpu = *exception->ContextRecord;

  // An interrupter can suspend the thread while the kernel is already
  // dispatching its syscall's ud2, and move it to interruptEntry: the
  // exception then arrives with the new context. Let it run the interrupt;
  // it returns to the ud2, which raises the syscall again. Before, ShellUI
  // died here during the initial setup (Mono suspends threads all the time).
  // The exception address is then either the ud2 or interruptEntry itself.
  if (record->ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION &&
      cpu.Rip == reinterpret_cast<std::uintptr_t>(&interruptEntry) &&
      tHostState != nullptr &&
      tHostState->savedContext.cpu.Rip < orbis::kMaxAddress &&
      isPatchedSyscall(tHostState->savedContext.cpu.Rip)) {
    return EXCEPTION_CONTINUE_EXECUTION;
  }

  if (record->ExceptionCode != EXCEPTION_ILLEGAL_INSTRUCTION ||
      cpu.Rip >= orbis::kMaxAddress || orbis::g_currentThread == nullptr ||
      tHostState == nullptr || !isPatchedSyscall(cpu.Rip)) {
    return EXCEPTION_CONTINUE_SEARCH;
  }

  auto state = tHostState;
  state->returningToGuest.store(false);
  state->savedContext.cpu = cpu;
  state->savedContext.cpu.Rip += 2; // past the syscall instruction
  redirect(cpu, syscallEntry, state, state->hostStackTop);
  return EXCEPTION_CONTINUE_EXECUTION;
}

// The syscall stubs patchSyscalls() looks for: `mov r10, rcx` in both
// encodings, or `mov eax, imm32` / `mov rax, imm32`, right before `at`.
bool isSyscallStub(const std::uint8_t *begin, const std::uint8_t *at) {
  static constexpr std::uint8_t kMovR10Rcx[] = {0x49, 0x89, 0xca};
  static constexpr std::uint8_t kMovR10RcxAlt[] = {0x4c, 0x8b, 0xd1};

  return std::memcmp(at - 3, kMovR10Rcx, 3) == 0 ||
         std::memcmp(at - 3, kMovR10RcxAlt, 3) == 0 || at[-5] == 0xb8 ||
         (at - begin >= 7 && at[-7] == 0x48 && at[-6] == 0xc7 &&
          at[-5] == 0xc0);
}

// Rewrites the guest syscall instructions into ud2; returns how many.
std::size_t patchSyscalls(std::uint8_t *begin, std::uint8_t *end) {
  std::size_t patched = 0;
  std::unique_lock lock(gPatchedSyscallsMutex);

  for (auto it = begin + 5; it + 1 < end; ++it) {
    if (it[0] != 0x0f || it[1] != 0x05) {
      continue;
    }

    if (!isSyscallStub(begin, it)) {
      continue;
    }

    it[1] = 0x0b; // ud2
    gPatchedSyscalls.insert(reinterpret_cast<std::uintptr_t>(it));
    ++patched;
    ++it;
  }

  return patched;
}

// Size of the stub that replaces a guest TLS read through the thread control
// block (`mov reg, fs:[disp]`, disp != 0).
constexpr std::size_t kTlsStubSize = 32;

// Calls `visit(instruction, length, reg, disp)` for each read of the guest
// TLS: `mov r64, fs:[disp32]` (64 REX.W 8b modrm sib=25 disp32) and
// `mov rax, fs:[moffs64]` (64 48 a1 imm64). `reg` is the destination.
template <typename Visit>
void forEachTlsRead(std::uint8_t *begin, std::uint8_t *end, Visit visit) {
  for (auto it = begin; it + 9 <= end; ++it) {
    if (it[0] != 0x64) {
      continue;
    }

    // REX.W, optionally REX.R; REX.X would make r12 an index.
    if ((it[1] == 0x48 || it[1] == 0x4c) && it[2] == 0x8b &&
        (it[3] & 0xc7) == 0x04 && it[4] == 0x25) {
      std::int32_t disp;
      std::memcpy(&disp, it + 5, sizeof(disp));
      int reg = ((it[3] >> 3) & 7) | (it[1] & 4 ? 8 : 0);
      visit(it, 9, reg, static_cast<std::int64_t>(disp));
      it += 8;
      continue;
    }

    if (it + 11 <= end && it[1] == 0x48 && it[2] == 0xa1) {
      std::int64_t offset;
      std::memcpy(&offset, it + 3, sizeof(offset));
      visit(it, 11, 0, offset);
      it += 10;
    }
  }
}

struct TlsPatchStats {
  std::size_t patched = 0;
  std::size_t stubs = 0;
  std::size_t unsupported = 0;
};

// The thread control block pointer (fs:[0]) is in a TEB TLS slot, so a read
// of fs:[0] becomes a read of gs:[slot] in place. A read of another field of
// the block, like fs:[0x10] (the pthread of the thread), needs one more load:
// it jumps to a stub that does both and jumps back.
TlsPatchStats patchTlsReads(std::uint8_t *begin, std::uint8_t *end,
                            std::uint8_t *stubs, std::uint8_t *stubsEnd) {
  TlsPatchStats stats;
  std::uint32_t slotAddress = kTebTlsSlotsOffset + 8 * guestTlsSlot();

  auto jump = [](std::uint8_t *from, std::uint8_t *to) {
    auto rel = to - (from + 5);
    if (rel != static_cast<std::int32_t>(rel)) {
      return false;
    }
    std::int32_t rel32 = static_cast<std::int32_t>(rel);
    from[0] = 0xe9;
    std::memcpy(from + 1, &rel32, sizeof(rel32));
    return true;
  };

  forEachTlsRead(begin, end, [&](std::uint8_t *insn, std::size_t length,
                                 int reg, std::int64_t disp) {
    if (disp == 0) {
      insn[0] = 0x65; // gs
      if (length == 9) {
        std::memcpy(insn + 5, &slotAddress, sizeof(slotAddress));
      } else {
        std::uint64_t slotAddress64 = slotAddress;
        std::memcpy(insn + 3, &slotAddress64, sizeof(slotAddress64));
      }
      ++stats.patched;
      return;
    }

    if (disp != static_cast<std::int32_t>(disp) ||
        stubs + kTlsStubSize > stubsEnd) {
      ++stats.unsupported;
      return;
    }

    auto stub = stubs;
    std::memset(stub, 0xcc, kTlsStubSize);
    auto out = stub;

    // mov reg, gs:[slot]
    *out++ = 0x65;
    *out++ = static_cast<std::uint8_t>(0x48 | (reg & 8 ? 4 : 0));
    *out++ = 0x8b;
    *out++ = static_cast<std::uint8_t>(0x04 | ((reg & 7) << 3));
    *out++ = 0x25;
    std::memcpy(out, &slotAddress, sizeof(slotAddress));
    out += sizeof(slotAddress);

    // mov reg, [reg + disp32]
    *out++ = static_cast<std::uint8_t>(0x48 | (reg & 8 ? 5 : 0));
    *out++ = 0x8b;
    *out++ = static_cast<std::uint8_t>(0x80 | ((reg & 7) << 3) | (reg & 7));
    if ((reg & 7) == 4) {
      *out++ = 0x24; // SIB for rsp/r12 as base
    }
    std::int32_t disp32 = static_cast<std::int32_t>(disp);
    std::memcpy(out, &disp32, sizeof(disp32));
    out += sizeof(disp32);

    // jmp back
    if (!jump(out, insn + length) || !jump(insn, stub)) {
      ++stats.unsupported;
      return;
    }
    std::memset(insn + 5, 0xcc, length - 5);

    stubs += kTlsStubSize;
    ++stats.stubs;
  });

  return stats;
}
} // namespace

std::size_t rx::thread::getSigAltStackSize() {
  static auto size = rx::alignUp(64u * 1024 * 1024, rx::mem::pageSize);
  return size;
}

void rx::thread::initialize() {
  static std::once_flag once;
  std::call_once(once, [] {
    guestTlsSlot();
    rpcsx::host::detail::interruptThreadHook = interruptThreadHook;

    // Registered after setupSigHandlers(), and first in the list, so guest
    // syscalls never reach the fault reporting.
    if (AddVectoredExceptionHandler(1, handleGuestException) == nullptr) {
      fatal("failed to install the guest syscall handler");
    }
  });
}

void rx::thread::deinitialize() {}

// Windows runs exception handlers on the faulting thread's stack and guest
// syscalls and interrupts move to the host stack of the thread, so there is
// no alternate signal stack to set up. The buffers are still allocated
// because callers own and free them.
void *rx::thread::setupSignalStack(void *address) { return address; }

void *rx::thread::setupSignalStack() {
  return std::malloc(getSigAltStackSize());
}

void rx::thread::setupThisThread() { currentHostState(); }

bool rx::thread::catchGuestSyscalls() {
  // Guest syscall instructions are rewritten when modules are loaded;
  // nothing to enable per thread.
  return true;
}

void rx::thread::blockInterrupts() {
  auto state = currentHostState();
  state->unblocked.store(false);
}

void rx::thread::unblockInterrupts() {
  auto state = currentHostState();
  state->unblocked.store(true);
  if (orbis::g_currentThread != nullptr) {
    drainPending(state, orbis::g_currentThread, nullptr, false);
  }
}

bool rx::thread::redirectGuestFault(int signo, void *contextRecord,
                                    std::uint64_t accessType) {
  auto &cpu = *static_cast<CONTEXT *>(contextRecord);
  auto thread = orbis::g_currentThread;
  auto state = tHostState;

  if (thread == nullptr || state == nullptr ||
      cpu.Rip >= orbis::kMaxAddress ||
      !thread->tproc->sigActions.contains(signo)) {
    return false;
  }

  state->returningToGuest.store(false);
  state->savedContext.cpu = cpu;
  state->savedContext.accessType = accessType;
  state->savedSignal = signo;
  redirect(cpu, faultEntry, state, state->hostStackTop);
  return true;
}

std::size_t rx::thread::guestCodePatchSpace(const void *code,
                                            std::size_t size) {
  auto begin = static_cast<std::uint8_t *>(const_cast<void *>(code));
  std::size_t stubs = 0;
  forEachTlsRead(begin, begin + size,
                 [&](std::uint8_t *, std::size_t, int, std::int64_t disp) {
                   if (disp != 0) {
                     ++stubs;
                   }
                 });
  return stubs * kTlsStubSize;
}

std::uint32_t rx::thread::guestTlsSlot() { return ::guestTlsSlot(); }

bool rx::thread::claimGuestTlsSlot(std::uint32_t slot) {
  if (slot >= kTebTlsSlotCount) {
    return false;
  }
  gRequestedTlsSlot.store(slot);
  return ::guestTlsSlot() == slot;
}

std::size_t rx::thread::registerPatchedGuestCode(const void *code,
                                                 std::size_t size) {
  auto begin = static_cast<const std::uint8_t *>(code);
  auto end = begin + size;
  std::size_t count = 0;
  std::unique_lock lock(gPatchedSyscallsMutex);

  for (auto it = begin + 5; it + 1 < end; ++it) {
    if (it[0] == 0x0f && it[1] == 0x0b && isSyscallStub(begin, it)) {
      gPatchedSyscalls.insert(reinterpret_cast<std::uintptr_t>(it));
      ++count;
      ++it;
    }
  }

  return count;
}

bool rx::thread::redirectGuestCrash(void *contextRecord,
                                    std::uint32_t exceptionCode,
                                    std::uint64_t faultAddress) {
  auto &cpu = *static_cast<CONTEXT *>(contextRecord);
  auto state = tHostState;

  if (orbis::g_currentThread == nullptr || state == nullptr ||
      state->hostStackTop == 0 || cpu.Rsp >= orbis::kMaxAddress) {
    return false;
  }

  state->returningToGuest.store(false);
  state->savedContext.cpu = cpu;
  state->savedSignal = static_cast<int>(exceptionCode);
  state->savedFaultAddress = faultAddress;
  redirect(cpu, crashEntry, state, state->hostStackTop);
  return true;
}

// Workaround. When the user logs in, ShellUI's SoundScriptManager
// (Sce.PlayStation.PUI.dll) stops and waits up to 10 s for its sounds to
// end, then throws TimeoutException and ShellUI dies. Under emulation the
// looping music that starts at login never reports that it stopped (its
// libScePsm stream starves). Wait 2 s at most, then let the thread end
// instead of throwing. Remove once the stream itself is fixed.
static void patchSoundScriptDrain(std::uint8_t *begin, std::uint8_t *end) {
  // inc ebx; cmp ebx, 100; ja <throw>; mov rdi, r14; call
  static constexpr std::uint8_t kDrainLoop[] = {0xff, 0xc3, 0x83, 0xfb, 0x64,
                                                0x77, 0x3b, 0x4c, 0x89, 0xf7,
                                                0xe8};
  auto it = std::search(begin, end, std::begin(kDrainLoop),
                        std::end(kDrainLoop));
  if (it == end) {
    return;
  }
  it[4] = 20;   // cmp ebx, 20: 20 sleeps of 100 ms
  it[6] = 0x30; // ja <return> instead of ja <throw>
  std::fprintf(stderr, "linker: SoundScriptManager drain timeout patched\n");
}

void rx::thread::patchGuestCode(void *code, std::size_t size, void *patchSpace,
                                std::size_t patchSpaceSize) {
  auto begin = static_cast<std::uint8_t *>(code);
  auto end = begin + size;
  auto stubs = static_cast<std::uint8_t *>(patchSpace);

  auto syscalls = patchSyscalls(begin, end);
  auto tls = patchTlsReads(begin, end, stubs, stubs + patchSpaceSize);
  patchSoundScriptDrain(begin, end);

  std::fprintf(stderr,
               "linker: %p-%p: %zu syscalls, %zu TLS reads rewritten, %zu "
               "through stubs",
               code, static_cast<void *>(end), syscalls, tls.patched,
               tls.stubs);
  if (tls.unsupported != 0) {
    std::fprintf(stderr, ", %zu not supported", tls.unsupported);
  }
  std::fprintf(stderr, "\n");
}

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

static void invokeImpl(orbis::Thread *thread, bool asCall) {
  orbis::g_currentThread = thread;
  auto state = currentHostState();

  // Syscalls and interrupts run on the stack below this frame, which stays
  // unused while the thread runs guest code.
  state->hostStackTop =
      reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0)) - 4096;

  // Start from the host context for the segment registers and the x87/SSE
  // control state, then load the guest registers.
  CONTEXT cpu;
  RtlCaptureContext(&cpu);
  auto &guest = rpcsx::host::nativeContext(thread->context)->cpu;
  cpu.Rax = guest.Rax;
  cpu.Rbx = guest.Rbx;
  cpu.Rcx = guest.Rcx;
  cpu.Rdx = guest.Rdx;
  cpu.Rsi = guest.Rsi;
  cpu.Rdi = guest.Rdi;
  cpu.Rbp = guest.Rbp;
  cpu.Rsp = guest.Rsp;
  cpu.R8 = guest.R8;
  cpu.R9 = guest.R9;
  cpu.R10 = guest.R10;
  cpu.R11 = guest.R11;
  cpu.R12 = guest.R12;
  cpu.R13 = guest.R13;
  cpu.R14 = guest.R14;
  cpu.R15 = guest.R15;
  cpu.Rip = guest.Rip;
  cpu.EFlags = guest.EFlags != 0 ? guest.EFlags : 0x202;

  if (asCall) {
    // The Linux host enters guest code with a call; the guest returning from
    // its entry function ends up at 0 instead of the host.
    cpu.Rsp -= sizeof(std::uint64_t);
    *reinterpret_cast<std::uint64_t *>(cpu.Rsp) = 0;
  }

  state->unblocked.store(false);
  state->returningToGuest.store(true);
  setGuestTls(thread);
  restoreContext(cpu);
}

void rx::thread::invoke(orbis::Thread *thread) { invokeImpl(thread, true); }
void rx::thread::resume(orbis::Thread *thread) { invokeImpl(thread, false); }
