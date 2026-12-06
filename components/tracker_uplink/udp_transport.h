#pragma once

#include "esphome/core/defines.h"

#ifdef USE_UPLINK_UDP

#include <cstring>
#include <memory>
#include <string>

#include "esphome/components/socket/ipv4_resolve.h"
#include "esphome/components/socket/socket.h"

#include "teltonika.h"
#include "transport.h"

namespace esphome::tracker_uplink {

/// A UDP server found by name, looked up again when it stops answering.
class UdpTransport : public Transport {
 public:
  void set_host(const std::string &host) { this->host_ = host; }
  void set_port(uint16_t port) { this->port_ = port; }
  /// The identifier from the configuration (a string that lives as long as the program); may be empty.
  void set_default_device_id(const char *id) {
    this->default_id_ = id;
    this->set_device_id("");
  }
  /// The identifier used when the configuration gives none (a string that
  /// lives as long as the program): the device's own, say, from its hardware.
  void set_fallback_device_id(const char *id) override {
    this->fallback_id_ = id;
    if (this->device_id_[0] == '\0')
      this->set_device_id("");
  }
  bool set_device_id(const char *id) override;
  const char *device_id() const override { return this->device_id_; }
  bool device_id_is_default() const override { return std::strcmp(this->device_id_, this->default_device_id_()) == 0; }
  /// What the logs call the server (a string that lives as long as the program).
  void set_server_name(const char *name) { this->server_name_ = name; }
  const char *server() const override { return this->server_name_; }
  bool setup(size_t batch_max) override;
  bool ready() override;

 protected:
  bool send_bytes_(const uint8_t *data, size_t len);
  const char *default_device_id_() const {
    return this->default_id_[0] != '\0' ? this->default_id_ : this->fallback_id_;
  }
  /// Copy up to max records into batch_ (contiguous, for the encoders).
  size_t take_(const RecordQueue &records, size_t max);

  std::string host_;
  uint16_t port_{0};
  const char *server_name_{"Tracking server"};
  static constexpr size_t MAX_ID = 32;
  const char *default_id_{""};
  const char *fallback_id_{""};
  char device_id_[MAX_ID + 1]{};  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  socket::Ipv4Resolve resolver_;
  std::unique_ptr<socket::UDPSocket> socket_;
  uint32_t resolve_retry_at_{0};
  std::unique_ptr<::trackcodec::Record[]> batch_;  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  size_t batch_max_{0};
  uint8_t buf_[1400];  // a packet: under the 1472 bytes a 1500-byte MTU leaves, so it's never split
};

/// Teltonika records (teltonika.h): GH3000, codec 8 or 8E, chosen packet by
/// packet (CODEC_AUTO) or codec 8 always; acknowledged packet by packet.
class TeltonikaTransport final : public UdpTransport {
 public:
  void set_codec(::trackcodec::Codec codec) { this->codec_ = codec; }
  void set_ack_timeout(uint32_t ms) { this->ack_timeout_ = ms; }
  void dump_config() override;
  size_t send(const RecordQueue &records, size_t max) override;
  SendResult poll(uint32_t now) override;
  size_t acked() const override { return this->acked_; }
  void receive() override;

 protected:
  /// Reads replies; returns the records an answer to a packet in window_ accepted, or -1.
  int read_ack_();

  ::trackcodec::Codec codec_{::trackcodec::CODEC_AUTO};
  ::trackcodec::LastPosition last_position_;  // for codec 8 records without one
  ::trackcodec::AckWindow window_;
  size_t acked_{0};  // records the last ACKED covered
  uint32_t ack_timeout_{30000};
  uint16_t packet_id_{0};
  uint8_t location_packet_id_{0};
  size_t in_flight_{0};
  uint32_t sent_at_{0};
  uint8_t failures_{0};
};

/// Freematics' text protocol (freematics_text.h), what the stock firmware
/// sent: unacknowledged, so records count as delivered once sent; a login
/// event, which the server answers, shows it's listening.
class FreematicsTransport final : public UdpTransport {
 public:
  bool acknowledged() const override { return false; }
  bool set_device_id(const char *id) override;
  void dump_config() override;
  size_t send(const RecordQueue &records, size_t max) override;
  SendResult poll(uint32_t now) override { return SendResult::ACKED; }
  void receive() override;

 protected:
  bool login_answered_{false};
  uint32_t last_login_{0};
};

}  // namespace esphome::tracker_uplink

#endif  // USE_UPLINK_UDP
