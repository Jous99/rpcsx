#pragma once

// Linux implementation of the guest thread CPU context.
// Do not include this header directly: include "rpcsx/host/Context.hpp".

#include "orbis/thread/RegisterId.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ucontext.h>

namespace rpcsx::host {
// The context the kernel hands to signal handlers (SIGSYS, SIGSEGV, ...).
using NativeContext = ucontext_t;

inline NativeContext *createContext() { return new NativeContext{}; }

inline greg_t &contextRegister(NativeContext &context, orbis::RegisterId id) {
  auto &gregs = context.uc_mcontext.gregs;

  switch (id) {
  case orbis::RegisterId::r15:
    return gregs[REG_R15];
  case orbis::RegisterId::r14:
    return gregs[REG_R14];
  case orbis::RegisterId::r13:
    return gregs[REG_R13];
  case orbis::RegisterId::r12:
    return gregs[REG_R12];
  case orbis::RegisterId::r11:
    return gregs[REG_R11];
  case orbis::RegisterId::r10:
    return gregs[REG_R10];
  case orbis::RegisterId::r9:
    return gregs[REG_R9];
  case orbis::RegisterId::r8:
    return gregs[REG_R8];
  case orbis::RegisterId::rdi:
    return gregs[REG_RDI];
  case orbis::RegisterId::rsi:
    return gregs[REG_RSI];
  case orbis::RegisterId::rbp:
    return gregs[REG_RBP];
  case orbis::RegisterId::rbx:
    return gregs[REG_RBX];
  case orbis::RegisterId::rdx:
    return gregs[REG_RDX];
  case orbis::RegisterId::rcx:
    return gregs[REG_RCX];
  case orbis::RegisterId::rax:
    return gregs[REG_RAX];
  case orbis::RegisterId::rsp:
    return gregs[REG_RSP];
  case orbis::RegisterId::rflags:
    return gregs[REG_EFL];
  case orbis::RegisterId::rip:
    return gregs[REG_RIP];
  }

  std::fprintf(stderr, "***ERROR*** Unhandled RegisterId %d\n",
               static_cast<int>(id));
  std::abort();
}

namespace detail {
inline std::uint64_t readNativeRegister(NativeContext &context,
                                        orbis::RegisterId id) {
  return contextRegister(context, id);
}

inline void writeNativeRegister(NativeContext &context, orbis::RegisterId id,
                                std::uint64_t value) {
  contextRegister(context, id) = value;
}
} // namespace detail

// Bit 1 of the x86 page fault error code is set for write accesses.
inline bool isWriteFault(const NativeContext &context) {
  return (context.uc_mcontext.gregs[REG_ERR] & 0x2) != 0;
}
} // namespace rpcsx::host
