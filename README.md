# RPCSX — PS4 System Software Fork

An experimental fork of [RPCSX](https://github.com/RPCSX/rpcsx) focused on
booting the **PlayStation 4 system software** — from `mini-syscore.elf` up to
the system UI (ShellCore / ShellUI) — on Linux, with a native Windows port in
progress, as a stepping stone towards emulating the PS5 system software, which
shares most of the same kernel and userland architecture.

> [!WARNING]
> This is research software under heavy development. It does not run games
> and the system UI is not usable end to end yet. Expect crashes.

---

## Table of contents

- [Overview](#overview)
- [Project status](#project-status)
- [Platforms](#platforms)
- [PS5 roadmap](#ps5-roadmap)
- [Requirements](#requirements)
- [Building](#building)
- [Preparing the firmware](#preparing-the-firmware)
- [Running](#running)
- [Controls](#controls)
- [Configuration](#configuration)
- [Debugging tools](#debugging-tools)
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

## Project status

| Area | Status |
|---|---|
| Boot chain (mini-syscore → SysCore → ShellCore → ShellUI) | ✅ Boots |
| System services (Remote Play, cloud, music, WebRTC, …) | ✅ Start |
| GPU (real Vulkan GPU) | ✅ Stable, ~60 fps compositor on a GTX 1650 |
| GPU (llvmpipe / WSL2) | ⚠️ Works, CPU-rendered and slow |
| System UI rendering (boot logo, dialogs, controller screen) | ✅ Renders |
| Audio | ✅ Through ALSA (PulseAudio/PipeWire) |
| Controller input reaching the system UI | ❌ In progress |
| Video decode/encode daemons (SceVdecProxy / SceVencProxy) | ⚠️ In progress — their exit makes SysCore shut down |
| Intermittent SIGBUS in ShellCore / ShellUI | ❌ Under investigation |
| Games | ❌ Out of scope for now |
| Windows host (native, no WSL) | 🚧 Port in progress on the `windows-port` branch |
| PS5 system software | 🚧 In progress — waiting for a PS5 system software dump |

## Platforms

| Host | Status |
|---|---|
| Linux x86-64 | ✅ Supported; this is where the system software boots today |
| Windows 10/11 x86-64 | 🚧 Native port in progress (branch `windows-port`) |
| WSL2 | ⚠️ Runs the Linux build with software rendering only |

The emulator stays a single code base for every host. Host-specific code
(threads, signals and exceptions, memory mapping, files, sockets) lives behind
a small host layer under `rpcsx/host/`, with one implementation per OS. The
Windows port replaces the Linux-only mechanisms RPCSX relies on:

| Linux mechanism | Windows replacement |
|---|---|
| Syscall User Dispatch (`SIGSYS`) to catch guest syscalls | Rewriting guest `syscall` instructions when modules load |
| `wrfsbase` for the guest TLS | Rewriting guest `fs:` accesses |
| Signals (`SIGSEGV`, `SIGUSR1`) | Vectored exception handlers, thread suspension |
| `fork()` for guest processes | `CreateProcess` with a shared kernel heap |
| `mmap` of shared memory files | Sections and placeholder views (`MapViewOfFile3`) |
| ALSA / sox audio | WASAPI |

Windows builds use Visual Studio 2026 with its Clang tools. The port is not
usable yet; see the `windows-port` branch README for its milestones.

## PS5 roadmap

The PS5 kernel and userland are close relatives of the PS4 ones, so most of
this fork's work (Orbis kernel, IPMI, system daemons, GPU command processing)
carries over. PS5 support has started in the code (for example the `Ps5`
firmware type and the PS5-only IPMI services), but it cannot be brought up or
tested yet: it needs a **PS5 system software dump from a console we own**.
Until one is available, the PS4 system software remains the test target.

## Requirements

- **Host:** Linux x86-64 (tested on Ubuntu 24.04 and 26.04). WSL2 works with
  software rendering only. A native Windows port is in progress (see
  [Platforms](#platforms)).
- **Compiler:** GCC 14 or newer (GCC 15 tested), CMake ≥ 3.20, Ninja.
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

## Building

Install the dependencies (Debian/Ubuntu):

```bash
sudo apt install -y cmake ninja-build build-essential pkgconf nasm \
  libunwind-dev libsox-dev libasound2-dev libasound2-plugins libudev-dev \
  libvulkan-dev vulkan-tools \
  libxcb1-dev libx11-dev libwayland-dev libxkbcommon-dev libxrandr-dev \
  libxinerama-dev libxcursor-dev libxi-dev libxext-dev
```

Clone with submodules and build:

```bash
git clone --recursive <this-repository-url> rpcsx
cd rpcsx
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

The binaries are placed in `build/bin/` (`rpcsx`, `unself`,
`gcn-shader-tool`). A prebuilt LLVM is downloaded during configuration; set
`-DBUILD_LLVM=ON` to build it from the submodule instead.

> [!TIP]
> The LLVM submodule is large and not needed by default. To skip it:
> `git config submodule.3rdparty/llvm/llvm.update none` before running
> `git submodule update --init --recursive`.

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

## Controls

A connected gamepad (DualShock 4, Xbox, …) is detected automatically. Without
one, the keyboard is used while the RPCSX window has focus.

| Keyboard | PS4 | Keyboard | PS4 |
|---|---|---|---|
| `Esc` | PS button | `Enter` | Options |
| `X` | ✕ Cross | `C` | ◯ Circle |
| `Z` | ▢ Square | `V` | △ Triangle |
| Arrow keys | D-pad | `W` `A` `S` `D` | Left stick |
| `K` `;` `O` `L` | Right stick | `F` / `'` | L3 / R3 |
| `Q` / `E` | L1 / L2 | `I` / `P` | R1 / R2 |

On a gamepad, the guide button is the PS button and Back/Share is the
touchpad click. `Esc` keeps working as the PS button while a gamepad is
connected.

## Configuration

| Environment variable | Effect |
|---|---|
| `RPCSX_LOG_LEVEL` | Kernel log level: `fatal`, `error`, `todo`, `success`, `warning`, `notice` (default) or `trace`. Lower levels run noticeably smoother; `trace` also prints symbolized backtraces. |
| `VK_DRIVER_FILES` | Standard Vulkan loader variable to pick the GPU driver. |

## Debugging tools

| Environment variable | Effect |
|---|---|
| `RPCSX_TRACE_PM4=1` | Print every PM4 packet processed by the graphics pipes. |
| `RPCSX_DEBUG_GPU_RANGES=1` | Print the VM slot behind each memory range the GPU validates. |

The GPU also reports PM4 packets that stall a ring for more than two seconds,
dumps the command stream around unknown packet types, logs the first use of
every `/dev/gc` request, and logs draws skipped because they reference
unmapped memory.

## Changes in this fork

Compared to upstream RPCSX:

**System boot**
- Report no thermal alert through `machdep.aeolia.alert.thermal*` sysctls.
- New `/dev/icc_fan` device reporting a healthy fan (its absence made
  ShellCore show the temperature warning and shut down).
- `/dev/uvd` answers the firmware version check SceVdecProxy requires.

**Kernel**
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
- Gamepad PS and Share buttons mapped.

**Build**
- Builds with GCC 15.

## Known issues

- **Controller input** does not reach the system UI yet: several `/dev/hid`
  requests used by `libScePad` are not implemented.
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
