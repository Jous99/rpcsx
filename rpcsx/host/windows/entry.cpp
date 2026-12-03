// Entry point of rpcsx.exe on Windows.
//
// Guest memory lives at fixed low addresses (executables are linked at
// 0x400000), but rpcsx.exe has a fixed base, so Windows hands out the
// process's own memory from the bottom of the address space, right where the
// guest needs it. Reserving the guest range here, before the C runtime and
// the static constructors allocate anything, keeps it free. vm::initialize
// takes the reservations over through rx::mem::reserveAvailable.

#include "orbis-config.hpp"
#include "rx/mem.hpp"

// The C runtime's own entry point, which runs main().
extern "C" unsigned long mainCRTStartup(void *);

extern "C" unsigned long rpcsxEntry(void *peb) {
  rx::mem::reserveEarly(reinterpret_cast<void *>(orbis::kMinAddress),
                        orbis::kMaxAddress - orbis::kMinAddress);
  return mainCRTStartup(peb);
}
