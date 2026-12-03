// Windows implementation of backtrace.hpp.
//
// Host frames are unwound with the unwind tables of the PE modules and named
// with DbgHelp (the build writes PDBs). Guest frames are named after the
// guest module that holds them.
// TODO(windows-port): unwind through guest code with its .eh_frame.

#include "backtrace.hpp"
#include "orbis/module/Module.hpp"
#include "orbis/thread/Process.hpp"
#include "orbis/thread/Thread.hpp"

#include "rpcsx/host/windows/Windows.hpp"

#include <dbghelp.h>

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <mutex>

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

static std::mutex gSymbolMutex;

// Writes "module!function+offset (file:line)" for a host address.
static void describeHostAddress(char *dest, std::size_t destLen,
                                std::uint64_t address) {
  std::lock_guard lock(gSymbolMutex);
  auto process = GetCurrentProcess();

  static bool initialized = [&] {
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS);
    return SymInitialize(process, nullptr, TRUE) != FALSE;
  }();

  char moduleName[MAX_PATH] = "?";
  HMODULE module = nullptr;
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCSTR>(address), &module)) {
    char path[MAX_PATH];
    if (GetModuleFileNameA(module, path, sizeof(path)) != 0) {
      auto slash = std::strrchr(path, '\\');
      std::snprintf(moduleName, sizeof(moduleName), "%s",
                    slash ? slash + 1 : path);
    }
  }

  alignas(SYMBOL_INFO) char symbolStorage[sizeof(SYMBOL_INFO) + 512];
  auto symbol = reinterpret_cast<SYMBOL_INFO *>(symbolStorage);
  symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
  symbol->MaxNameLen = 512;
  DWORD64 displacement = 0;

  if (initialized && SymFromAddr(process, address, &displacement, symbol)) {
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    DWORD lineDisplacement = 0;
    if (SymGetLineFromAddr64(process, address, &lineDisplacement, &line)) {
      std::snprintf(dest, destLen, "%s!%s+%#llx (%s:%lu)", moduleName,
                    symbol->Name, static_cast<unsigned long long>(displacement),
                    line.FileName, line.LineNumber);
    } else {
      std::snprintf(dest, destLen, "%s!%s+%#llx", moduleName, symbol->Name,
                    static_cast<unsigned long long>(displacement));
    }
    return;
  }

  if (module != nullptr) {
    std::snprintf(dest, destLen, "%s+%#llx", moduleName,
                  static_cast<unsigned long long>(
                      address - reinterpret_cast<std::uint64_t>(module)));
  } else {
    dest[0] = '\0';
  }
}

static bool isReadable(std::uint64_t address) {
  MEMORY_BASIC_INFORMATION info{};
  if (VirtualQuery(reinterpret_cast<void *>(address), &info, sizeof(info)) ==
      0) {
    return false;
  }
  return info.State == MEM_COMMIT &&
         (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0;
}

void rx::printStackTrace(rpcsx::host::NativeContext *context,
                         orbis::Thread *thread, int /*fileno*/) {
  if (context == nullptr) {
    return;
  }

  CONTEXT frame = context->cpu;
  for (int index = 0; index < 64 && frame.Rip != 0; ++index) {
    char location[1024];
    location[0] = '\0';
    if (printAddressLocation(location, sizeof(location), thread, frame.Rip) ==
        0) {
      describeHostAddress(location, sizeof(location), frame.Rip);
    }

    std::fprintf(stderr, "  #%d %#" PRIx64 " %s\n", index,
                 static_cast<std::uint64_t>(frame.Rip), location);

    DWORD64 imageBase = 0;
    auto function = RtlLookupFunctionEntry(frame.Rip, &imageBase, nullptr);
    if (function == nullptr) {
      // A leaf function, or guest code: the return address is on top.
      if (frame.Rsp == 0 || !isReadable(frame.Rsp)) {
        break;
      }
      frame.Rip = *reinterpret_cast<DWORD64 *>(frame.Rsp);
      frame.Rsp += 8;
      continue;
    }

    void *handlerData = nullptr;
    DWORD64 establisherFrame = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, frame.Rip, function, &frame,
                     &handlerData, &establisherFrame, nullptr);
  }

  std::fflush(stderr);
}

// Set by the fault handlers on Linux to print Mono managed frames.
bool allowMonoDebug = false;
