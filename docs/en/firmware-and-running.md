# Firmware and running

**English** | [Español](../es/firmware-and-running.md)

## Preparing the firmware

The firmware is the console's system software. RPCSX does not include it: you
need a decrypted dump of **your own** PS4, in a folder like this:

```
ps4fw/
├── mini-syscore.elf
├── SceSysAvControl.elf
├── system/
│   ├── common/lib/        # .sprx libraries
│   ├── common/font/       # system fonts
│   ├── priv/lib/
│   ├── sys/               # SceSysCore, GnmCompositor, orbis_audiod…
│   └── vsh/               # SceShellCore and system apps
├── system_ex/
└── system_data/
```

**Always work on a copy.** The emulator writes to that folder while it runs: it
keeps the users and settings there.

**When copying it on Windows,** leave out `mnt`: it holds links to other folders
and the copy can fill the disk.

```powershell
robocopy D:\firmware D:\firmware-copy /E /XJ /XD mnt
```

**Fonts.** If `system/common/font` is missing, the menu closes at startup. Copy
that folder from your console. Other fonts, renamed, also work, but the texts can
be out of place.

## Running

On Windows:

```powershell
build-windows\bin\rpcsx.exe --fw D:\path\to\firmware
```

On Linux:

```bash
cd build/bin
./rpcsx --fw /path/to/firmware
```

Without a program name, it starts `mini-syscore.elf` and then the rest of the
system. On Linux laptops with two graphics cards, choose the dedicated one:

```bash
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/nvidia_icd.json ./rpcsx --fw /path/to/firmware
```

## Controls

Gamepads (DualShock 4, Xbox…) are detected on their own, also when you connect
them with the emulator open. The keyboard works at the same time while the RPCSX
window is in front.

| Keyboard | PS4 | Keyboard | PS4 |
|---|---|---|---|
| `Esc` | PS button | `Enter` | Options |
| `X` | ✕ Cross | `C` | ◯ Circle |
| `Z` | ▢ Square | `V` | △ Triangle |
| Arrows | D-pad | `W` `A` `S` `D` | Left stick |
| `K` `;` `O` `L` | Right stick | `F` / `'` | L3 / R3 |
| `Q` / `E` | L1 / L2 | `I` / `P` | R1 / R2 |

Keys go by their position on a US keyboard: on a Spanish one, `;` is `Ñ` and `'`
is `´`. On a gamepad, the center button is the PS button and Back/Share is the
touchpad click.

## Options

| Option | What it does |
|---|---|
| `--fw <folder>` | Firmware folder |
| `-m`, `--mount <real folder> <console folder>` | Adds another folder to the console |
| `-o`, `--override <module> <console path>` | Replaces a system module |
| `--gpu <number>` | Graphics card to use |
| `--system --safemode` | Starts in safe mode; also pass `/mini-syscore.elf` |
| `--trace` | Logs every system call |
| `--disable-cache` | Turns off the graphics resource cache |
| `--validate` | Turns on the Vulkan validation layers |

Other settings are environment variables:

| Variable | What it does |
|---|---|
| `RPCSX_NET_LINK` | `up` plugs in the console's network cable and `down` unplugs it. See [wired network](network.md). |
| `RPCSX_LOG_LEVEL` | How much is written to the logs. See [debugging](debugging.md). |
| `RPCSX_MBUS_PAD` | Controller-connected event sent at startup, as `system:subsystem[:deviceId]` (default `0:0:1000`), or `off` to send none. |
| `RPCSX_SHELL_MUSIC` | `1` turns on the menu music, which can still freeze it. |
| `VK_DRIVER_FILES` | Vulkan variable that chooses the graphics driver. |

In PowerShell, set them before opening the emulator; they last until you close
that window:

```powershell
$env:RPCSX_NET_LINK = "down"
```

## Opening a single program

Taken from the original RPCSX guides and not tested in this fork:

```bash
./rpcsx --mount <firmware>/system /system --mount <program folder> /app0 /app0/program.elf
```
