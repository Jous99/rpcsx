# Changes and known issues

**English** | [Español](../es/changes.md)

## Changes from the original RPCSX

**Network**
- The console's IPv4 connections use the PC's; there is a network cable with link
  events, a default route, and `netabort` on sockets and kqueues.
- The emulator answers DHCP and the connection test, and the names of Sony's
  servers are not found. See [wired network](network.md).

**Boot**
- The `machdep.aeolia.alert.thermal*` `sysctl`s report no temperature alert.
- New `/dev/icc_fan` device, with a healthy fan: without it, ShellCore showed the
  temperature warning and turned the console off.
- `/dev/uvd` answers SceVdecProxy's version check.

**Gamepads and keyboard**
- The controller-connected event is sent on `/dev/mbus` at startup. Without it,
  the menu never opened a controller.
- The keyboard and every gamepad are combined into one.
- The PS and Share buttons are mapped.

**Kernel**
- IPMI operation 0x464 returns the client's process type. Without it, the user
  could not be created (CE-32901-5).
- Fixed a fault on thread creation that closed SceShellCore.
- `RPCSX_LOG_LEVEL` chooses how much is logged.

**Graphics**
- `MemoryTableWithPayload` no longer returns gaps as if they were memory areas,
  which closed the emulator at random.
- Display buffer registration goes through the GPU command queue.
- `s_buffer_load_dword*` is evaluated when looking for a shader's resources.
- Draws that are empty or use memory that is not accessible are skipped, and
  commands of processes that have ended are dropped.
- The cache has its own Vulkan scheduler, and submissions are serialized.

**Windows**
- `rpcsx/host` layer that isolates each system's code. See
  [architecture](architecture.md).
- The console's code runs on Windows, with each console process in a process of
  its own.

**Build**
- Builds with GCC 15.

## Known issues

- Some texts are cut off or missing.
- The menu music is off because it could freeze the menu.
- Some `/dev/hid` and `/dev/mbus` requests are placeholders: the controller works,
  but without its sound or extra details.
- SceVencProxy can fail while starting; if a permanent service closes, SceSysCore
  turns the system off.
- `/dev/devctl` cannot be read and ShellCore polls it constantly.
- On Linux, an intermittent SIGBUS has been seen in ShellCore and ShellUI.
- With software graphics (llvmpipe or WSL2), preparing shaders can exceed the
  console's two-second limit and restart the menu.
