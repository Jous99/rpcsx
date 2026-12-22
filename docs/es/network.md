# Red por cable

[English](../en/network.md) | **Español**

La consola emulada ve un cable de red conectado siempre que el PC tenga conexión
IPv4, aunque el PC use Wi-Fi. En el PC no hay que configurar nada.

## Cómo probarla

1. En la consola, abre **Ajustes > Red > Configurar conexión a Internet**.
2. Elige **Utilizar un cable de red LAN** y después **Fácil**.
3. En el servidor proxy, elige **No usar**.
4. Al terminar, pulsa **Probar conexión a Internet**.

«Obtener dirección IP» y «Conexión a Internet» deben salir como **Realizado**.
En **Ver estado de conexión** verás la IP, la máscara, el gateway y el DNS.

## Qué funciona

| Parte | Estado |
|---|---|
| Cable, IP, máscara, gateway y DNS | ✅ |
| Asistente de red y prueba de conexión | ✅ |
| Conexiones TCP y UDP por IPv4 | ✅ TCP comprobado con el servidor interno del emulador; UDP, con el DNS de la red |
| Conexión a un servidor de fuera del emulador | 🚧 Sin probar |
| PSN | ❌ Bloqueada a propósito: el inicio de sesión falla |
| Tipo de NAT | ❌ Puede quedarse en «Comprobando…» |
| IPv6 y sockets sin procesar (raw) | ❌ Solo hay respuestas de relleno |
| Linux | 🚧 El código está, sin compilar ni probar |

## Cómo funciona

- **La consola usa la red del PC.** Cada conexión de la consola es una conexión
  del PC, con su misma IP. Si un programa del PC ya usa un puerto, la consola no
  puede usarlo.
- **La IP la da el emulador.** La consola la pide por DHCP, como a un router, y
  el emulador le contesta con los datos del PC.
- **La dirección MAC es inventada** (`02:00:00:00:00:01`), para no mostrar la de
  tu PC.

## Por qué se bloquea a Sony

Una consola emulada no debe conectarse a PSN: no es una consola real y podría
poner en riesgo una cuenta. Por eso no se encuentran los nombres que terminan en:

- `playstation.net`
- `playstation.com`
- `sonyentertainmentnetwork.com`

Se bloquean los nombres, no las direcciones IP: un programa que ya tuviera la IP
de un servidor podría conectarse. El DNS por TCP se rechaza para que no se salte
el bloqueo.

**La prueba de conexión no sale a internet.** La consola la hace descargando de
Sony la lista de actualizaciones. El emulador contesta él mismo, con una lista
vacía. Por eso la prueba indica que la red de la consola funciona, no que el PC
tenga internet.

## Si algo falla

- **Pide que conectes un cable:** comprueba que el PC tiene conexión. Para
  forzarlo, pon `$env:RPCSX_NET_LINK = "up"` antes de abrir el emulador.
- **Para simular que quitas el cable,** usa `$env:RPCSX_NET_LINK = "down"`.
- **Para ver qué pide la consola,** busca `dns:`, `web:` e `inet_connect` en los
  archivos `log-<número>.txt`. Esos registros contienen direcciones de tu red:
  repásalos antes de compartirlos.

## En el código

| Archivo | Qué contiene |
|---|---|
| `rpcsx/inet-socket.cpp` | Conexiones de la consola y servidor interno |
| `rpcsx/inet-packets.hpp` | Respuestas de DHCP y DNS y nombres bloqueados |
| `rpcsx/host/include/rpcsx/host/Network.hpp` | Datos de la conexión del PC |
| `kernel/orbis/include/orbis/netroute.hpp` | Ruta por defecto |
| `rpcsx/tests/inet-packets-test.cpp` | Prueba de los paquetes; el comando está en su primera línea |
