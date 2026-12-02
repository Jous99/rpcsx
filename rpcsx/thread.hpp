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

void copyContext(orbis::MContext &dst, const rpcsx::host::NativeContext &src);
void copyContext(orbis::Thread *thread, orbis::UContext &dst,
                 const rpcsx::host::NativeContext &src);
bool invokeSignalHandler(orbis::Thread *thread, int signo,
                         rpcsx::host::NativeContext *context = nullptr);
void setContext(orbis::Thread *thread, const orbis::UContext &src);
void invoke(orbis::Thread *thread);
} // namespace rx::thread
