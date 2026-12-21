#pragma once

// Counts the IP traffic on the cellular link as the carrier bills it (IPv4
// headers included), and the TCP segments sent or received again. Plain C++,
// so the host tests can feed it packets.
//
// One thread writes (lwIP's), others read the totals at any time: each total
// is atomic on its own, so a reader may see one packet counted in one total
// and not yet in another.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace modemsup {

struct TrafficTotals {
  uint32_t bytes_out{0};
  uint32_t bytes_in{0};
  uint32_t packets_out{0};
  uint32_t packets_in{0};
  uint32_t tcp_out{0};  // bytes of TCP packets, headers included
  uint32_t tcp_in{0};
  uint32_t udp_out{0};
  uint32_t udp_in{0};
  uint32_t connects{0};  // TCP connections opened from here
  uint32_t resent{0};    // TCP segments sent again
  uint32_t resent_bytes{0};
  uint32_t received_twice{0};  // TCP segments the other side sent again
  uint32_t received_twice_bytes{0};

  TrafficTotals since(const TrafficTotals &start) const {
    TrafficTotals d;
    d.bytes_out = this->bytes_out - start.bytes_out;
    d.bytes_in = this->bytes_in - start.bytes_in;
    d.packets_out = this->packets_out - start.packets_out;
    d.packets_in = this->packets_in - start.packets_in;
    d.tcp_out = this->tcp_out - start.tcp_out;
    d.tcp_in = this->tcp_in - start.tcp_in;
    d.udp_out = this->udp_out - start.udp_out;
    d.udp_in = this->udp_in - start.udp_in;
    d.connects = this->connects - start.connects;
    d.resent = this->resent - start.resent;
    d.resent_bytes = this->resent_bytes - start.resent_bytes;
    d.received_twice = this->received_twice - start.received_twice;
    d.received_twice_bytes = this->received_twice_bytes - start.received_twice_bytes;
    return d;
  }
};

class TrafficCounter {
 public:
  /// One direction of a TCP connection, for the log: what it carried and how much of it came twice.
  struct FlowSide {
    uint32_t first;     // the first sequence number seen
    uint32_t end;       // the end of the highest sequence seen
    uint32_t ip_bytes;  // every packet, acknowledgements included, headers included
    uint32_t payload;   // data bytes in segments, repeats included
    uint32_t again;     // data bytes that had come before (whole or partly repeated segments)
    uint16_t packets;
    bool valid;
  };
  /// A TCP connection, seen from here.
  struct Flow {
    uint32_t remote_ip;
    uint32_t last_used;
    uint32_t first_used;  // tick() when it was first seen
    uint16_t remote_port;
    uint16_t local_port;
    FlowSide out;
    FlowSide in;
  };

  // The headers a packet needs to be classified: IPv4 with options, then TCP's first 20 bytes
  static constexpr size_t HEADER_BYTES = 80;

  // ip: the packet's first bytes, avail of them (up to HEADER_BYTES); total: its whole length
  void outbound(const uint8_t *ip, size_t avail, uint32_t total) { this->count_(ip, avail, total, true); }
  void inbound(const uint8_t *ip, size_t avail, uint32_t total) { this->count_(ip, avail, total, false); }

  /// A count of TCP packets seen so far: a connection first seen at or after a value taken earlier is newer.
  uint32_t tick() const { return this->tick_; }
  /// Each TCP connection followed (the last few), to log. Read only while nothing is sent (the link down).
  template<typename F> void each_flow(F f) const {
    for (const Flow &fl : this->flows_) {
      if (fl.last_used != 0)
        f(fl);
    }
  }

  TrafficTotals totals() const {
    TrafficTotals t;
    t.bytes_out = this->bytes_out_.load(std::memory_order_relaxed);
    t.bytes_in = this->bytes_in_.load(std::memory_order_relaxed);
    t.packets_out = this->packets_out_.load(std::memory_order_relaxed);
    t.packets_in = this->packets_in_.load(std::memory_order_relaxed);
    t.tcp_out = this->tcp_out_.load(std::memory_order_relaxed);
    t.tcp_in = this->tcp_in_.load(std::memory_order_relaxed);
    t.udp_out = this->udp_out_.load(std::memory_order_relaxed);
    t.udp_in = this->udp_in_.load(std::memory_order_relaxed);
    t.connects = this->connects_.load(std::memory_order_relaxed);
    t.resent = this->resent_.load(std::memory_order_relaxed);
    t.resent_bytes = this->resent_bytes_.load(std::memory_order_relaxed);
    t.received_twice = this->received_twice_.load(std::memory_order_relaxed);
    t.received_twice_bytes = this->received_twice_bytes_.load(std::memory_order_relaxed);
    return t;
  }

 protected:
  static constexpr uint8_t PROTO_TCP = 6;
  static constexpr uint8_t PROTO_UDP = 17;
  static constexpr uint8_t TCP_FIN = 0x01;
  static constexpr uint8_t TCP_SYN = 0x02;
  static constexpr uint8_t TCP_ACK = 0x10;
  static constexpr size_t FLOWS = 8;

