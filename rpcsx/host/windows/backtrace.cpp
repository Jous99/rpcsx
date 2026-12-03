// Windows implementation of backtrace.hpp.
//
// TODO(windows-port): walk the stack with RtlVirtualUnwind and symbolize
// guest addresses like the libunwind-based Linux version does. For now only
// the faulting address and the module it belongs to are printed.

#include "backtrace.hpp"
#include "orbis/module/Module.hpp"
#include "orbis/thread/Process.hpp"
#include "orbis/thread/Thread.hpp"

#include <cinttypes>
#include <cstdio>

std::size_t rx::printAddressLocation(char *dest, std::size_t destLen,
                                     orbis::Thread *thread,
                                     std::uint64_t address) {
  if (thread == nullptr || address == 0) {
    return 0;
  }

  for (auto [id, module] : thread->tproc->modulesMap) {
    auto moduleBase = reinterpret_cast<std::uint64_t>(module->base);
    if (moduleBase > address || moduleBase + module->size <= address) {
      continue;
    }

    return std::snprintf(dest, destLen, "%s+%#" PRIx64 " (%#" PRIx64 ")",
                         module->soName, address - moduleBase, address);
  }

  return 0;
}

void rx::printStackTrace(rpcsx::host::NativeContext *context, int fileno) {
  printStackTrace(context, nullptr, fileno);
}

void rx::printStackTrace(rpcsx::host::NativeContext *context,
                         orbis::Thread *thread, int /*fileno*/) {
  if (context == nullptr) {
    return;
  }

  char location[1024];
  location[0] = '\0';
  printAddressLocation(location, sizeof(location), thread, context->cpu.Rip);

  std::fprintf(stderr, "  rip %#" PRIx64 " %s\n",
               static_cast<std::uint64_t>(context->cpu.Rip), location);
  std::fflush(stderr);
}

// Set by the fault handlers on Linux to print Mono managed frames.
bool allowMonoDebug = false;
