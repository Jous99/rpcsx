# RPCSX: PS4 and PS5 system software

**English** | [Español](README.es.md)

Experimental fork of [RPCSX](https://github.com/RPCSX/rpcsx) focused on booting
the **PS4 system software**, from `mini-syscore.elf` to the console's menu. It
is the step before emulating the PS5 one, which shares much of its kernel and
system programs with it.

The goal is a **cross-platform** emulator, for Linux and for Windows without
WSL.

> [!WARNING]
> This is research software under heavy development. It does not run games, and
> it can close or stop responding.

## Documentation

The details are in the [docs](docs/en/README.md) folder:

| Guide | What it explains |
|---|---|
| [Building](docs/en/building.md) | Requirements, getting the source and building on Windows and Linux |
| [Firmware and running](docs/en/firmware-and-running.md) | Preparing the firmware, starting, controls and options |
| [Wired network](docs/en/network.md) | What works, what does not and how to try it |
| [PSN services](docs/en/psn-services.md) | What the system asks Sony for and what rpsxn would have to answer |
| [Debugging](docs/en/debugging.md) | Logs and variables for finding faults |
| [Architecture](docs/en/architecture.md) | How it works inside and how it was ported to Windows |
| [Changes and known issues](docs/en/changes.md) | Differences from the original RPCSX and open problems |

## Quick start on Windows

Once the code is [downloaded and built](docs/en/building.md) and the
[firmware is ready](docs/en/firmware-and-running.md):

```powershell
build-windows\bin\rpcsx.exe --fw D:\path\to\firmware
```

## Status

| Part | Status |
|---|---|
| Boot to the menu | ✅ On Windows and Linux; some boots can fail |
| Picture | ✅ With Vulkan on a real graphics card; some texts are cut off |
| Sound | ⚠️ Works, without the menu music |
| Keyboard and gamepads | ✅ |
| Wired network | ✅ Passes the console's connection test; tested on Windows only. [Details](docs/en/network.md) |
| PSN | ❌ Sony's servers are blocked on purpose |
| Games | ❌ Out of scope for now |
| PS5 system software | 🚧 Waiting for a dump from a PS5 we own |

## Legal

This project contains no Sony firmware, keys or other copyrighted material. You
must provide a system software dump from a console you own. Do not use it for
piracy. PlayStation, PS4, PS5 and DUALSHOCK are trademarks of Sony Interactive
Entertainment Inc.; this project is not affiliated with or endorsed by Sony.

## License and credits

Licensed under the [GNU General Public License v2.0](LICENSE), like the original
RPCSX.

Built on the work of the [RPCSX](https://github.com/RPCSX/rpcsx) team and
contributors, and of the [RPCS3](https://github.com/RPCS3/rpcs3) project, whose
code RPCSX includes.
