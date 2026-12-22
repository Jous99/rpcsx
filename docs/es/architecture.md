# Arquitectura

[English](../en/architecture.md) | **Español**

## Idea general

RPCSX ejecuta el código x86-64 de la PS4 directamente en el procesador del PC.
Lo que imita es lo que hay alrededor: el kernel de la consola (Orbis, basado en
FreeBSD) y la tarjeta gráfica AMD GCN, que se traduce a Vulkan. Las bibliotecas y
los programas del sistema son los del firmware.

Sin indicar un programa, arranca la cadena real del sistema:

```
mini-syscore.elf ─► SceSysCore ─► SceShellCore ─► ShellUI (NPXS20001)
                        │
                        ├─► GnmCompositor, orbis_audiod, SceSysAvControl
                        └─► servicios del sistema (NPXS21000 … NPXS21020)
```

## La capa del sistema anfitrión

El «anfitrión» es el PC. Casi todo el emulador es igual en Windows y en Linux: el
kernel (`kernel/orbis`), la parte gráfica (`rpcsx/gpu`), el cargador de programas
y los dispositivos. Lo que cambia está en `rpcsx/host`:

```
rpcsx/host/
├── include/rpcsx/host/   # interfaz común; elige la versión de cada sistema
│   ├── Context.hpp       # registros del procesador de un hilo de la consola
│   ├── File.hpp          # archivos
│   ├── Memory.hpp        # memoria en direcciones fijas
│   ├── Network.hpp       # conexión IPv4 del PC
│   ├── Socket.hpp        # sockets locales (AF_UNIX) e IPv4
│   ├── Thread.hpp        # hilos y procesos
│   ├── linux/
│   └── windows/
├── linux/                # código fuente de Linux
└── windows/              # código fuente de Windows
```

Fuera de `rpcsx/host` no se deben usar funciones propias de Windows o Linux para
lo que esa capa ya cubre: se llama a la interfaz común. La biblioteca `rx` sigue
la misma regla con `#ifdef`.

## Cómo se adaptó a Windows

| Mecanismo | Linux | Windows |
|---|---|---|
| Contexto de los hilos | `ucontext_t` | `CONTEXT` |
| Memoria del PC (`rx::mem`) | `mmap` / `mprotect` | `VirtualAlloc` / `VirtualProtect` |
| Esperar en una dirección (`rx::shared_atomic32`) | `futex` | `WaitOnAddress`; en la memoria compartida, consultas breves |
| Llamadas al sistema de la consola | Syscall User Dispatch (`prctl` y `SIGSYS`) | Al cargar un módulo, `syscall` se cambia por `ud2` y lo atiende el manejador de excepciones |
| Datos propios de cada hilo (`fs`) | `wrfsbase` | Las lecturas `fs:[…]` se reescriben al cargar el módulo |
| Fallos y señales | `sigaction`, `SIGSEGV`, `SIGUSR1` | Manejadores de excepciones, `SuspendThread` y `SetThreadContext` |
| Memoria de la consola en direcciones fijas | `memfd` de 1 TB con `MAP_FIXED` | Secciones sobre espacios reservados (`VirtualAlloc2`, `MapViewOfFile3`) |
| Memoria del kernel compartida | `MAP_SHARED` heredado con `fork` | Sección con nombre, en la misma dirección en cada proceso |
| Procesos de la consola | `fork()` | `rpcsx.exe --fork`: el proceso nuevo copia la memoria de su padre y sigue desde el mismo punto |
| Archivos | POSIX | API de archivos Win32 |
| Sockets locales | `AF_UNIX` | `AF_UNIX` de Winsock |
| Montajes (`nullfs`) | Enlaces simbólicos | Uniones de directorio (junctions) |
| Sonido | ALSA | WASAPI |
| Ventana y mandos | GLFW | GLFW |

Falta en Windows seguir la pila a través del código de la consola
(`RtlAddFunctionTable`).

## PS5

El kernel y los programas de PS5 son parientes cercanos de los de PS4, así que
buena parte del trabajo sirve para los dos. El código ya tiene algunas piezas
(el tipo de firmware `Ps5` y sus servicios IPMI), pero no se pueden probar sin un
**volcado del software del sistema de una PS5 propia**.
