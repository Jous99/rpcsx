# Depuración

[English](../en/debugging.md) | **Español**

Depurar es averiguar por qué algo falla. Lo primero es mirar los registros.

## Registros

Se escriben en la carpeta desde la que abres el emulador, y **cada arranque borra
los anteriores**: copia los que quieras guardar.

| Archivo | Contenido |
|---|---|
| `log-<número>.txt` | Un proceso de la consola |
| `log-gpu.txt` | La parte gráfica |
| `tty.txt` | Lo que la consola escribe por su cuenta |

Números habituales: 20001 es SysCore, 40001 el compositor de imagen, 50001
ShellCore y 60001 el menú (ShellUI).

## Variables

| Variable | Qué hace |
|---|---|
| `RPCSX_LOG_LEVEL` | Nivel de detalle: `fatal`, `error`, `todo`, `success`, `warning` (por defecto), `notice` o `trace`. Cuanto más detalle, más lento va. |
| `RPCSX_DUMP_THREADS=<segundos>` | Escribe cada tantos segundos en qué está cada hilo. Sirve cuando algo se queda parado. |
| `RPCSX_TRACE_PM4=1` | Escribe cada orden que recibe la parte gráfica. |
| `RPCSX_DEBUG_GPU_RANGES=1` | Escribe a qué memoria accede la parte gráfica. |
| `RPCSX_TRACE_HID=1` | Escribe cada petición a los mandos. |
| `RPCSX_DUMP_SHADERS` | Guarda los shaders de la consola. |
| `RPCSX_SHOW_ALL_FRAMES=1` | Muestra también las imágenes que llegan sin el menú, que normalmente se descartan. |

La parte gráfica avisa además de las órdenes que la bloquean más de dos segundos
y de los dibujos que se salta.
