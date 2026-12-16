// Feeds components/modem_supervisor/traffic.h packets from stdin, one a line:
// "out <hex>" or "in <hex>" (the IP packet's first bytes) and its total length,
// "out <hex> <total>"; prints the totals at the end, then a line per connection:
// "flow <remote port> in <packets> <ip bytes> <data> <data again> <span> out ...".
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "traffic.h"

modemsup::TrafficCounter *modemsup::cellular_traffic() { return nullptr; }

int main() {
  modemsup::TrafficCounter counter;
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string dir, hex;
    uint32_t total = 0;
    in >> dir >> hex;
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
      bytes.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    if (!(in >> total))
      total = static_cast<uint32_t>(bytes.size());
    size_t avail = std::min(bytes.size(), modemsup::TrafficCounter::HEADER_BYTES);
    if (dir == "out") {
      counter.outbound(bytes.data(), avail, total);
    } else {
      counter.inbound(bytes.data(), avail, total);
    }
  }
  modemsup::TrafficTotals t = counter.totals();
  std::printf("bytes_out=%u bytes_in=%u packets_out=%u packets_in=%u tcp_out=%u tcp_in=%u udp_out=%u udp_in=%u "
              "connects=%u resent=%u resent_bytes=%u received_twice=%u received_twice_bytes=%u\n",
              t.bytes_out, t.bytes_in, t.packets_out, t.packets_in, t.tcp_out, t.tcp_in, t.udp_out, t.udp_in,
              t.connects, t.resent, t.resent_bytes, t.received_twice, t.received_twice_bytes);
  counter.each_flow([](const modemsup::TrafficCounter::Flow &f) {
    std::printf("flow %u in %u %u %u %u %u out %u %u %u %u %u\n", f.remote_port, f.in.packets, f.in.ip_bytes,
                f.in.payload, f.in.again, f.in.end - f.in.first, f.out.packets, f.out.ip_bytes, f.out.payload,
                f.out.again, f.out.end - f.out.first);
  });
  return 0;
}
