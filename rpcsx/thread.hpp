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
// Runs the thread's guest context as if it were called there: the guest
// sees a return address on its stack, as a FreeBSD thread or process entry
// does.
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
// Like invoke(), but resumes the guest context exactly as it is: a forked
// host process goes on from the parent's syscall.
void resume(orbis::Thread *thread);

// Called by the exception handler for a fault: when it happened in guest code
// and the guest handles `signo`, changes `contextRecord` (the CONTEXT of the
// exception) to deliver the signal and returns true.
bool redirectGuestFault(int signo, void *contextRecord,
                        std::uint64_t accessType);

// Called by the exception handler for a fatal exception on a guest stack:
// changes `contextRecord` so the thread reports it from its host stack and
// ends the process. Returns false when the thread is on a host stack.
bool redirectGuestCrash(void *contextRecord, std::uint32_t exceptionCode,
                        std::uint64_t faultAddress);

// The TEB TLS slot that patched guest code reads the guest TLS from. A forked
// host process has to use the slot of its parent, since it runs a copy of
// the parent's patched code: claimGuestTlsSlot() takes that slot, before
// anything else asked for it.
std::uint32_t guestTlsSlot();
bool claimGuestTlsSlot(std::uint32_t slot);

// Records the syscalls that patchGuestCode() rewrote in a copy of guest code
// (in a forked host process).
std::size_t registerPatchedGuestCode(const void *code, std::size_t size);
#endif
} // namespace rx::thread
