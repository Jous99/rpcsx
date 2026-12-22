# RPCSX: software del sistema de PS4 y PS5

[English](README.md) | **Español**

Fork experimental de [RPCSX](https://github.com/RPCSX/rpcsx) centrado en
arrancar el **software del sistema de PS4**: desde `mini-syscore.elf` hasta el
menú de la consola. Es el paso previo a emular el de PS5, que comparte con él
gran parte del kernel y de los programas del sistema.

El objetivo es un emulador **multiplataforma**, para Linux y para Windows sin
WSL.

> [!WARNING]
> Es software de investigación en pleno desarrollo. No ejecuta juegos y puede
> cerrarse o quedarse parado.

## Documentación

Todo lo detallado está en la carpeta [docs](docs/es/README.md):

| Guía | Qué explica |
|---|---|
| [Compilar](docs/es/building.md) | Requisitos, descarga del código y compilación en Windows y Linux |
| [Firmware y arranque](docs/es/firmware-and-running.md) | Preparar el firmware, arrancar, controles y opciones |
| [Red por cable](docs/es/network.md) | Qué funciona, qué no y cómo probarlo |
| [Servicios de PSN](docs/es/psn-services.md) | Qué pide el sistema a Sony y qué tendría que responder rpsxn |
| [Depuración](docs/es/debugging.md) | Registros y variables para buscar fallos |
| [Arquitectura](docs/es/architecture.md) | Cómo está hecho por dentro y cómo se adaptó a Windows |
| [Cambios y problemas conocidos](docs/es/changes.md) | Diferencias con el RPCSX original y fallos abiertos |

## Inicio rápido en Windows

Con el código ya [descargado y compilado](docs/es/building.md) y el
[firmware preparado](docs/es/firmware-and-running.md):

```powershell
build-windows\bin\rpcsx.exe --fw D:\ruta\al\firmware
```

## Estado

| Parte | Estado |
|---|---|
| Arranque hasta el menú | ✅ En Windows y Linux; algún arranque puede fallar |
| Imagen | ✅ Con Vulkan en una tarjeta gráfica real; hay textos que salen cortados |
| Sonido | ⚠️ Funciona, sin la música del menú |
| Teclado y mandos | ✅ |
| Red por cable | ✅ Pasa la prueba de conexión de la consola; probada solo en Windows. [Detalles](docs/es/network.md) |
| PSN | ❌ Los servidores de Sony están bloqueados a propósito |
| Juegos | ❌ Fuera del alcance por ahora |
| Software del sistema de PS5 | 🚧 A la espera de un volcado de una PS5 propia |

## Aviso legal

Este proyecto no contiene firmware, claves ni otro material de Sony con
derechos de autor. Debes aportar el volcado del software del sistema de una
consola tuya. No lo uses para piratería. PlayStation, PS4, PS5 y DUALSHOCK son
marcas de Sony Interactive Entertainment Inc.; este proyecto no está afiliado a
Sony ni cuenta con su respaldo.

## Licencia y créditos

Se distribuye con la [GNU General Public License v2.0](LICENSE), como el RPCSX
original.

Se apoya en el trabajo del equipo y los colaboradores de
[RPCSX](https://github.com/RPCSX/rpcsx) y del proyecto
[RPCS3](https://github.com/RPCS3/rpcs3), cuyo código incluye RPCSX.