  static void add(std::atomic<uint32_t> &total, uint32_t n) { total.fetch_add(n, std::memory_order_relaxed); }
  static uint32_t be32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  }
  static uint16_t be16(const uint8_t *p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

  void count_(const uint8_t *ip, size_t avail, uint32_t total, bool out) {
    add(out ? this->bytes_out_ : this->bytes_in_, total);
    add(out ? this->packets_out_ : this->packets_in_, 1);
    if (avail < 20 || (ip[0] >> 4) != 4)
      return;
    const size_t ihl = (ip[0] & 0x0F) * 4u;
    const uint8_t proto = ip[9];
    if (proto == PROTO_UDP) {
      add(out ? this->udp_out_ : this->udp_in_, total);
      return;
    }
    if (proto != PROTO_TCP)
      return;
    add(out ? this->tcp_out_ : this->tcp_in_, total);
    if (ihl < 20 || avail < ihl + 20)
      return;
    const uint8_t *tcp = ip + ihl;
    const size_t doff = (tcp[12] >> 4) * 4u;
    const uint32_t ip_len = be16(ip + 2);
    if (doff < 20 || ip_len < ihl + doff)
      return;
    const uint8_t flags = tcp[13];
    const uint32_t seg_len =
        ip_len - static_cast<uint32_t>(ihl + doff) + ((flags & TCP_SYN) ? 1 : 0) + ((flags & TCP_FIN) ? 1 : 0);
    const uint32_t payload = ip_len - static_cast<uint32_t>(ihl + doff);
    const uint32_t remote_ip = be32(out ? ip + 16 : ip + 12);
    const uint16_t remote_port = be16(out ? tcp + 2 : tcp);
    const uint16_t local_port = be16(out ? tcp : tcp + 2);
    const uint32_t seq = be32(tcp + 4);
    const uint32_t end = seq + seg_len;

    const bool opening = (flags & TCP_SYN) != 0 && (flags & TCP_ACK) == 0;
    Flow *flow = this->find_(remote_ip, remote_port, local_port);
    if (flow == nullptr && seg_len == 0)
      return;  // an acknowledgement on a connection not followed
    this->tick_++;
    if (flow == nullptr || (out && opening && flow->out.valid && end != flow->out.end)) {
      // A new connection, or one reusing the ports of an old one
      flow = flow != nullptr ? flow : this->oldest_();
      *flow = Flow{};
      flow->remote_ip = remote_ip;
      flow->remote_port = remote_port;
      flow->local_port = local_port;
      flow->first_used = this->tick_;
    }
    flow->last_used = this->tick_;
    FlowSide &side = out ? flow->out : flow->in;
    side.ip_bytes += total;
    side.packets++;
    if (seg_len == 0)
      return;  // a bare acknowledgement: nothing to send again
    side.payload += payload;
    if (side.valid && static_cast<int32_t>(end - side.end) <= 0) {
      // All of it came before
      side.again += payload;
      add(out ? this->resent_ : this->received_twice_, 1);
      add(out ? this->resent_bytes_ : this->received_twice_bytes_, total);
      return;
    }
    if (side.valid && static_cast<int32_t>(side.end - seq) > 0) {
      // Part of it came before: a repeat cut differently
      uint32_t overlap = side.end - seq;
      side.again += overlap < payload ? overlap : payload;
      add(out ? this->resent_ : this->received_twice_, 1);
      add(out ? this->resent_bytes_ : this->received_twice_bytes_, overlap < payload ? overlap : payload);
    }
    if (out && opening)
      add(this->connects_, 1);
    if (!side.valid)
      side.first = seq;
    side.end = end;
    side.valid = true;
  }

  Flow *find_(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port) {
    for (Flow &f : this->flows_) {
      if (f.last_used != 0 && f.remote_ip == remote_ip && f.remote_port == remote_port && f.local_port == local_port)
        return &f;
    }
    return nullptr;
  }

  Flow *oldest_() {
    Flow *oldest = &this->flows_[0];
    for (Flow &f : this->flows_) {
      if (f.last_used < oldest->last_used)
        oldest = &f;
    }
    return oldest;
  }

  std::array<Flow, FLOWS> flows_{};
  uint32_t tick_{0};
  std::atomic<uint32_t> bytes_out_{0};
  std::atomic<uint32_t> bytes_in_{0};
  std::atomic<uint32_t> packets_out_{0};
  std::atomic<uint32_t> packets_in_{0};
  std::atomic<uint32_t> tcp_out_{0};
  std::atomic<uint32_t> tcp_in_{0};
  std::atomic<uint32_t> udp_out_{0};
  std::atomic<uint32_t> udp_in_{0};
  std::atomic<uint32_t> connects_{0};
  std::atomic<uint32_t> resent_{0};
  std::atomic<uint32_t> resent_bytes_{0};
  std::atomic<uint32_t> received_twice_{0};
  std::atomic<uint32_t> received_twice_bytes_{0};
};

/// The counter on the cellular link, where the firmware counts it (modem_supervisor with count_traffic)
TrafficCounter *cellular_traffic();
/// Cellular bytes, out and in together, since the device was powered on or flashed (kept through deep sleep and
/// restarts): what the carrier bills, as far as the device can see it.
uint32_t cellular_data_total();

}  // namespace modemsup
