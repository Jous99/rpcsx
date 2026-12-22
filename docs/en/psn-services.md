# PSN services used by the system

**English** | [Español](../es/psn-services.md)

List of the servers and paths written in the PS4 system software, so that RPCSX
and [rpsxn](https://git.joustech.space/rpcsx/rpsxn) can answer in their place. It
comes from reading the programs locally. **No request was made to Sony**, and its
servers are still [blocked](network.md).

- **Seen:** it is written in the program, or its code does it.
- **Deduced:** the most likely explanation, not checked.

`%s` and `{0}` are gaps that the console fills in. In server names it is usually
the environment: `np` is the normal one and `e1-np` a test one (deduced).

## Main points

1. **Signing in cannot work today, even with a server.** The emulator keeps the
   console's number settings but not the text ones: it accepts them and later
   returns them empty. Account details and the network environment are there.
2. **There is a directory of services.** The console asks `asm` for the address
   of each service. If rpsxn answers, it can give its own addresses (deduced).
3. **rpsxn already covers much of what games ask for, but not what the menu asks
   for.** It has its own protocol; the menu speaks HTTPS with Sony.

## List by function

### Signing in

Done by `SceShellCore`, the main system program.

| Server | Paths | Format seen |
|---|---|---|
| `auth.api.%s.ac.playstation.net` | `/2.0/ssocookie`, `/2.0/oauth/authorize`, `/2.0/oauth/token`, `/2.0/device/codes`, `/2.0/device/usercodes/` | Form; answers JSON |
| `accounts.%s%sapi.playstation.com` | `/api/authn/v3/sso`, `/api/authn/v3/sso/ticket/consoleSignin`, `…/consoleReSignin`, `/api/authz/v3/oauth/authorize`, `/api/authz/v3/oauth/token` | Form; answers JSON |
| `ps4.%s.playstation.net` | `/api/…`, used by `libSceNpWebApi2` | — |

Which path belongs to which server is deduced: they appear together in the same
code, but no complete request has been seen.

- **Answer fields (seen):** `npsso`, `ticket_uuid`, `access_token`, `token_type`,
  `expires_in`, `scope`, `id_token`, `refresh_token`,
  `refresh_token_expires_in` and, on failure, `error`, `error_code` and
  `error_description`.
- **Headers (seen):** `X-NP-CONSOLE-TOKEN` and `X-Psn-Console-Token`, which
  identify the console, and `X-NP-GRANT-CODE` in the answer.
- **Order (deduced):** user and password → `npsso` → code → `access_token` and
  `refresh_token`.

**rpsxn:** has accounts, passwords and `/2.0/oauth/token`, meant for game
servers. The whole console sign-in is **missing**.

### Account and profile

| Path | Used by |
|---|---|
| `/v1/users/me/account/id` | ShellCore and menu |
| `/v1/users/me/profile2`, `/v1/users/profiles2` | Menu |
| `/v2/users/me/attributes` | ShellCore and menu |
| `/v2/accounts/map/accountId2onlineId`, `…/onlineId2accountId` | ShellCore |
| `/v3/users/me/controls/parentalControls`, `/v3/users/me/communication/restriction/status` | ShellCore |

**Fields seen:** `accountId`, `onlineId`, `region`, `language`, `dateOfBirth`,
`subaccount` and `parentalControl`.

**rpsxn:** covers both `accounts/map` paths and has an ID, name and avatar.
Profile, attributes and parental controls over HTTP are **missing**.

### Friends and presence

| Path | Used by |
|---|---|
| `asm.%s.community.playstation.net/asm/v1/apps/me/baseUrls/userProfile` | Several system applications, to find the profile service |
| `/np/resource/friendlist/friendlist-status.xml` | ShellCore |
| `/v1/internal/users/me/blocks` | Party (NPXS21002) |
| `/v1/internal/users/me/basicPresence/gameTitleInfo` | ShellCore |
| `https://alb001-pushcl.%s.communication.playstation.net/` + `/np/pushNotification` | ShellCore: always-open channel for notifications |

The exact path of the friends list was not found: it may be built from the
address that `asm` gives (deduced).

**rpsxn:** has friends, requests, blocks, online status and notifications, but in
its own protocol. `asm`, the HTTP paths and the notification channel are
**missing**.

### Trophies

| Path | Used by |
|---|---|
| `/trophy/sec/sync_trophies`, `/trophy/sec/get_modified_title_privacy` | ShellCore |
| `/np/resource/trophy/trophy-status.xml`, `/np/resource/trophy-core/trophy-core.xml` | ShellCore |

The format of `sync_trophies` was not seen.

**rpsxn:** stores and syncs trophies in its own protocol. Translating these paths
is **missing**.

### Matches, invitations and messages

| Paths | Used by |
|---|---|
| `/v1/users/me/invitations`, `/v1/crossGen/sessionInvitation/users/me/invitations` | Menu |
| `/v1/partySessions`, `/v2/partySessions`, `/v1/gameSessions`, `/v1/playerSessions` | Party and `libSceNpSessionSignaling` |
| `/v1/groups/…`, `/v1/members/me/groups/…`, `/v1/threads/…` | ShellCore (messages) |
| `stun.playstation.net` | Match libraries |
| `/user_storage/sec/…` | ShellCore (game data in the cloud) |

**rpsxn:** has rooms, STUN, `/v1/sessions`, invitations, game data (TUS and TSS)
and scoreboards. Parties, `gameSessions` and messages are **missing**.

### Updates and remote settings

| Server | Purpose |
|---|---|
| `f%s01.ps4.update.playstation.net` | List of updates. RPCSX already answers with an empty one. |
| `ps4-system.sec.%s.dl.playstation.net` | System settings: time zone, controllers, party |
| `fswitch.dl.playstation.net` | Features turned on remotely |
| `ena.net.playstation.net`, `get.net.playstation.net`, `post.net.playstation.net` | Network; exact use not seen |

In the boot logs, the console asks for `fswitch`, `ps4-system` and the list of
updates. The menu starts even if the first two do not answer. **They can stay
blocked.**

### Store and licenses

`commerce.api.%s.km.playstation.net`, `catalog.api.%s.km.playstation.net`,
`store.playstation.com`, `/v2/users/me/entitlements`, `/v2/users/me/premium` and
`/v2/activate/accounts/ps4`, among others.

**rpsxn:** has a catalog and per-user content for games. The store and license
activation are **outside this list of work**.

## What the system checks to consider the user signed in

ShellCore keeps a state for each user. The numbers and conditions were seen in
its code; matching numbers 1 and 2 to their names is deduced.

| State | Name |
|---|---|
| 0 | No account |
| 1 and 2 | Signed out |
| 3, 4 and 5 | Signed in, user in the foreground |
| 6, 7 and 8 | Signed in, user in the background |

In each group of three, the last one is "not validated": the console has not
confirmed it with the server yet.

When it loads a user, ShellCore picks the state **without using the network**:

1. No account ID → **0**.
2. The user's session file is missing, damaged or holds no session → **1**. It is
   signed, so it cannot be written by hand.
3. The saved environment is not the current one → **1**.
4. Account details are missing (several texts and numbers) → **2**.
5. Everything is right → **8**, which becomes **5** when the user logs in.

So a console with a saved account starts signed in, and the check with the server
comes later. Whether the menu treats state 5 like state 3 was not seen.

## The minimum for a first sign-in

| Step | Where | Status |
|---|---|---|
| 1. Keep and return text settings, with `np` as the default environment | RPCSX | Missing. Needs no server. |
| 2. Open the encrypted data ShellCore uses when signing in | RPCSX | Missing. Another part of ShellCore that uses the same function fails today with `0x800f0f36`. |
| 3. Give an invented console identity | RPCSX | What happens today was not checked |
| 4. Send `auth.api` and `accounts` to rpsxn, and have the console accept its certificate | RPCSX | Missing. The certificate list is a firmware file, `CA_LIST.cer`; it would be changed in the copy (deduced). |
| 5. Answer password, code and token | rpsxn | Missing |
| 6. Answer account and profile | rpsxn | Missing |

With steps 1 to 6, ShellCore should create its own signed session file and keep
the session between starts (deduced).

**Afterwards**, in this order: `asm`, profile and friends; the notification
channel; trophies.

The account would always be an rpsxn one. Real PSN passwords and accounts are not
used in any step.

## What this list does not cover

- It only holds what is written in the system programs: games can ask for more,
  and some paths are built on the fly.
- It leaves out keys, client identifiers and private certificates on purpose.
- It comes from a single firmware version.
