#include "fault.hpp"
#include "gpu/DeviceCtl.hpp"
#include "orbis/KernelContext.hpp"
#include "orbis/thread/Process.hpp"
#include "orbis/thread/Thread.hpp"
#include "rx/mem.hpp"
#include "vm.hpp"
#include <cstdio>
#include <cstdlib>

bool handleGpuCacheFault(std::uintptr_t address, bool isWrite) {
  if (orbis::g_currentThread == nullptr ||
      orbis::g_currentThread->tproc->vmId < 0 ||
      address < orbis::kMinAddress || address >= orbis::kMaxAddress) {
    return false;
  }

  auto vmid = orbis::g_currentThread->tproc->vmId;
  auto origVmProt = vm::getPageProtection(address);
  int prot = 0;
  auto page = address / rx::mem::pageSize;

  if (origVmProt & vm::kMapProtCpuRead) {
    prot |= rx::mem::kProtRead;
  }
  if (origVmProt & vm::kMapProtCpuWrite) {
    prot |= rx::mem::kProtWrite;
  }
  if (origVmProt & vm::kMapProtCpuExec) {
    prot |= rx::mem::kProtExec;
  }

  auto gpuDevice = amdgpu::DeviceCtl{orbis::g_context->gpuDevice};

  if (gpuDevice &&
      (prot & (isWrite ? rx::mem::kProtWrite : rx::mem::kProtRead)) != 0) {
    auto &gpuContext = gpuDevice.getContext();
    while (true) {
      auto flags =
          gpuContext.cachePages[vmid][page].load(std::memory_order::relaxed);

      if ((flags & amdgpu::kPageReadWriteLock) != 0) {
        if ((flags & amdgpu::kPageLazyLock) != 0) {
          if (std::uint32_t gpuCommand = 0;
              !gpuContext.gpuCacheCommand[vmid].compare_exchange_weak(
                  gpuCommand, page)) {
            continue;
          }

          gpuContext.gpuCacheCommandIdle.fetch_add(1,
                                                   std::memory_order::release);
          gpuContext.gpuCacheCommandIdle.notify_all();

          while (!gpuContext.cachePages[vmid][page].compare_exchange_weak(
              flags, flags & ~amdgpu::kPageLazyLock,
              std::memory_order::relaxed)) {
          }
        }
        continue;
      }

      if ((flags & amdgpu::kPageWriteWatch) == 0) {
        break;
      }

      if (!isWrite) {
        prot &= ~rx::mem::kProtWrite;
        break;
      }

      if (gpuContext.cachePages[vmid][page].compare_exchange_weak(
              flags, amdgpu::kPageInvalidated, std::memory_order::relaxed)) {
        break;
      }
    }

    if (!rx::mem::protect((void *)(page * rx::mem::pageSize),
                          rx::mem::pageSize, prot)) {
      std::perror("cache reprotection error");
      std::abort();
    }

    return true;
  }

  std::fprintf(stderr, "SIGSEGV, address %llx, access %s, prot %s\n",
               static_cast<unsigned long long>(address),
               isWrite ? "write" : "read",
               vm::mapProtToString(origVmProt).c_str());
  return false;
}
