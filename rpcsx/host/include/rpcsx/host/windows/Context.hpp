#pragma once

// Windows implementation of the guest thread CPU context.
// Do not include this header directly: include "rpcsx/host/Context.hpp".

#include "orbis/thread/RegisterId.hpp"
#include "rpcsx/host/windows/Windows.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace rpcsx::host {
// What the exception handler saw: the CPU registers and, for an access
// violation, the kind of access (ExceptionInformation[0]: 0 read, 1 write,
// 8 execute).
struct NativeContext {
  CONTEXT cpu{};
  std::uint64_t accessType = 0;
};

inline NativeContext *createContext() {
  auto context = new NativeContext{};
  context->cpu.ContextFlags = CONTEXT_FULL;
  return context;
}

namespace detail {
inline DWORD64 *generalRegister(CONTEXT &cpu, orbis::RegisterId id) {
  switch (id) {
  case orbis::RegisterId::r15:
    return &cpu.R15;
  case orbis::RegisterId::r14:
    return &cpu.R14;
  case orbis::RegisterId::r13:
    return &cpu.R13;
  case orbis::RegisterId::r12:
    return &cpu.R12;
  case orbis::RegisterId::r11:
    return &cpu.R11;
  case orbis::RegisterId::r10:
    return &cpu.R10;
  case orbis::RegisterId::r9:
    return &cpu.R9;
  case orbis::RegisterId::r8:
    return &cpu.R8;
  case orbis::RegisterId::rdi:
    return &cpu.Rdi;
  case orbis::RegisterId::rsi:
    return &cpu.Rsi;
  case orbis::RegisterId::rbp:
    return &cpu.Rbp;
  case orbis::RegisterId::rbx:
    return &cpu.Rbx;
  case orbis::RegisterId::rdx:
    return &cpu.Rdx;
  case orbis::RegisterId::rcx:
    return &cpu.Rcx;
  case orbis::RegisterId::rax:
    return &cpu.Rax;
  case orbis::RegisterId::rsp:
    return &cpu.Rsp;
  case orbis::RegisterId::rip:
    return &cpu.Rip;
  case orbis::RegisterId::rflags:
    return nullptr; // 32-bit EFlags, handled by the callers
  }

  std::fprintf(stderr, "***ERROR*** Unhandled RegisterId %d\n",
               static_cast<int>(id));
  std::abort();
}

inline std::uint64_t readNativeRegister(NativeContext &context,
                                        orbis::RegisterId id) {
  if (id == orbis::RegisterId::rflags) {
    return context.cpu.EFlags;
  }
  return *generalRegister(context.cpu, id);
}

inline void writeNativeRegister(NativeContext &context, orbis::RegisterId id,
                                std::uint64_t value) {
  if (id == orbis::RegisterId::rflags) {
    context.cpu.EFlags = static_cast<DWORD>(value);
    return;
  }
  *generalRegister(context.cpu, id) = value;
}
} // namespace detail

inline bool isWriteFault(const NativeContext &context) {
  return context.accessType == 1;
}
} // namespace rpcsx::host
