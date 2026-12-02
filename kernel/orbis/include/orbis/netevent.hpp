#pragma once

#include <cstdint>

namespace orbis {
// Network event masks delivered to libSceNet event callbacks
// (sceNetEventCallback*). 0x8 on the all-interfaces callback while SceNetCtl
// is connecting means the Ethernet link is down (cable unplugged).
inline constexpr std::uint64_t kNetEventEtherLinkDown = 0x8;
// Completion of sceNetConfigUpInterface / sceNetConfigDownInterface, which
// SceNetCtl waits for right after changing an interface's flags.
inline constexpr std::uint64_t kNetEventInterfaceUp = 0x20000000;
inline constexpr std::uint64_t kNetEventInterfaceDown = 0x40000000;

// Queue `mask` for every network event socket process `pid` registered with
// netcontrol(0x20000003); delivered by its next netcontrol(0x10000002).
void netQueueEvent(int pid, std::uint64_t mask);
} // namespace orbis
