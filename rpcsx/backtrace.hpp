#pragma once

#include "rpcsx/host/Context.hpp"
#include <cstddef>
#include <cstdint>

namespace orbis {
struct Thread;
}

namespace rx {
std::size_t printAddressLocation(char *dest, std::size_t destLen,
                                 orbis::Thread *thread, std::uint64_t address);
void printStackTrace(rpcsx::host::NativeContext *context, int fileno);
void printStackTrace(rpcsx::host::NativeContext *context, orbis::Thread *thread,
                     int fileno);
} // namespace rx
