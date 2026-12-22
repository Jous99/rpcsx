# Servicios de PSN que usa el sistema

[English](../en/psn-services.md) | **Español**

Lista de los servidores y rutas que el software del sistema de PS4 tiene
escritos, para que RPCSX y [rpsxn](https://git.joustech.space/rpcsx/rpsxn)
puedan responder en su lugar. Se ha sacado leyendo los programas en local. **No
se ha hecho ninguna petición a Sony**, y sus servidores siguen
[bloqueados](network.md).

- **Visto:** está escrito en el programa, o lo hace su código.
- **Deducido:** es la explicación más probable, sin comprobar.

`%s` y `{0}` son huecos que rellena la consola. En los nombres de servidor suele
ser el entorno: `np` es el normal y `e1-np` uno de pruebas (deducido).

## Lo más importante

1. **Hoy la sesión no puede iniciarse, aunque hubiera servidor.** El emulador
   guarda los ajustes numéricos de la consola, pero no los de texto: los acepta y
   después los devuelve vacíos. Ahí van datos de la cuenta y el entorno de red.
2. **Hay un directorio de servicios.** La consola pregunta a `asm` la dirección
   de cada servicio. Si responde rpsxn, puede indicar sus propias direcciones
   (deducido).
3. **rpsxn ya cubre mucho de lo que piden los juegos, pero no lo que pide el
   menú.** Tiene su propio protocolo; el menú habla HTTPS con Sony.

## Lista por función

### Inicio de sesión

Lo hace `SceShellCore`, el programa principal del sistema.

| Servidor | Rutas | Formato visto |
|---|---|---|
| `auth.api.%s.ac.playstation.net` | `/2.0/ssocookie`, `/2.0/oauth/authorize`, `/2.0/oauth/token`, `/2.0/device/codes`, `/2.0/device/usercodes/` | Formulario; responde JSON |
| `accounts.%s%sapi.playstation.com` | `/api/authn/v3/sso`, `/api/authn/v3/sso/ticket/consoleSignin`, `…/consoleReSignin`, `/api/authz/v3/oauth/authorize`, `/api/authz/v3/oauth/token` | Formulario; responde JSON |
| `ps4.%s.playstation.net` | `/api/…`, usado por `libSceNpWebApi2` | — |

La correspondencia entre servidor y ruta es deducida: aparecen juntos en el mismo
código, pero no se ha visto una petición completa.

- **Campos de las respuestas (visto):** `npsso`, `ticket_uuid`, `access_token`,
  `token_type`, `expires_in`, `scope`, `id_token`, `refresh_token`,
  `refresh_token_expires_in` y, si falla, `error`, `error_code` y
  `error_description`.
- **Cabeceras (visto):** `X-NP-CONSOLE-TOKEN` y `X-Psn-Console-Token`, con las que
  la consola se identifica, y `X-NP-GRANT-CODE` en la respuesta.
- **Orden (deducido):** usuario y contraseña → `npsso` → código → `access_token`
  y `refresh_token`.

**rpsxn:** tiene cuentas, contraseña y `/2.0/oauth/token`, pensado para los
servidores de los juegos. **Falta** todo el inicio de sesión de la consola.

### Cuenta y perfil

| Ruta | Quién la usa |
|---|---|
| `/v1/users/me/account/id` | ShellCore y menú |
| `/v1/users/me/profile2`, `/v1/users/profiles2` | Menú |
| `/v2/users/me/attributes` | ShellCore y menú |
| `/v2/accounts/map/accountId2onlineId`, `…/onlineId2accountId` | ShellCore |
| `/v3/users/me/controls/parentalControls`, `/v3/users/me/communication/restriction/status` | ShellCore |

**Campos vistos:** `accountId`, `onlineId`, `region`, `language`, `dateOfBirth`,
`subaccount` y `parentalControl`.

**rpsxn:** cubre los dos `accounts/map` y tiene identificador, nombre y avatar.
**Faltan** el perfil, los atributos y el control parental por HTTP.

### Amigos y presencia

| Ruta | Quién la usa |
|---|---|
| `asm.%s.community.playstation.net/asm/v1/apps/me/baseUrls/userProfile` | Varias aplicaciones del sistema, para saber dónde está el servicio de perfiles |
| `/np/resource/friendlist/friendlist-status.xml` | ShellCore |
| `/v1/internal/users/me/blocks` | Grupo de chat (NPXS21002) |
| `/v1/internal/users/me/basicPresence/gameTitleInfo` | ShellCore |
| `https://alb001-pushcl.%s.communication.playstation.net/` + `/np/pushNotification` | ShellCore: canal siempre abierto para avisos |

La ruta exacta de la lista de amigos no se ha encontrado: puede formarse con la
dirección que da `asm` (deducido).

**rpsxn:** tiene amigos, solicitudes, bloqueos, conectados y avisos, pero en su
protocolo. **Faltan** `asm`, las rutas HTTP y el canal de avisos.

### Trofeos

| Ruta | Quién la usa |
|---|---|
| `/trophy/sec/sync_trophies`, `/trophy/sec/get_modified_title_privacy` | ShellCore |
| `/np/resource/trophy/trophy-status.xml`, `/np/resource/trophy-core/trophy-core.xml` | ShellCore |

El formato de `sync_trophies` no se ha visto.

**rpsxn:** guarda y sincroniza trofeos en su protocolo. **Falta** traducir estas
rutas.

### Partidas, invitaciones y mensajes

| Rutas | Quién las usa |
|---|---|
| `/v1/users/me/invitations`, `/v1/crossGen/sessionInvitation/users/me/invitations` | Menú |
| `/v1/partySessions`, `/v2/partySessions`, `/v1/gameSessions`, `/v1/playerSessions` | Grupo de chat y `libSceNpSessionSignaling` |
| `/v1/groups/…`, `/v1/members/me/groups/…`, `/v1/threads/…` | ShellCore (mensajes) |
| `stun.playstation.net` | Bibliotecas de partidas |
| `/user_storage/sec/…` | ShellCore (datos de juego en la nube) |

**rpsxn:** tiene salas, STUN, `/v1/sessions`, invitaciones, datos de juego (TUS y
TSS) y marcadores. **Faltan** los grupos de chat, `gameSessions` y los mensajes.

### Actualizaciones y ajustes remotos

| Servidor | Para qué |
|---|---|
| `f%s01.ps4.update.playstation.net` | Lista de actualizaciones. RPCSX ya responde con una vacía. |
| `ps4-system.sec.%s.dl.playstation.net` | Ajustes del sistema: zona horaria, mandos, grupo de chat |
| `fswitch.dl.playstation.net` | Funciones que se activan a distancia |
| `ena.net.playstation.net`, `get.net.playstation.net`, `post.net.playstation.net` | Red; uso exacto sin ver |

En los registros de arranque, la consola pide `fswitch`, `ps4-system` y la lista
de actualizaciones. El menú arranca aunque los dos primeros no respondan.
**Pueden seguir bloqueados.**

### Tienda y licencias

`commerce.api.%s.km.playstation.net`, `catalog.api.%s.km.playstation.net`,
`store.playstation.com`, `/v2/users/me/entitlements`, `/v2/users/me/premium` y
`/v2/activate/accounts/ps4`, entre otras.

**rpsxn:** tiene catálogo y contenidos por usuario para juegos. La tienda y la
activación de licencias quedan **fuera de esta lista de trabajo**.

## Qué comprueba el sistema para dar la sesión por iniciada

ShellCore guarda un estado por usuario. Los números y las condiciones se han
visto en su código; la relación de los números 1 y 2 con su nombre es deducida.

| Estado | Nombre |
|---|---|
| 0 | Sin cuenta |
| 1 y 2 | Sesión cerrada |
| 3, 4 y 5 | Sesión iniciada, usuario en primer plano |
| 6, 7 y 8 | Sesión iniciada, usuario en segundo plano |

De los tres de cada grupo, el último es "sin validar": la consola todavía no lo
ha confirmado con el servidor.

Al cargar un usuario, ShellCore elige el estado **sin usar la red**:

1. Sin identificador de cuenta → **0**.
2. El archivo de sesión del usuario falta, está dañado o no contiene una sesión →
   **1**. Lleva una firma que impide escribirlo a mano.
3. El entorno guardado no es el actual → **1**.
4. Faltan datos de la cuenta (varios textos y números) → **2**.
5. Todo correcto → **8**, que pasa a **5** cuando el usuario entra.

Así que una consola con la cuenta ya guardada empieza con la sesión iniciada, y
la comprobación con el servidor viene después. No se ha visto si el menú trata el
estado 5 igual que el 3.

## Lo mínimo para el primer inicio de sesión

| Paso | Dónde | Estado |
|---|---|---|
| 1. Guardar y devolver los ajustes de texto, con el entorno `np` por defecto | RPCSX | Falta. No necesita servidor. |
| 2. Abrir los datos cifrados que ShellCore usa al iniciar sesión | RPCSX | Falta. Otra parte de ShellCore que usa la misma función falla hoy con `0x800f0f36`. |
| 3. Dar una identidad de consola inventada | RPCSX | Sin comprobar qué ocurre hoy |
| 4. Enviar `auth.api` y `accounts` a rpsxn, y que la consola acepte su certificado | RPCSX | Falta. La lista de certificados está en un archivo del firmware, `CA_LIST.cer`; se cambiaría en la copia (deducido). |
| 5. Responder a contraseña, código y token | rpsxn | Falta |
| 6. Responder a la cuenta y al perfil | rpsxn | Falta |

Con los pasos 1 a 6, lo esperable es que ShellCore cree él mismo su archivo de
sesión, firmado, y la conserve entre arranques (deducido).

**Después**, por este orden: `asm`, perfil y amigos; el canal de avisos; los
trofeos.

La cuenta sería siempre de rpsxn. Las contraseñas y las cuentas de la PSN real no
se usan en ningún paso.

## Lo que esta lista no cubre

- Solo recoge lo escrito en los programas del sistema: los juegos pueden pedir
  más, y algunas rutas se forman al vuelo.
- No incluye claves, identificadores de cliente ni certificados privados, a
  propósito.
- Es de una sola versión del firmware.
