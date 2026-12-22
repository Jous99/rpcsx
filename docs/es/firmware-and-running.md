# Firmware y arranque

[English](../en/firmware-and-running.md) | **Español**

## Preparar el firmware

El firmware es el software del sistema de la consola. RPCSX no lo incluye:
necesitas un volcado descifrado de **tu propia** PS4, en una carpeta así:

```
ps4fw/
├── mini-syscore.elf
├── SceSysAvControl.elf
├── system/
│   ├── common/lib/        # bibliotecas .sprx
│   ├── common/font/       # fuentes del sistema
│   ├── priv/lib/
│   ├── sys/               # SceSysCore, GnmCompositor, orbis_audiod…
│   └── vsh/               # SceShellCore y aplicaciones del sistema
├── system_ex/
└── system_data/
```

**Trabaja siempre con una copia.** El emulador escribe en esa carpeta mientras
funciona: guarda ahí los usuarios y los ajustes.

**Al copiarla en Windows,** no copies `mnt`: dentro hay enlaces a otras
carpetas y la copia puede llenar el disco.

```powershell
robocopy D:\firmware D:\firmware-copia /E /XJ /XD mnt
```

**Fuentes.** Si falta `system/common/font`, el menú se cierra al arrancar. Copia
esa carpeta de tu consola. Con otras fuentes renombradas también arranca, pero
los textos pueden salir descolocados.

## Arrancar

En Windows:

```powershell
build-windows\bin\rpcsx.exe --fw D:\ruta\al\firmware
```

En Linux:

```bash
cd build/bin
./rpcsx --fw /ruta/al/firmware
```

Sin indicar ningún programa, arranca `mini-syscore.elf` y el resto del sistema
detrás. En portátiles Linux con dos tarjetas gráficas, elige la dedicada:

```bash
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/nvidia_icd.json ./rpcsx --fw /ruta/al/firmware
```

## Controles

Los mandos (DualShock 4, Xbox…) se detectan solos, también si los conectas con
el emulador abierto. El teclado funciona a la vez, mientras la ventana de RPCSX
esté delante.

| Teclado | PS4 | Teclado | PS4 |
|---|---|---|---|
| `Esc` | Botón PS | `Intro` | Options |
| `X` | ✕ Cruz | `C` | ◯ Círculo |
| `Z` | ▢ Cuadrado | `V` | △ Triángulo |
| Flechas | Cruceta | `W` `A` `S` `D` | Joystick izquierdo |
| `K` `;` `O` `L` | Joystick derecho | `F` / `'` | L3 / R3 |
| `Q` / `E` | L1 / L2 | `I` / `P` | R1 / R2 |

Las teclas se toman por su posición en un teclado estadounidense: en uno español,
`;` es la `Ñ` y `'` es la `´`. En un mando, el botón central es el botón PS y
Back/Share es la pulsación del panel táctil.

## Opciones

| Opción | Qué hace |
|---|---|
| `--fw <carpeta>` | Carpeta del firmware |
| `-m`, `--mount <carpeta real> <carpeta de la consola>` | Añade otra carpeta a la consola |
| `-o`, `--override <módulo> <ruta de la consola>` | Sustituye un módulo del sistema |
| `--gpu <número>` | Tarjeta gráfica que se usa |
| `--system --safemode` | Arranca en modo seguro; indica también `/mini-syscore.elf` |
| `--trace` | Registra todas las llamadas al sistema |
| `--disable-cache` | Desactiva la caché de recursos gráficos |
| `--validate` | Activa las capas de validación de Vulkan |

También hay ajustes que se indican con variables de entorno:

| Variable | Qué hace |
|---|---|
| `RPCSX_NET_LINK` | `up` conecta el cable de red de la consola y `down` lo desconecta. Ver [red por cable](network.md). |
| `RPCSX_LOG_LEVEL` | Cuánto se escribe en los registros. Ver [depuración](debugging.md). |
| `RPCSX_MBUS_PAD` | Aviso de mando conectado que se envía al arrancar, como `system:subsystem[:deviceId]` (por defecto `0:0:1000`), u `off` para no enviarlo. |
| `RPCSX_SHELL_MUSIC` | `1` activa la música del menú, que todavía puede dejarlo parado. |
| `VK_DRIVER_FILES` | Variable de Vulkan para elegir el controlador gráfico. |

En PowerShell se ponen antes de abrir el emulador, y duran hasta cerrar esa
ventana:

```powershell
$env:RPCSX_NET_LINK = "down"
```

## Abrir un programa suelto

Heredado de las guías de RPCSX y sin probar en este fork:

```bash
./rpcsx --mount <firmware>/system /system --mount <carpeta del programa> /app0 /app0/programa.elf
```
