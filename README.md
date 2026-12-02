# RPCSX — PS4 System Software Fork

An experimental fork of [RPCSX](https://github.com/RPCSX/rpcsx) focused on
booting the **PlayStation 4 system software** — from `mini-syscore.elf` up to
the system UI (ShellCore / ShellUI) — on Linux, as a stepping stone towards
emulating the PS5 system software, which shares most of the same kernel and
userland architecture.

> [!WARNING]
> This is research software under heavy development. It does not run games
> and the system UI is not usable end to end yet. Expect crashes.

---

## Table of contents

- [Overview](#overview)
- [Project status](#project-status)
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
| GPU (real Vulkan GPU) | ✅ Stable; system UI up to ~60 fps on an RTX 4070 with Resizable BAR |
| GPU (llvmpipe / WSL2) | ⚠️ Works, CPU-rendered and slow |
| System UI rendering (boot logo, dialogs, controller screen) | ✅ Renders |
| Audio | ✅ Through ALSA (PulseAudio/PipeWire) |
| Controller input reaching the system UI | ✅ Keyboard and gamepads (DualShock 4, Xbox, …) |
| Video decode/encode daemons (SceVdecProxy / SceVencProxy) | ⚠️ In progress — their exit makes SysCore shut down |
| Intermittent SIGBUS in ShellCore / ShellUI | ❌ Under investigation |
| Games | ❌ Out of scope for now |

## Requirements

- **Host:** Linux x86-64 (tested on Ubuntu 24.04 and 26.04). WSL2 works with
  software rendering only.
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
| `RPCSX_GPU_REBAR` | `0` keeps GPU-visible guest buffers in system RAM even when Resizable BAR exposes CPU-mappable VRAM (default: use VRAM when available). |
| `RPCSX_GPU_SUBMIT_WAIT=1` | `Scheduler::submit()` waits for the previous submission to finish before queueing the next one (old behaviour). |
| `RPCSX_VK_DEBUG_PRINTF=1` | With `--validate`, also enable shader `debugPrintf` (off by default: the validation layer crashes in `vkQueueSubmit2` with it). |
| `RPCSX_GPU_ASYNC_DRAWS` | `0` waits for the GPU after every draw and dispatch instead of recycling their pooled resources once the GPU is done. |
| `RPCSX_GPU_COPY_ON_WRITE` | `0` waits for the GPU before refreshing a guest buffer it may still read, instead of giving that range a fresh buffer. |
| `RPCSX_GPU_BATCH_WRITEBACK` | Experimental: `1` writes rendered surfaces back to guest memory once per EOP instead of after every draw (cuts tiling traffic ~5×, but the system UI still renders wrong with it). |
| `RPCSX_GPU_SYNC_AT_EOP` | `0` waits for the GPU after every image write-back instead of only at `EVENT_WRITE_EOP`/`RELEASE_MEM`. |
| `RPCSX_GPU_DELAYED_FLUSH` | `1` writes image buffers back to guest memory lazily. Off by default: other processes' GPU caches miss the pending write-back and render stale data. |
| `RPCSX_NET_LINK` | `up` reports the emulated `eth0` as having a link; by default it has none (cable unplugged). |
| `RPCSX_NETCONTROL_FAIL` | `1` makes the `netcontrol` syscall fail, as if there were no network device. |
| `RPCSX_MBUS_PAD` | Controller-connected event sent on `/dev/mbus` at boot, as `system:subsystem[:deviceId]` (default `0:0:1000`), or `off` to send none. |

## Debugging tools

| Environment variable | Effect |
|---|---|
| `RPCSX_TRACE_PM4=1` | Print every PM4 packet processed by the graphics pipes. |
| `RPCSX_DEBUG_GPU_RANGES=1` | Print the VM slot behind each memory range the GPU validates. |
| `RPCSX_TRACE_HID=1` | Print every `/dev/hid` ioctl with its first argument words. |
| `RPCSX_SYSCALL_PROFILE=1` | Every 2 s, report guest threads issuing more than 1000 syscalls/s and their top syscalls (finds guest busy loops). `2` also reports every syscall blocking over 100 ms. |
| `RPCSX_DEBUG_GPU_WAITS=1` | Every 5 s, list the source lines where the GPU thread waited on the GPU, with count and total time, and the tiling/detiling traffic. |
| `RPCSX_TRACE_UMTX=<addr>` | Log waits on and wakeups of one guest condition variable; `pid:<pid>` logs every one of that process. |
| `RPCSX_TRACE_IPMI_EVF=1` | Log IPMI client event flag sets and successful polls (how SceNetCtl and other servers signal callbacks to their clients). |
| `RPCSX_TRACE_THREAD=<text>` | Log every syscall (number, arguments, result) of guest threads whose name contains `<text>`; `RPCSX_TRACE_THREAD_SKIP=<n,n,...>` leaves out noisy syscall numbers. Console writes from those threads also print a guest backtrace. |
| `RPCSX_TRACE_GC_EVENTS=1` | Timestamped log of graphics core kevent registrations, emissions and deliveries. |
| `RPCSX_LEGACY_KEVENT`, `RPCSX_LEGACY_PIPE`, `RPCSX_LEGACY_SOCKET`, `RPCSX_LEGACY_ALSA` | Restore the pre-optimization behaviour of each fix below, for A/B testing. |

Every 300 flips the GPU prints the frame rate and how long it was blocked in
`glfwPollEvents`, swapchain acquire and present.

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

**Input**
- A controller-connected event (`system` 0) is sent on `/dev/mbus` at boot.
  SceSysCore registers the pad and ShellCore/ShellUI then open and read it
  through `/dev/hid`; without it the system UI never opened a pad.
- The keyboard and every connected gamepad are merged into one pad state
  (previously only the first gamepad was read and the keyboard was ignored).
- Gamepad PS and Share buttons mapped.

**Performance**
- Removed guest busy loops that kept ~5 host cores at 100% (idle CPU
  559% → 20%): `kevent` honours `EV_CLEAR`, pipe reads block, reads from
  network sockets with no host backing wait instead of failing at once,
  `kevent` blocks in `ppoll()` on host fds, and ALSA writes wait with
  `snd_pcm_wait()` instead of spinning.
- The `0x84` graphics core event, which stayed triggered and spun
  GnmCompositor's event handler, is edge triggered and re-armed every vblank.
- Image write-backs no longer wait for the GPU at every cache tag release; the
  wait happens once at `EVENT_WRITE_EOP`/`RELEASE_MEM`, when the guest can
  observe the result.
- Flips draw into offscreen present slots and copy to the swapchain in a
  separate submission, so waiting for the window system no longer stalls the
  GPU timeline of every process.
- Draws and dispatches no longer wait for the GPU one by one: their pooled
  descriptor sets, memory tables and tag storage return to the pools once the
  GPU is done (at the next EOP, or every 16 releases). The CPU only waits
  before it overwrites or reads back a GPU-visible guest buffer.
- Refreshing a guest buffer an earlier draw may still read gives that range a
  fresh buffer (copy-on-write) instead of waiting for the GPU.
- GPU-visible guest buffers use CPU-mappable VRAM when Resizable BAR is
  available instead of system RAM, which cut GPU time per draw from ~21 ms
  (PCIe stalls) to ~2 ms.
- Fixed pipe writes overwriting earlier unread data.

**Network (towards a "no cable" console)**
- `NET_COMMON_net_flag` defaults to 1. Unset it read as 0, and ShellCore's
  SceNetCtl treated networking as disabled and gave up at boot (0x8041210d).
- `netgetiflist` reports `lo0` and `eth0` (it reported no interfaces, so the
  Ethernet event callbacks were never registered).
- Network event callbacks (`netcontrol` 0x20000003 / 0x10000002): event
  sockets get an event emitter and become readable when events are pending.
  Interface up/down (`SIOCSIFFLAGS`) is confirmed with the events SceNetCtl
  waits for (0x20000000 / 0x40000000), and the missing link is reported as
  an Ethernet link change (0x1) on `eth0` — SceNetCtl was stuck since boot
  waiting for those confirmations.
- IPMI `PollEventFlag` tests the pattern passed by the caller. It used the
  output variable as the pattern (garbage in `sceNetCtlCheckCallback`) and,
  with OR|CLEAR, consumed other events' bits, so ShellUI never got NetCtl
  callbacks and the initial setup's network check never finished.
- `SIOCGIFFLAGS` and the Ethernet link mode query report "up, no link"
  instead of leaving the guest's buffers untouched.
- `kevent` timeouts below 1 ms are rounded up, like FreeBSD's tick.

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
- Color targets drawn with a scissor that starts at x > 0 use the surface's
  real pitch (`CB_COLOR_PITCH`). They used the scissor's width, below the
  image width: the copy engine faulted (NVIDIA Xid 39) and the GPU thread hung
  on the initial setup's time zone screen. T# pitches below the width are
  clamped too.
- When the GPU thread stalls for 5 s, the watchdog prints the last 256 GPU
  copies (`[copytrace]`) along with its backtrace.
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
- Every draw that renders to a surface re-tiles the whole surface back to
  guest memory (~2 GB/s for the system UI). Batching it per EOP
  (`RPCSX_GPU_BATCH_WRITEBACK=1`) renders wrong: some reader still sees the
  surface before its write-back.
- Intermittent GPU abort `unexpected pm4 packet type 0` and ShellUI
  `thread exits with resources held` (seen rarely, not tied to the changes
  above in A/B runs).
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
