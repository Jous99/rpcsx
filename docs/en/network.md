# Wired network

**English** | [Español](../es/network.md)

The emulated console sees a network cable plugged in whenever the PC has an IPv4
connection, even if the PC uses Wi-Fi. There is nothing to configure on the PC.

## How to try it

1. On the console, open **Settings > Network > Set Up Internet Connection**.
2. Choose **Use a LAN Cable** and then **Easy**.
3. For the proxy server, choose **Do Not Use**.
4. When it finishes, press **Test Internet Connection**.

"Obtain IP Address" and "Internet Connection" must show as **Successful**.
**View Connection Status** shows the IP address, netmask, gateway and DNS.

## What works

| Part | Status |
|---|---|
| Cable, IP address, netmask, gateway and DNS | ✅ |
| Network setup and connection test | ✅ |
| IPv4 TCP and UDP connections | ✅ TCP checked with the emulator's internal server; UDP, with the network's DNS |
| Connecting to a server outside the emulator | 🚧 Not tested |
| PSN | ❌ Blocked on purpose: signing in fails |
| NAT type | ❌ Can stay on "Checking…" |
| IPv6 and raw sockets | ❌ Placeholder answers only |
| Linux | 🚧 The code is there, neither built nor tested |

## How it works

- **The console uses the PC's network.** Each connection of the console is a
  connection of the PC, with the same IP address. If a program on the PC already
  uses a port, the console cannot use it.
- **The emulator assigns the IP address.** The console asks for it over DHCP, as
  it would ask a router, and the emulator answers with the PC's details.
- **The MAC address is invented** (`02:00:00:00:00:01`), so that your PC's is not
  shown.

## Why Sony is blocked

An emulated console should not connect to PSN: it is not a real console, and it
could put an account at risk. So names that end in these are not found:

- `playstation.net`
- `playstation.com`
- `sonyentertainmentnetwork.com`

Names are blocked, not IP addresses: a program that already had a server's IP
address could connect to it. DNS over TCP is refused so that it does not go
around the block.

**The connection test does not reach the internet.** The console does it by
downloading the list of updates from Sony. The emulator answers itself, with an
empty list. So the test says that the console's network works, not that the PC
has internet.

## If something fails

- **It asks you to connect a cable:** check that the PC has a connection. To
  force it, set `$env:RPCSX_NET_LINK = "up"` before opening the emulator.
- **To act as if you unplugged the cable,** use `$env:RPCSX_NET_LINK = "down"`.
- **To see what the console asks for,** search for `dns:`, `web:` and
  `inet_connect` in the `log-<number>.txt` files. Those logs contain addresses
  of your network: check them before you share them.

## In the code

| File | What it contains |
|---|---|
| `rpcsx/inet-socket.cpp` | The console's connections and the internal server |
| `rpcsx/inet-packets.hpp` | DHCP and DNS answers and blocked names |
| `rpcsx/host/include/rpcsx/host/Network.hpp` | Details of the PC's connection |
| `kernel/orbis/include/orbis/netroute.hpp` | Default route |
| `rpcsx/tests/inet-packets-test.cpp` | Packet test; the command is on its first line |
