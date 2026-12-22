# RPCSX — PS4/5 System Software Fork

An experimental fork of [RPCSX](https://github.com/RPCSX/rpcsx) focused on
booting the **PlayStation 4/5 system software**, from `mini-syscore.elf` up to
the system UI (ShellCore / ShellUI), as a stepping stone towards emulating the
PS5 system software, which shares most of the same kernel and userland
architecture.

The goal is a **cross-platform** emulator: it runs on Linux today, and a native
Windows port (no WSL) is in progress.

> [!WARNING]
> This is research software under heavy development. It does not run games
> and the system UI is not usable end to end yet. Expect crashes.

---

## Table of contents

- [Overview](#overview)
- [Platforms](#platforms)
- [Project status](#project-status)
- [PS5 roadmap](#ps5-roadmap)
- [Requirements](#requirements)
- [Getting the source](#getting-the-source)
- [Building on Linux](#building-on-linux)
- [Building on Windows](#building-on-windows)
  - [Windows launcher](#windows-launcher)
- [Preparing the firmware](#preparing-the-firmware)
- [Running](#running)
- [Network](#network)
- [Controls](#controls)
- [Configuration](#configuration)
- [Debugging tools](#debugging-tools)
- [Architecture: the host layer](#architecture-the-host-layer)
- [Windows port roadmap](#windows-port-roadmap)
- [Changes in this fork](#changes-in-this-fork)
- [Known issues](#known-issues)
- [Legal](#legal)
- [License and credits](#license-and-credits)

---

## Overview

RPCSX runs PS4 x86-64 code natively on the host CPU and reimplements the
console's FreeBSD-based kernel (Orbis) at a high level. System libraries
(`.sprx`) and processes are loaded from a firmware dump of your own console,
and the AMD GCN GPU is emulated on top of Vulkan.

Booting without a game executable starts the real system boot chain:

```
mini-syscore.elf ─► SceSysCore ─► SceShellCore ─► ShellUI (NPXS20001)
                        │
                        ├─► GnmCompositor, orbis_audiod, SceSysAvControl
                        └─► system services (NPXS21000 … NPXS21020)
```

## Platforms

| Host | Status |
|---|---|
| Linux x86-64 | ✅ Supported. Boots the system software. |
| Windows x86-64 (native) | 🚧 Port in progress: `rpcsx.exe` boots mini-syscore → SysCore → ShellCore → ShellUI, each guest process in its own host process, without video output yet. See the [roadmap](#windows-port-roadmap). |
| Windows through WSL2 | ⚠️ Runs the Linux build with software rendering only. |
| macOS | ❌ Not planned for now. |

## Project status

Status of the Linux build:

| Area | Status |
|---|---|
| Boot chain (mini-syscore → SysCore → ShellCore → ShellUI) | ✅ Boots |
| System services (Remote Play, cloud, music, WebRTC, …) | ✅ Start |
| GPU (real Vulkan GPU) | ✅ Stable, ~60 fps compositor on a GTX 1650 |
| GPU (llvmpipe / WSL2) | ⚠️ Works, CPU-rendered and slow |
| System UI rendering (boot logo, dialogs, controller screen) | ✅ Renders |
| Audio | ✅ Through ALSA (PulseAudio/PipeWire) |
| Controller input reaching the system UI | ✅ Keyboard and gamepads (DualShock 4, Xbox, …) |
| Wired network | ✅ Connects and passes the console's own connection test; tested on Windows only, no PSN. See [Network](#network) |
| Video decode/encode daemons (SceVdecProxy / SceVencProxy) | ⚠️ In progress — their exit makes SysCore shut down |
| Intermittent SIGBUS in ShellCore / ShellUI | ❌ Under investigation |
| Games | ❌ Out of scope for now |
| PS5 system software | 🚧 In progress — waiting for a PS5 system software dump |

## PS5 roadmap

The PS5 kernel and userland are close relatives of the PS4 ones, so most of
this fork's work (Orbis kernel, IPMI, system daemons, GPU command processing)
carries over. PS5 support has started in the code (for example the `Ps5`
firmware type and the PS5-only IPMI services), but it cannot be brought up or
tested yet: it needs a **PS5 system software dump from a console we own**.
Until one is available, the PS4 system software remains the test target.

## Requirements

- **CPU:** x86-64. Guest code runs natively, so ARM hosts are not supported.
- **GPU:** Vulkan 1.3 driver exposing at least:
  - `VK_EXT_shader_object`
  - `VK_EXT_separate_stencil_usage`
  - `VK_KHR_synchronization2`
  - `VK_KHR_dynamic_rendering`
  - `VK_KHR_swapchain`
  - optional: `VK_KHR_fragment_shader_barycentric`

  Tested: NVIDIA GeForce GTX 1650 with driver 595 (open kernel modules) and
  Mesa llvmpipe. Mesa `dzn` (WSL2 D3D12) is **not** supported because it lacks
  `VK_EXT_shader_object`.
- **Memory:** 16 GB RAM recommended.
- **Firmware:** a PS4 system software dump from a console you own
  (see [Preparing the firmware](#preparing-the-firmware)).

Toolchains:

| Host | Toolchain |
|---|---|
| Linux | GCC 14 or newer (GCC 15 tested), CMake ≥ 3.20, Ninja. Tested on Ubuntu 24.04 and 26.04. |
| Windows | Visual Studio 2026 with the "Desktop development with C++" workload and the "C++ Clang tools for Windows" component, CMake ≥ 3.20, Ninja. The code relies on GCC/Clang extensions, so it is built with Clang, not with MSVC's `cl`. |

## Getting the source

The submodules use URLs relative to the upstream GitHub organization
(`../../KhronosGroup/...`), so they only resolve when the superproject is
cloned from GitHub. When cloning this fork from another host, point the
submodules at GitHub before fetching them:

```bash
git clone <this-repository-url> rpcsx
cd rpcsx
git config submodule.3rdparty/llvm/llvm.update none   # large, not needed
git submodule init
for name in $(git config -f .gitmodules --get-regexp 'submodule\..*\.url' \
              | awk '{print $1}' | sed 's/^submodule\.//; s/\.url$//'); do
  rel=$(git config -f .gitmodules "submodule.$name.url")
  case "$rel" in ../../*) git config "submodule.$name.url" "https://github.com/${rel#../../}";; esac
done
git submodule update --init --recursive --depth 1
```

On Windows, run these commands from Git Bash.

## Building on Linux

Install the dependencies (Debian/Ubuntu):

```bash
sudo apt install -y cmake ninja-build build-essential g++-14 pkgconf nasm \
  libunwind-dev libsox-dev libasound2-dev libasound2-plugins libudev-dev \
  libvulkan-dev vulkan-tools \
  libxcb1-dev libx11-dev libwayland-dev libxkbcommon-dev libxrandr-dev \
  libxinerama-dev libxcursor-dev libxi-dev libxext-dev
```

Build:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++-14
cmake --build build -j"$(nproc)"
```

The binaries are placed in `build/bin/` (`rpcsx`, `unself`,
`gcn-shader-tool`). A prebuilt LLVM is downloaded during configuration; set
`-DBUILD_LLVM=ON` to build it from the submodule instead.

## Building on Windows

> [!IMPORTANT]
> The native Windows port runs the first guest process (mini-syscore) but
> cannot create guest processes yet, so the boot stops when SysCore is
> spawned. Mechanisms that are not ported stop with a "not implemented on
> Windows yet" message. These steps are for working on the port; see the
> [roadmap](#windows-port-roadmap) for what is missing.

1. Install Visual Studio 2026 Community with the **Desktop development with
   C++** workload and the **C++ Clang tools for Windows** component, plus CMake
   and Ninja (both also ship with Visual Studio).
2. Open **x64 Native Tools Command Prompt for VS 2026**, so that the Windows
   SDK and the Clang toolchain are on `PATH`.
3. Configure and build with Clang:

```powershell
cmake -B build-windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build-windows
```

`clang`/`clang++` (the GNU-style driver) is used on purpose instead of
`clang-cl`, because the build passes GCC-style flags such as `-mfsgsbase`.

FFmpeg is not built on Windows (its build needs a POSIX shell), so AJM audio
decoding answers "not available" there for now.

### Windows launcher

`tools/launcher-windows` is a launcher for Windows with a console-style home
screen: a tile for the system software, one per game, and the game's art as
background. It runs `rpcsx.exe` with `--fw` and shows its output. It works with
the keyboard (arrows, Enter, `S` for settings, Esc) and with an XInput
controller (D-pad or stick, A, B, Y).

![RPCSX launcher](tools/launcher-windows/screenshot.png)

It needs the .NET 8 SDK (installed with Visual Studio's .NET desktop workload,
or on its own):

```powershell
dotnet build tools/launcher-windows -c Release
```

Then run `tools/launcher-windows/bin/Release/net8.0-windows/rpcsx-launcher.exe`.
It finds `rpcsx.exe` in `build-windows/bin` on its own. In its settings, choose
the firmware folder and the folders that hold extracted games (each game folder
has `eboot.bin` and `sce_sys/param.sfo`). Settings are kept in
`%APPDATA%\rpcsx-launcher\settings.json`.

## Preparing the firmware

RPCSX mounts a directory as the console's root filesystem. It must contain a
decrypted system software dump from **your own** console, for example:

```
ps4fw/
├── mini-syscore.elf
├── SceSysAvControl.elf
├── system/
│   ├── common/lib/        # .sprx system libraries
│   ├── common/font/       # system fonts (see below)
│   ├── priv/lib/
│   ├── sys/               # SceSysCore, GnmCompositor, orbis_audiod, ...
│   └── vsh/               # SceShellCore, system apps
├── system_ex/
└── system_data/
```

RPCSX writes to this directory while running, so work on a copy rather than
on your only dump.

**System fonts.** ShellUI crashes at startup if `system/common/font` is
missing (some `md0` dumps don't include it). Copy that folder from your
console. As a stop-gap, free fonts can be placed under the expected names
(`SST-Roman.otf`, `SST-Light.otf`, …); use fonts with metrics close to SST —
DejaVu Sans renders correctly, while Nimbus Sans clips text vertically.

## Running

Boot the system software (no executable argument starts `mini-syscore.elf`):

```bash
cd build/bin
./rpcsx --fw /path/to/ps4fw
```

On hybrid-graphics laptops, select the discrete GPU explicitly:

```bash
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/nvidia_icd.json ./rpcsx --fw /path/to/ps4fw
```

Other options:

| Option | Description |
|---|---|
| `--fw <path>` | Firmware root directory |
| `-m, --mount <host> <virtual>` | Mount an extra host directory |
| `-o, --override <module> <virtual path>` | Override a system module |
| `--gpu <index>` | Vulkan physical device index |
| `--trace` | Trace every syscall |
| `--disable-cache` | Disable the GPU resource cache |
| `--validate` | Enable Vulkan validation layers |

Each guest process writes its log to `log-<pid>.txt` in the working
directory; the GPU process writes `log-gpu.txt`.

## Network

The console sees a network cable that is plugged in whenever the PC has an
IPv4 connection, over Ethernet or Wi-Fi. There is nothing to configure on the
PC.

To try it, open **Settings > Network > Set Up Internet Connection**, choose
**Use a LAN Cable** and **Easy**, and do not use a proxy server. Then:

- **View Connection Status** shows the PC's IP address, netmask, gateway and
  DNS server, and an invented MAC address.
- **Test Internet Connection** shows "Obtain IP Address" and "Internet
  Connection" as successful.

How it works:

- IPv4 TCP and UDP sockets of the console are sockets of the PC. The console
  has no address of its own, so a port that a program of the PC uses is taken.
- DHCP is answered inside the emulator, with the PC's configuration.
- **Sony's servers are blocked on purpose:** `playstation.net`,
  `playstation.com` and `sonyentertainmentnetwork.com` do not resolve, and DNS
  over TCP is refused. Only names are blocked, not IP addresses.
- The connection test normally downloads the list of system updates from Sony.
  The emulator answers that request itself, with an empty list, so the test
  says that the console's network works, not that the PC reaches the internet.

What does not work:

- PSN: signing in fails, and the NAT type can stay on "Checking...".
- IPv6 and raw sockets are placeholders.
- Not tested yet: connections to a server outside the emulator, and Linux.

Blocked names and connections are written to the `log-<pid>.txt` files; search
for `dns:`, `web:` and `inet_connect`.

## Controls

Every connected gamepad (DualShock 4, Xbox, …) is detected automatically,
including ones plugged in while RPCSX runs. The keyboard works at the same time
while the RPCSX window has focus: all inputs are merged into one controller.

| Keyboard | PS4 | Keyboard | PS4 |
|---|---|---|---|
| `Esc` | PS button | `Enter` | Options |
| `X` | ✕ Cross | `C` | ◯ Circle |
| `Z` | ▢ Square | `V` | △ Triangle |
| Arrow keys | D-pad | `W` `A` `S` `D` | Left stick |
| `K` `;` `O` `L` | Right stick | `F` / `'` | L3 / R3 |
| `Q` / `E` | L1 / L2 | `I` / `P` | R1 / R2 |

On a gamepad, the guide button is the PS button and Back/Share is the
touchpad click.

## Configuration

| Environment variable | Effect |
|---|---|
| `RPCSX_LOG_LEVEL` | Kernel log level: `fatal`, `error`, `todo`, `success`, `warning`, `notice` (default) or `trace`. Lower levels run noticeably smoother; `trace` also prints symbolized backtraces. |
| `VK_DRIVER_FILES` | Standard Vulkan loader variable to pick the GPU driver. |
| `RPCSX_NET_LINK` | `up` or `down` plugs in or unplugs the console's network cable, whatever the state of the PC's connection. |
| `RPCSX_MBUS_PAD` | Controller-connected event sent on `/dev/mbus` at boot, as `system:subsystem[:deviceId]` (default `0:0:1000`), or `off` to send none. |

## Debugging tools

| Environment variable | Effect |
|---|---|
| `RPCSX_TRACE_PM4=1` | Print every PM4 packet processed by the graphics pipes. |
| `RPCSX_DEBUG_GPU_RANGES=1` | Print the VM slot behind each memory range the GPU validates. |
| `RPCSX_TRACE_HID=1` | Print every `/dev/hid` ioctl with its first argument words. |

The GPU also reports PM4 packets that stall a ring for more than two seconds,
dumps the command stream around unknown packet types, logs the first use of
every `/dev/gc` request, and logs draws skipped because they reference
unmapped memory.

## Architecture: the host layer

Most of the emulator does not depend on the host OS: the Orbis kernel
(`kernel/orbis`), the GPU emulation (`rpcsx/gpu`), the ELF loader and the
devices. What does depend on it is concentrated in the **host layer**:

```
rpcsx/host/
├── include/rpcsx/host/   # OS-neutral interface, picks the implementation
│   ├── Context.hpp       # guest thread CPU context (registers)
│   ├── File.hpp          # host files: open, read/write, stat, map
│   ├── Memory.hpp        # anonymous memory at fixed addresses
│   ├── Network.hpp       # the PC's IPv4 connection
│   ├── Socket.hpp        # local (AF_UNIX) and IPv4 sockets
│   ├── Thread.hpp        # host thread ids, names, process creation
│   ├── linux/            # Linux implementation headers
│   └── windows/          # Windows implementation headers
├── linux/                # Linux sources (thread.cpp, signals.cpp)
└── windows/              # Windows sources (thread.cpp, signals.cpp, …)
```

Code outside `rpcsx/host` must not use OS-specific APIs for the mechanisms the
host layer covers; it calls the neutral interface instead, and each OS
provides its own implementation (`linux/`, `windows/`). The low-level
library `rx` follows the same rule with `#ifdef` per platform (for example
`rx::mem`, `rx::shared_atomic32`).

## Windows port roadmap

The emulator relies on Linux mechanisms that have no direct Windows
equivalent. Each one gets a neutral interface in the host layer and a Windows
implementation:

| Mechanism | Linux | Windows plan | Status |
|---|---|---|---|
| Guest thread CPU context | `ucontext_t` | `CONTEXT` | ✅ |
| Host memory (`rx::mem`) | `mmap` / `mprotect` | `VirtualAlloc` / `VirtualProtect` | ✅ Private memory |
| Wait/wake on an address (`rx::shared_atomic32`) | `futex` | `WaitOnAddress`; in the shared kernel heap, short polls instead | ✅ |
| Catching guest syscalls | Syscall User Dispatch (`prctl` + `SIGSYS`) | `syscall` rewritten into `ud2` when a module is loaded; the exception handler moves the thread to the host stack, which runs the syscall and returns with `RtlRestoreContext` | ✅ |
| Guest TLS (`fs` base) | `wrfsbase` | `mov reg, fs:[0]` rewritten into a read of a TEB TLS slot; other `fs:[disp]` reads jump to stubs placed after the module | ✅ |
| Faults and guest signals | `sigaction`, `SIGSEGV`, `SIGUSR1` | Vectored exception handlers; `SuspendThread` + `SetThreadContext` to suspend threads and deliver guest signals | ⚠️ Untested; a thread waiting inside the host is only interrupted once the wait ends |
| Guest memory at fixed addresses | 1 TB `memfd` mapped with `MAP_FIXED` | Paging-file sections mapped over placeholders (`VirtualAlloc2`, `MapViewOfFile3`); the guest range is reserved from the entry point | ✅ |
| Kernel heap shared between processes | `MAP_SHARED` heap inherited through `fork` | Named paging-file section mapped at the same address in every process, committed on first access | ✅ |
| Guest processes | `fork()` | `rpcsx.exe --fork`: the new process attaches to the kernel heap, copies the guest memory of its parent, duplicates its host handles and goes on from the parent's syscall | ✅ |
| Host files (`/dev`, VFS) | POSIX `open` / `read` / `getdents` | Win32 file API | ✅ |
| Local sockets | `AF_UNIX` | `AF_UNIX` in Winsock; `socketpair` through a temporary listening socket; readiness for `kqueue` through `WSAPoll` | ✅ |
| Bind mounts (`nullfs`) | Symbolic links | Directory junctions (no privileges needed) | ✅ |
| Unwinding through guest code | `__register_frame` | `RtlAddFunctionTable` | ❌ |
| Audio | ALSA | WASAPI | ⚠️ Silent output device |
| Window and input | GLFW (X11/Wayland) | GLFW (Win32) | ✅ GLFW is cross-platform |

Milestones:

1. ✅ **Builds on Windows:** every target compiles with Clang; mechanisms not
   yet ported stop with a clear "not implemented on Windows" message.
2. ✅ **Runs one process:** syscall and TLS rewriting, guest threads, faults
   and memory. mini-syscore mounts the filesystems and enters normal mode,
   then stops because it cannot spawn SysCore.
3. ✅ **Boots the system software:** guest processes, shared kernel heap,
   cross-process waits and local sockets: SysCore starts SceSysAvControl,
   orbis_audiod, GnmCompositor and SceShellCore, which launches ShellUI.
4. **Video output:** the GPU process (until then the display device works
   without one and drops GPU work).

## Changes in this fork

Compared to upstream RPCSX:

**System boot**
- Report no thermal alert through `machdep.aeolia.alert.thermal*` sysctls.
- New `/dev/icc_fan` device reporting a healthy fan (its absence made
  ShellCore show the temperature warning and shut down).
- `/dev/uvd` answers the firmware version check SceVdecProxy requires.

**Input**
- A controller-connected event (`system` 0) is sent on `/dev/mbus` at boot.
  SceSysCore registers the pad and ShellCore/ShellUI then open and read it
  through `/dev/hid`; without it the system UI never opened a pad.
- The keyboard and every connected gamepad are merged into one pad state
  (previously only the first gamepad was read and the keyboard was ignored).
- Gamepad PS and Share buttons mapped.

**Network**
- IPv4 sockets backed by host sockets, a wired interface with link events, a
  default route, and `netabort` on sockets and kqueues.
- DHCP and the console's connection test are answered inside the emulator;
  names of Sony's servers do not resolve. See [Network](#network).

**Kernel**
- IPMI op 0x464 (`sceIpmiMgrGetClientProcTypeBySessionKid`) reports the
  client process's budget type. Unimplemented, it left the output at 0 and
  SceUserService refused to create the user at the end of the initial setup
  (CE-32901-5, `SCE_USER_SERVICE_ERROR_INTERNAL`).
- Fixed a race on thread creation that passed a null host thread handle to
  `pthread_setschedparam`/`pthread_setaffinity_np`/`pthread_sigqueue` and
  killed SceShellCore.
- `RPCSX_LOG_LEVEL` and backtraces only at trace level (log volume of a full
  boot reduced from ~280k to ~57k lines).

**GPU**
- Fixed `MemoryTableWithPayload` returning "Close" nodes (a gap between two
  areas treated as an existing area), which handed the GPU cache a destroyed
  `std::shared_ptr` and crashed `getImage`/`getBuffer` at random.
- Display buffer registration goes through the GPU command ring instead of
  mutating shared `processInfo` from guest processes.
- Evaluate `s_buffer_load_dword*` when resolving shader resources (T#/V#/S#
  fetched through a buffer, used by the system UI).
- Skip draws that reference memory not GPU-readable by the owning process, and
  empty indexed draws; drop queued command buffers of exited processes.
- Separate Vulkan scheduler for the cache-update thread and serialized queue
  submission/presentation.

**Portability**
- New host layer (`rpcsx/host`) isolating OS-specific code, starting with the
  guest thread CPU context.
- `rx` gained Windows implementations of `rx::mem` and fixes to the Windows
  `rx::shared_atomic32`.
- Files, sockets, thread names, process creation and fault handling go
  through the host layer, with Windows implementations; `rpcsx.exe` builds
  with Clang on Windows.
- Guest code runs on Windows: syscalls and TLS reads are rewritten when a
  module is loaded (`rx::thread::patchGuestCode`).
- GPU register and descriptor bitfields keep the same layout under the
  Microsoft ABI.

**Build**
- Builds with GCC 15.

## Known issues

- Some `/dev/hid` and `/dev/mbus` requests are still stubs (pad sub-device
  info `0x8010480c`, `SCE_MBUS_KMOD_IOCTL_GET_DEVICE_INFO`); the controller
  works without them, but its audio and extended info are not reported.
- **SceVencProxy** still fails during initialization; when a resident daemon
  dies, SceSysCore shuts the system down.
- **Intermittent SIGBUS** in ShellCore/ShellUI (inside RPCSX's memory mapping
  path) — not caused by `/dev/shm` exhaustion.
- **`/dev/devctl`** reads are not implemented; ShellCore polls it in a loop.
- **Software rendering** (llvmpipe, e.g. under WSL2) can exceed the
  compositor's 2-second GPU timeout while compiling shaders, causing "Hp3d time
  out" resets.

## Legal

This project contains no Sony firmware, keys or other copyrighted material.
You must provide a system software dump from a console you own. Do not use
this project for piracy. PlayStation, PS4, PS5 and DUALSHOCK are trademarks of
Sony Interactive Entertainment Inc.; this project is not affiliated with or
endorsed by Sony.

## License and credits

Licensed under the [GNU General Public License v2.0](LICENSE), like upstream
RPCSX.

Built on the work of the [RPCSX](https://github.com/RPCSX/rpcsx) team and
contributors, and of the [RPCS3](https://github.com/RPCS3/rpcs3) project,
whose code RPCSX includes.
