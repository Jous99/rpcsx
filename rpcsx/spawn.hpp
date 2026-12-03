#pragma once

// fork() of guest processes on hosts without fork() (Windows).
//
// On Linux a guest fork() is a host fork(): the child host process starts as
// a copy of its parent. Windows cannot copy a process, but the guest side of
// one is small: its guest memory, the registers of the forking thread and
// kernel objects, which live in the kernel heap shared by every host process
// of the session. So the parent starts another rpcsx.exe with
// `--fork <address of a ForkInfo>`; it attaches to the kernel heap
// (orbis::attachAllocator), copies the guest memory of the parent at the
// same addresses and goes on with the thread where the parent made the
// syscall. The parent waits until the copy is done, as if fork() had copied
// its memory at that moment.

#include "orbis/KernelAllocator.hpp"
#include "orbis/error/SysResult.hpp"
#include "orbis/thread/Process.hpp"
#include "orbis/thread/Thread.hpp"
#include "rpcsx/host/Context.hpp"
#include "rpcsx/host/File.hpp"
#include "rx/SharedAtomic.hpp"
#include "vfs.hpp"

namespace rpcsx {
enum : std::uint32_t {
  kForkPending,
  kForkStarted, // the guest memory is copied, the parent may go on
  kForkFailed,
};

struct ForkRegion {
  std::uint64_t address;
  std::uint64_t size;
  std::int32_t prot; // vm::kMapProt*
};

// Built by the parent in the kernel heap, so the new host process can read it.
struct ForkInfo final {
  orbis::Process *process = nullptr;
  std::uint64_t parentHostPid = 0;

  // The forking thread, with the registers the child returns with.
  rpcsx::host::NativeContext context;
  orbis::kstring threadName;
  std::uint64_t fsBase = 0;
  decltype(orbis::Thread::stackStart) stackStart{};
  decltype(orbis::Thread::stackEnd) stackEnd{};
  decltype(orbis::Thread::sigMask) sigMask{};

  // State of the parent host process that guest code depends on.
  std::uint32_t guestTlsSlot = 0;
  vfs::MountList mounts;
  orbis::kvector<ForkRegion> regions;
#ifdef _WIN32
  orbis::kvector<rpcsx::host::InheritedFd> fds;
#endif

  rx::shared_atomic32 state{kForkPending};
};

// Starts the child described by `info` in a new host process and waits until
// it copied the guest memory.
orbis::SysResult forkHostProcess(ForkInfo *info);

// Entry point of a host process started by forkHostProcess().
int runForkedProcess(ForkInfo *info);
} // namespace rpcsx
