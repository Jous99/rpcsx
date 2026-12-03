#pragma once

// Guest processes in separate host processes, for hosts without fork()
// (Windows).
//
// On Linux a guest fork() is a host fork(): the child host process starts as
// a copy of its parent and execve() loads the new executable in place. On
// Windows a guest fork() runs the child as a thread of the parent's host
// process (vfork semantics: they share memory and the parent waits), and its
// execve() moves it to a new host process: an instance of rpcsx.exe started
// with `--spawn <address of a SpawnInfo>`, which attaches to the kernel heap
// of the session (orbis::attachAllocator) and loads the executable there.

#include "orbis/KernelAllocator.hpp"
#include "orbis/error/SysResult.hpp"
#include "orbis/thread/Process.hpp"
#include "rx/SharedAtomic.hpp"
#include "vfs.hpp"

namespace rpcsx {
enum : std::uint32_t {
  kSpawnPending,
  kSpawnStarted, // the executable is loaded
  kSpawnFailed,
};

// Built by the parent in the kernel heap, so the new host process can read it.
struct SpawnInfo final {
  orbis::Process *process = nullptr;
  orbis::kstring path;
  orbis::kvector<orbis::kstring> argv;
  orbis::kvector<orbis::kstring> envv;
  vfs::MountList mounts;
  rx::shared_atomic32 state{kSpawnPending};
};

// Starts `info->process` in a new host process and waits until it loaded its
// executable.
orbis::SysResult spawnGuestProcess(SpawnInfo *info);

// Entry point of a host process started by spawnGuestProcess().
int runSpawnedProcess(SpawnInfo *info);
} // namespace rpcsx
