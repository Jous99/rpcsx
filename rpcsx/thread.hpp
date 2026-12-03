#pragma once

// Host side of guest threads: entering guest code, catching its syscalls and
// delivering guest signals. Implemented per host OS in rpcsx/host/<os>/.

#include "orbis/thread/Thread.hpp"
#include "rpcsx/host/Context.hpp"

namespace rx::thread {
std::size_t getSigAltStackSize();
void initialize();
void deinitialize();
void *setupSignalStack();
void *setupSignalStack(void *address);
void setupThisThread();

// Routes the syscalls that guest code of this thread makes to the Orbis
// kernel. Returns false if the host refused.
bool catchGuestSyscalls();

// Hold back or let through the host interrupts that suspend a guest thread or
// deliver guest syscalls and signals to it (see rpcsx::host::interruptThread).
void blockInterrupts();
void unblockInterrupts();

void copyContext(orbis::MContext &dst, const rpcsx::host::NativeContext &src);
void copyContext(orbis::Thread *thread, orbis::UContext &dst,
                 const rpcsx::host::NativeContext &src);
bool invokeSignalHandler(orbis::Thread *thread, int signo,
                         rpcsx::host::NativeContext *context = nullptr);
void setContext(orbis::Thread *thread, const orbis::UContext &src);
void invoke(orbis::Thread *thread);

// Prepares a freshly loaded, still writable code segment of a guest module to
// run on this host. Windows rewrites the guest syscall instructions and the
// guest TLS reads there; Linux runs guest code as it is. Some rewrites need
// extra code: guestCodePatchSpace() says how much for the unpatched segment,
// and the loader passes that much writable memory, within 2 GiB of the
// segment, to patchGuestCode().
std::size_t guestCodePatchSpace(const void *code, std::size_t size);
void patchGuestCode(void *code, std::size_t size, void *patchSpace,
                    std::size_t patchSpaceSize);

#ifdef _WIN32
// Called by the exception handler for a fault: when it happened in guest code
// and the guest handles `signo`, changes `contextRecord` (the CONTEXT of the
// exception) to deliver the signal and returns true.
bool redirectGuestFault(int signo, void *contextRecord,
                        std::uint64_t accessType);
#endif
} // namespace rx::thread
