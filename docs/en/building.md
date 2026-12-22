# Building

**English** | [Español](../es/building.md)

Building turns the source code into the `rpcsx` program. You only need to do it
the first time and whenever the code changes.

## Requirements

- **Processor:** x86-64. The console's code runs directly on it, so ARM does not
  work.
- **Graphics card:** Vulkan 1.3 with these extensions: `VK_EXT_shader_object`,
  `VK_EXT_separate_stencil_usage`, `VK_KHR_synchronization2`,
  `VK_KHR_dynamic_rendering` and `VK_KHR_swapchain`.
  `VK_KHR_fragment_shader_barycentric` is optional.
- **Memory:** 16 GB recommended.

| System | Tools |
|---|---|
| Windows | Visual Studio 2026 with "Desktop development with C++" and "C++ Clang tools for Windows", CMake 3.20 or later, and Ninja |
| Linux | GCC 14 or later, CMake 3.20 or later, and Ninja |

The code uses GCC and Clang extensions, so on Windows it is built with Clang and
not with Microsoft's `cl` compiler.

## Getting the source

The project uses submodules: other repositories that live inside this one. Their
addresses are relative to GitHub, so when you clone from another server you have
to tell them where they are. On Windows, use Git Bash:

```bash
git clone <this-repository-url> rpcsx
cd rpcsx
git config submodule.3rdparty/llvm/llvm.update none   # large and not needed
git submodule init
for name in $(git config -f .gitmodules --get-regexp 'submodule\..*\.url' \
              | awk '{print $1}' | sed 's/^submodule\.//; s/\.url$//'); do
  rel=$(git config -f .gitmodules "submodule.$name.url")
  case "$rel" in ../../*) git config "submodule.$name.url" "https://github.com/${rel#../../}";; esac
done
git submodule update --init --recursive --depth 1
```

## Building on Windows

Open **x64 Native Tools Command Prompt for VS**, which sets up the Visual Studio
tools, go to the project folder and run:

```bat
cmake -B build-windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build-windows --target rpcsx
```

The first command prepares the build and the second one does it. The program is
`build-windows\bin\rpcsx.exe`.

- **Use `--target rpcsx`.** Without it, the build also tries parts that do not
  work on Windows yet.
- **Close the emulator before building.** Windows cannot replace a program that
  is open and reports "permission denied".
- **If you run out of memory,** add `-j 2` to do fewer things at once.
- FFmpeg is not built on Windows.

### Windows launcher

`tools/launcher-windows` is a console-style window that opens the emulator
without typing commands. It works with the keyboard (arrows, Enter, `S` for
settings and Esc) or with an XInput controller.

![RPCSX launcher](../../tools/launcher-windows/screenshot.png)

It needs the .NET 8 SDK:

```powershell
dotnet build tools/launcher-windows -c Release
```

Then open
`tools/launcher-windows/bin/Release/net8.0-windows/rpcsx-launcher.exe`. It finds
the `rpcsx.exe` in `build-windows/bin` on its own. In its settings, choose the
firmware folder and the folders of extracted games (each with `eboot.bin` and
`sce_sys/param.sfo`). Settings are kept in
`%APPDATA%\rpcsx-launcher\settings.json`.

## Building on Linux

Dependencies on Debian and Ubuntu:

```bash
sudo apt install -y cmake ninja-build build-essential g++-14 pkgconf nasm \
  libunwind-dev libsox-dev libasound2-dev libasound2-plugins libudev-dev \
  libvulkan-dev vulkan-tools \
  libxcb1-dev libx11-dev libwayland-dev libxkbcommon-dev libxrandr-dev \
  libxinerama-dev libxcursor-dev libxi-dev libxext-dev
```

The original RPCSX guides give these lists, which have not been checked in this
fork:

```bash
# Fedora
sudo dnf install cmake libunwind-devel gcc-c++ gcc sox-devel alsa-lib-devel nasm
# Arch
sudo pacman -S libunwind sox git cmake alsa-lib nasm
```

Build:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++-14
cmake --build build -j"$(nproc)"
```

The programs are in `build/bin/`: `rpcsx`, `unself` and `gcn-shader-tool`. A
prebuilt LLVM is downloaded while preparing the build; `-DBUILD_LLVM=ON` builds
it from the submodule instead.

Next step: [firmware and running](firmware-and-running.md).
