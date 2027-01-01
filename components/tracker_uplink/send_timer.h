#pragma once
// When the next batch of waiting records goes out. No ESPHome dependencies:
// tests/cpp builds it on the host.

#include <cstddef>
#include <cstdint>

namespace trackcodec {

class SendTimer {
 public:
  /// Send what's waiting at the next chance.
  void flush() { this->flush_ = true; }
  /// A batch went out.
  void sent(uint32_t now) {
    this->last_send_ = now;
    this->flush_ = false;
  }
  /// How it turned out. After a batch that wasn't taken, a full batch waiting
  /// is no reason to send: the same one would go again and again, each time at
  /// the cost of its data, for as long as the server takes nothing.
  void answered(bool taken) { this->failed_ = !taken; }
  /// The network went: a new connection is worth a new try.
  void disconnected() { this->failed_ = false; }
  /// Whether a batch is due, with this many records waiting in memory.
  bool due(uint32_t now, size_t waiting, size_t batch_max, uint32_t interval) const {
    return waiting != 0 &&
           (this->flush_ || (waiting >= batch_max && !this->failed_) || now - this->last_send_ >= interval);
  }

 protected:
  uint32_t last_send_{0};
  bool flush_{false};
  bool failed_{false};
};

}  // namespace trackcodec
