# Cambios y problemas conocidos

[English](../en/changes.md) | **Español**

## Cambios respecto al RPCSX original

**Red**
- Las conexiones IPv4 de la consola usan las del PC; hay cable de red con avisos
  de conexión, ruta por defecto y `netabort` en sockets y kqueues.
- El emulador contesta al DHCP y a la prueba de conexión, y los nombres de los
  servidores de Sony no se encuentran. Ver [red por cable](network.md).

**Arranque**
- Los `sysctl` `machdep.aeolia.alert.thermal*` indican que no hay aviso de
  temperatura.
- Nuevo dispositivo `/dev/icc_fan`, con el ventilador en buen estado: sin él,
  ShellCore mostraba el aviso de temperatura y apagaba la consola.
- `/dev/uvd` contesta a la comprobación de versión de SceVdecProxy.

**Mandos y teclado**
- Al arrancar se envía por `/dev/mbus` el aviso de mando conectado. Sin él, el
  menú nunca abría un mando.
- El teclado y todos los mandos se combinan en uno solo.
- Se asignaron los botones PS y Share.

**Kernel**
- La operación IPMI 0x464 devuelve el tipo de proceso del cliente. Sin ella no se
  podía crear el usuario (CE-32901-5).
- Corregido un fallo al crear hilos que cerraba SceShellCore.
- `RPCSX_LOG_LEVEL` permite elegir cuánto se registra.

**Gráficos**
- `MemoryTableWithPayload` ya no devuelve huecos como si fueran zonas de memoria,
  lo que cerraba el emulador al azar.
- El registro de búferes de pantalla pasa por la cola de órdenes de la GPU.
- Se evalúa `s_buffer_load_dword*` al buscar los recursos de un shader.
- Se saltan los dibujos vacíos o que usan memoria no accesible, y se descartan
  las órdenes de procesos ya cerrados.
- La caché tiene su propio planificador de Vulkan, y los envíos van en serie.

**Windows**
- Capa `rpcsx/host` para aislar el código de cada sistema. Ver
  [arquitectura](architecture.md).
- El código de la consola se ejecuta en Windows, con cada proceso de la consola en
  un proceso propio.

**Compilación**
- Compila con GCC 15.

## Problemas conocidos

- Algunos textos salen cortados o no aparecen.
- La música del menú está desactivada porque podía dejarlo parado.
- Algunas peticiones a `/dev/hid` y `/dev/mbus` son de relleno: el mando funciona,
  pero sin su sonido ni sus datos adicionales.
- SceVencProxy puede fallar al iniciarse; si un servicio permanente se cierra,
  SceSysCore apaga el sistema.
- `/dev/devctl` no se puede leer y ShellCore lo consulta sin parar.
- En Linux se ha visto un SIGBUS intermitente en ShellCore y ShellUI.
- Con gráficos por software (llvmpipe o WSL2), preparar los shaders puede superar
  el límite de dos segundos de la consola y reiniciar el menú.
