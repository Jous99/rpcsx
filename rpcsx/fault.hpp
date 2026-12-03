#pragma once

// Host faults (Linux signals, Windows exceptions) raised by guest or host code.

#include <cstdint>

// Installs the fault handlers of this host process.
void setupSigHandlers();

// Lets the GPU cache handle an access to a page it watches or locks: waits for
// the GPU to release the page and restores its protection. Returns true when
// the faulting access can be retried.
bool handleGpuCacheFault(std::uintptr_t address, bool isWrite);
