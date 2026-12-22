# Debugging

**English** | [Español](../es/debugging.md)

Debugging is finding out why something fails. Start with the logs.

## Logs

They are written to the folder you open the emulator from, and **each start
deletes the previous ones**: copy the ones you want to keep.

| File | Contents |
|---|---|
| `log-<number>.txt` | One process of the console |
| `log-gpu.txt` | The graphics part |
| `tty.txt` | What the console writes itself |

Usual numbers: 20001 is SysCore, 40001 the picture compositor, 50001 ShellCore
and 60001 the menu (ShellUI).

## Variables

| Variable | What it does |
|---|---|
| `RPCSX_LOG_LEVEL` | Level of detail: `fatal`, `error`, `todo`, `success`, `warning` (default), `notice` or `trace`. More detail makes it slower. |
| `RPCSX_DUMP_THREADS=<seconds>` | Writes what each thread is doing, every that many seconds. Useful when something is stuck. |
| `RPCSX_TRACE_PM4=1` | Writes every command the graphics part receives. |
| `RPCSX_DEBUG_GPU_RANGES=1` | Writes which memory the graphics part uses. |
| `RPCSX_TRACE_HID=1` | Writes every request to the controllers. |
| `RPCSX_DUMP_SHADERS` | Saves the console's shaders. |
| `RPCSX_SHOW_ALL_FRAMES=1` | Also shows the frames that arrive without the menu, which are normally dropped. |

The graphics part also reports commands that block it for more than two seconds
and the draws it skips.
