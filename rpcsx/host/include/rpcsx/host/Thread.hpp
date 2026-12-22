#pragma once

// Host threads and processes, as seen by the Orbis kernel.

#include <cstdint>
#include <thread>

namespace rpcsx::host {
using ThreadHandle = std::thread::native_handle_type;

// Interrupts a guest thread. The host thread runs the guest signal logic of
// rx::thread with `value`: a guest signal number (>= 0), -1 to suspend the
// thread or -2 to wake it up.
inline bool interruptThread(ThreadHandle thread, int value);

// Same as interruptThread() for the main thread of another host process.
inline bool interruptProcess(std::int64_t hostPid, int value);
inline bool terminateProcess(std::int64_t hostPid);

// Identifiers of the calling thread and process, as the host tools show them.
inline std::int64_t currentThreadId();
inline std::int64_t currentProcessId();

// A handle other threads can use to interrupt or configure the calling thread.
inline ThreadHandle currentThreadHandle();

// Names a thread for debuggers and profilers. Linux limits names to 15
// characters.
inline bool setThreadName(ThreadHandle thread, const char *name);
inline void setCurrentThreadName(const char *name);

// Starts a guest process as a copy of this host process, like fork(): returns
// 0 in the new process, its host pid in this one, or -1 with errno set.
inline std::int64_t forkProcess();

// Number of logical CPUs of the host.
inline unsigned hostCpuCount();

// Pins a thread or a whole process to host CPUs (bit N = host CPU N).
inline bool setThreadAffinity(ThreadHandle thread, std::uint64_t hostCpuMask);
inline bool setProcessAffinity(std::int64_t hostPid, std::uint64_t hostCpuMask);

// Maps a guest thread priority (0 = highest, 1000 = lowest) to the host
// scheduler.
inline bool setThreadPriority(ThreadHandle thread, int guestPriority);

// Waits for a child host process, like wait4(). Returns the host pid of the
// process that changed state, or a negative errno value.
inline std::int64_t waitProcess(std::int64_t hostPid, int options, int &status);
} // namespace rpcsx::host

#if defined(__linux__)
#include "rpcsx/host/linux/Thread.hpp"
#elif defined(_WIN32)
#include "rpcsx/host/windows/Thread.hpp"
#else
#error "rpcsx: host threads are not implemented for this host OS"
#endif
