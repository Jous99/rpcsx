#pragma once

// DHCP and DNS packets the emulator answers or changes for the guest. Pure
// functions, tested by tests/inet-packets-test.cpp. Addresses are in network
// byte order.

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace inet {
struct DhcpLease {
  std::uint32_t address = 0;
  std::uint32_t netmask = 0;
  std::uint32_t gateway = 0;
  std::uint32_t dns[2]{};
};

// Answer of a DHCP server that leases `lease`; empty when none is due.
inline std::vector<std::uint8_t>
makeDhcpReply(std::span<const std::uint8_t> request, const DhcpLease &lease) {
  constexpr std::size_t kOptions = 240;
  constexpr std::uint8_t kMagic[] = {99, 130, 83, 99};
  if (request.size() < kOptions || request[0] != 1 ||
      std::memcmp(request.data() + 236, kMagic, sizeof(kMagic)) != 0) {
    return {};
  }

  std::uint8_t type = 0;
  std::uint32_t wanted = 0;
  std::memcpy(&wanted, request.data() + 12, 4); // address when renewing
  for (std::size_t at = kOptions; at < request.size() && request[at] != 255;) {
    if (request[at] == 0) {
      ++at;
      continue;
    }
    if (at + 2 > request.size() || at + 2 + request[at + 1] > request.size()) {
      break;
    }
    auto length = request[at + 1];
    if (request[at] == 53 && length == 1) {
      type = request[at + 2];
    } else if (request[at] == 50 && length == 4) {
      std::memcpy(&wanted, request.data() + at + 2, 4);
    }
    at += 2 + length;
  }

  constexpr std::uint8_t kDiscover = 1, kOffer = 2, kRequest = 3, kAck = 5,
                         kNak = 6, kInform = 8;
  std::uint8_t answer;
  if (type == kDiscover) {
    answer = kOffer;
  } else if (type == kRequest) {
    // A lease remembered from another network has to be asked for again.
    answer = wanted == 0 || wanted == lease.address ? kAck : kNak;
  } else if (type == kInform) {
    answer = kAck;
  } else {
    return {};
  }

  auto server = lease.gateway != 0 ? lease.gateway : lease.address;
  std::vector<std::uint8_t> reply(kOptions);
  std::copy_n(request.begin(), 44, reply.begin()); // header, client MAC
  reply[0] = 2;
  if (answer != kNak && type != kInform) {
    std::memcpy(reply.data() + 16, &lease.address, 4);
  }
  std::memcpy(reply.data() + 20, &server, 4);
  std::copy_n(kMagic, 4, reply.begin() + 236);

  auto option = [&](std::uint8_t code, const void *data, std::uint8_t size) {
    reply.push_back(code);
    reply.push_back(size);
    auto bytes = static_cast<const std::uint8_t *>(data);
    reply.insert(reply.end(), bytes, bytes + size);
  };
  option(53, &answer, 1);
  option(54, &server, 4);
  if (answer != kNak) {
    constexpr std::uint8_t kLeaseTime[] = {0, 1, 0x51, 0x80}; // one day
    if (type != kInform) {
      option(51, kLeaseTime, 4);
    }
    option(1, &lease.netmask, 4);
    if (lease.gateway != 0) {
      option(3, &lease.gateway, 4);
    }
    if (lease.dns[0] != 0) {
      option(6, lease.dns, lease.dns[1] != 0 ? 8 : 4);
    } else {
      option(6, &server, 4);
    }
  }
  reply.push_back(255);
  reply.resize(std::max<std::size_t>(reply.size(), 300)); // BOOTP minimum
  return reply;
}

// Whether `name` belongs to PSN, which the emulated console must not contact.
inline bool isBlockedHost(std::string_view name) {
  std::string lower(name);
  std::ranges::transform(lower, lower.begin(),
                         [](unsigned char c) { return char(std::tolower(c)); });
  for (std::string_view domain :
       {"playstation.net", "playstation.com", "sonyentertainmentnetwork.com"}) {
    if (lower == domain ||
        (lower.ends_with(domain) &&
         lower[lower.size() - domain.size() - 1] == '.')) {
      return true;
    }
  }
  return false;
}

// Address (TEST-NET-1, never routed) of the web server inside the emulator.
inline constexpr std::uint8_t kLocalWebServer[4] = {192, 0, 2, 1};

// The console tests its internet connection by downloading the list of system
// updates over HTTP; the emulator answers that itself, with an empty list.
inline bool isLocalHost(std::string_view name) {
  return name.ends_with(".ps4.update.playstation.net");
}

// The test rejects any content type but application/xml.
inline std::string makeWebReply(bool withBody) {
  constexpr std::string_view kBody =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<update_data_list></update_data_list>\n";
  auto reply = "HTTP/1.1 200 OK\r\nContent-Type: application/xml\r\n"
               "Content-Length: " +
               std::to_string(kBody.size()) + "\r\nConnection: close\r\n\r\n";
  if (withBody) {
    reply += kBody;
  }
  return reply;
}

// Changes the DNS answer for a PSN name, in place: the address of the
// emulator's web server or "no such name". `changed` gets the name, or is
// left empty. Returns the new size of the packet.
inline std::size_t filterDnsReply(std::span<std::uint8_t> packet,
                                  std::string &changed) {
  changed.clear();
  constexpr std::size_t kHeader = 12;
  if (packet.size() < kHeader || (packet[2] & 0x80) == 0 ||
      packet[4] != 0 || packet[5] != 1) {
    return packet.size();
  }

  std::string name;
  std::size_t at = kHeader;
  while (at < packet.size() && packet[at] != 0) {
    std::size_t length = packet[at];
    if (length > 63 || at + 1 + length > packet.size()) {
      return packet.size();
    }
    if (!name.empty()) {
      name += '.';
    }
    name.append(reinterpret_cast<const char *>(&packet[at + 1]), length);
    at += 1 + length;
  }
  std::size_t end = at + 5; // terminator, type, class
  if (end > packet.size() || !isBlockedHost(name)) {
    return packet.size();
  }

  changed = name;
  std::fill_n(packet.begin() + 6, 6, 0); // no records
  std::uint8_t answer[] = {0xc0, kHeader, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4,
                           kLocalWebServer[0], kLocalWebServer[1],
                           kLocalWebServer[2], kLocalWebServer[3]};
  if (!isLocalHost(name) || end + sizeof(answer) > packet.size()) {
    packet[3] = (packet[3] & 0xf0) | 3; // NXDOMAIN
    return end;
  }
  packet[3] &= 0xf0;
  if (packet[end - 4] != 0 || packet[end - 3] != 1) {
    return end; // only an IPv4 address
  }
  packet[7] = 1;
  std::ranges::copy(answer, packet.begin() + end);
  return end + sizeof(answer);
}
} // namespace inet
