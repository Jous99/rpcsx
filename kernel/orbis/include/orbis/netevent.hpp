#pragma once

#include <cstdint>

namespace orbis {
// Network event masks delivered to libSceNet event callbacks
// (sceNetEventCallback*), as ShellCore's SceNetCtl reads them:
// - 0x1 (any of 0xf) on the eth0 callback: link changed; SceNetCtl queries
//   sceNetConfigEtherGetLinkMode and, with no link while connecting, fails
//   with SCE_NET_CTL_ERROR_ETHERNET_PLUGOUT (0x80412115).
// - 0x8 on the all-interfaces callback is a *disconnect request*
//   (SCE_NET_CTL_ERROR_DISCONNECT_REQ, 0x8041210e) - never send it for links.
inline constexpr std::uint64_t kNetEventEtherLinkChange = 0x1;
// Completion of sceNetConfigUpInterface / sceNetConfigDownInterface, which
// SceNetCtl waits for right after changing an interface's flags.
inline constexpr std::uint64_t kNetEventInterfaceUp = 0x20000000;
inline constexpr std::uint64_t kNetEventInterfaceDown = 0x40000000;

// Kernel interface index of eth0 as reported by netgetiflist.
inline constexpr int kNetEth0Index = 2;

// Queue `mask` for the network event sockets process `pid` registered with
// netcontrol(ifindex, 0x20000003) for `ifindex` (-1: every socket); delivered
// by its next netcontrol(0x10000002).
void netQueueEvent(int pid, std::uint64_t mask, int ifindex = -1);
} // namespace orbis
