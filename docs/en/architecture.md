# Architecture

**English** | [Español](../es/architecture.md)

## Overview

RPCSX runs the PS4's x86-64 code directly on the PC's processor. What it imitates
is what surrounds that code: the console's kernel (Orbis, based on FreeBSD) and
the AMD GCN graphics card, which is translated to Vulkan. The system libraries
and programs are the firmware's own.

Without a program name, it starts the system's real boot chain:

```
mini-syscore.elf ─► SceSysCore ─► SceShellCore ─► ShellUI (NPXS20001)
                        │
                        ├─► GnmCompositor, orbis_audiod, SceSysAvControl
                        └─► system services (NPXS21000 … NPXS21020)
```

## The host layer

The "host" is the PC. Most of the emulator is the same on Windows and Linux: the
kernel (`kernel/orbis`), the graphics part (`rpcsx/gpu`), the program loader and
the devices. What differs is in `rpcsx/host`:

```
rpcsx/host/
├── include/rpcsx/host/   # common interface; picks each system's version
│   ├── Context.hpp       # processor registers of a console thread
│   ├── File.hpp          # files
│   ├── Memory.hpp        # memory at fixed addresses
│   ├── Network.hpp       # the PC's IPv4 connection
│   ├── Socket.hpp        # local (AF_UNIX) and IPv4 sockets
│   ├── Thread.hpp        # threads and processes
│   ├── linux/
│   └── windows/
├── linux/                # Linux sources
└── windows/              # Windows sources
```

Code outside `rpcsx/host` must not use Windows or Linux functions for what that
layer already covers: it calls the common interface. The `rx` library follows
the same rule with `#ifdef`.

## How it was ported to Windows

| Mechanism | Linux | Windows |
|---|---|---|
| Thread context | `ucontext_t` | `CONTEXT` |
| PC memory (`rx::mem`) | `mmap` / `mprotect` | `VirtualAlloc` / `VirtualProtect` |
| Waiting on an address (`rx::shared_atomic32`) | `futex` | `WaitOnAddress`; short polls in shared memory |
| The console's system calls | Syscall User Dispatch (`prctl` and `SIGSYS`) | When a module is loaded, `syscall` becomes `ud2`, handled by the exception handler |
| Each thread's own data (`fs`) | `wrfsbase` | `fs:[…]` reads are rewritten when the module is loaded |
| Faults and signals | `sigaction`, `SIGSEGV`, `SIGUSR1` | Exception handlers, `SuspendThread` and `SetThreadContext` |
| Console memory at fixed addresses | 1 TB `memfd` with `MAP_FIXED` | Sections over reserved space (`VirtualAlloc2`, `MapViewOfFile3`) |
| Shared kernel memory | `MAP_SHARED` inherited through `fork` | Named section, at the same address in every process |
| Console processes | `fork()` | `rpcsx.exe --fork`: the new process copies its parent's memory and goes on from the same point |
| Files | POSIX | Win32 file API |
| Local sockets | `AF_UNIX` | Winsock's `AF_UNIX` |
| Mounts (`nullfs`) | Symbolic links | Directory junctions |
| Sound | ALSA | WASAPI |
| Window and gamepads | GLFW | GLFW |

Following the stack through the console's code (`RtlAddFunctionTable`) is still
missing on Windows.

## PS5

The PS5 kernel and programs are close relatives of the PS4 ones, so much of the
work serves both. The code already has some pieces (the `Ps5` firmware type and
its IPMI services), but they cannot be tested without a **system software dump
from a PS5 we own**.
