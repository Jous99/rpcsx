// c++ -std=c++23 -I.. -I../../kernel/orbis/include inet-packets-test.cpp
// && ./a.out

#undef NDEBUG
#include "inet-packets.hpp"
#include "orbis/netroute.hpp"
#include <cassert>
#include <cstdio>

using Bytes = std::vector<std::uint8_t>;

static Bytes dhcp(std::initializer_list<std::uint8_t> options) {
  Bytes packet(240);
  packet[0] = 1;
  packet[4] = 0xaa; // transaction id
  packet[28] = 0x02; // MAC
  packet[236] = 99, packet[237] = 130, packet[238] = 83, packet[239] = 99;
  packet.insert(packet.end(), options);
  packet.push_back(255);
  return packet;
}

static Bytes dns(std::initializer_list<std::string_view> labels) {
  Bytes packet{0x12, 0x34, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0};
  for (auto label : labels) {
    packet.push_back(std::uint8_t(label.size()));
    packet.insert(packet.end(), label.begin(), label.end());
  }
  packet.insert(packet.end(), {0, 0, 1, 0, 1});
  packet.insert(packet.end(), 16, 0xcc); // answer
  return packet;
}

int main() {
  {
    // Walked by length, as libSceNet does: one message, then the end.
    auto route = orbis::makeDefaultRouteMessage(0x0100a8c0, 2, 1500);
    std::uint16_t length = 0;
    std::uint32_t gateway = 0;
    std::memcpy(&length, route.data(), 2);
    std::memcpy(&gateway, route.data() + 0x98 + 16 + 4, 4);
    assert(length == route.size() && length % 4 == 0);
    assert(gateway == 0x0100a8c0);
    for (auto at : {0x98, 0xa8, 0xb8}) {
      assert(route[at] == std::byte{16} && route[at + 1] == std::byte{2});
    }
  }

  inet::DhcpLease lease{.address = 0x0a00a8c0,
                        .netmask = 0x00ffffff,
                        .gateway = 0x0100a8c0,
                        .dns = {0x0100a8c0, 0}};

  auto offer = inet::makeDhcpReply(dhcp({53, 1, 1}), lease);
  assert(offer.size() >= 300 && offer[0] == 2 && offer[4] == 0xaa);
  assert(offer[28] == 2 && offer[16] == 0xc0 && offer[242] == 2);
  auto ack =
      inet::makeDhcpReply(dhcp({53, 1, 3, 50, 4, 0xc0, 0xa8, 0, 10}), lease);
  assert(ack[242] == 5);
  auto nak =
      inet::makeDhcpReply(dhcp({53, 1, 3, 50, 4, 10, 0, 0, 10}), lease);
  assert(nak[242] == 6 && nak[16] == 0);
  assert(inet::makeDhcpReply(dhcp({53, 1, 7}), lease).empty()); // release
  assert(inet::makeDhcpReply(dhcp({53, 200}), lease).empty());  // truncated
  assert(inet::makeDhcpReply(Bytes(10), lease).empty());

  auto blocked = dns({"ENA", "net", "playstation", "net"});
  std::string name;
  auto size = inet::filterDnsReply(blocked, name);
  assert(name == "ENA.net.playstation.net");
  assert(size == blocked.size() - 16);
  assert((blocked[3] & 0xf) == 3 && blocked[7] == 0);

  auto allowed = dns({"notplaystation", "net"});
  assert(inet::filterDnsReply(allowed, name) == allowed.size());
  assert(allowed[7] == 1 && name.empty());
  Bytes truncated(blocked.begin(), blocked.begin() + 20);
  assert(inet::filterDnsReply(truncated, name) == truncated.size());

  auto local = dns({"feu01", "ps4", "update", "playstation", "net"});
  assert(inet::filterDnsReply(local, name) == local.size());
  assert((local[3] & 0xf) == 0 && local[7] == 1);
  assert(std::equal(local.end() - 4, local.end(), inet::kLocalWebServer));
  auto local6 = dns({"feu01", "ps4", "update", "playstation", "net"});
  local6[local6.size() - 19] = 28; // AAAA
  assert(inet::filterDnsReply(local6, name) == local6.size() - 16);
  assert((local6[3] & 0xf) == 0 && local6[7] == 0);

  auto web = inet::makeWebReply(true);
  auto head = inet::makeWebReply(false);
  assert(web.contains("\r\nContent-Type: application/xml\r\n"));
  assert(web.starts_with(head) && head.ends_with("\r\n\r\n"));
  assert(head.contains("Length: " + std::to_string(web.size() - head.size())));
  std::puts("ok");
}
