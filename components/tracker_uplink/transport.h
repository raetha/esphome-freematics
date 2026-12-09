#pragma once

#include <cstddef>
#include <cstdint>

#include "record_queue.h"

namespace esphome::tracker_uplink {

using ::trackcodec::RecordQueue;

/// What a server can ask of the device in its answer to a batch (bits).
enum Request : uint8_t {
  REQUEST_KEEP_AWAKE = 1 << 0,  // stay awake a while (the server can't reach it otherwise)
  REQUEST_UPLOAD_LOG = 1 << 1,  // send the log (the transport does, between batches)
  REQUEST_CLEAR_LOG = 1 << 4,   // clear the log on the card (the transport does)
  REQUEST_RESTART = 1 << 5,     // restart
};

#ifdef USE_TRACKER_UPLINK_FIRMWARE
/// Whether the server asks for a firmware update, and over which networks.
enum class UpdateWanted : uint8_t { NONE, ANY_NETWORK, WIFI_ONLY };

/// A firmware image the server offers: where to download it and its MD5.
struct FirmwareOffer {
  static constexpr size_t URL_MAX = 160;
  char url[URL_MAX + 1];
  char md5[33];
};
#endif

/// How a send turned out.
enum class SendResult : uint8_t {
  PENDING,  // no answer yet
  ACKED,    // the server has the records
  RETRY,    // lost: send them again now
  FAILED,   // not delivered: try again at the next send interval
};

/// One way of getting records to a server: a protocol and its connection.
/// TrackerUplink decides what to send and when, keeps the records until they
/// are delivered, and drives a transport through send() and poll(). A new
/// protocol is a new Transport, its codec in a plain header, and an entry in
/// the component's schema (transports.py).
class Transport {
 public:
  virtual ~Transport() = default;
  /// Allocate what it needs, once; batch_max is the most records a send takes.
  virtual bool setup(size_t batch_max) = 0;
  virtual void dump_config() = 0;
  /// The server's name, for the log.
  virtual const char *server() const = 0;
  /// Whether the transport is ready to send now (an address resolved, the
  /// previous request finished); may start what that takes.
  virtual bool ready() = 0;
  /// Send up to max records from the front of records. Returns how many went;
  /// 0 when nothing could be sent now.
  virtual size_t send(const RecordQueue &records, size_t max) = 0;
  /// While a send awaits its answer: called each loop until it isn't PENDING.
  virtual SendResult poll(uint32_t now) = 0;
  /// After ACKED: how many records from the front of the queue it covered,
  /// when fewer than the last send's (a late answer to an earlier packet).
  virtual size_t acked() const { return SIZE_MAX; }
  /// Each loop while the network is up: read what the server sent unasked.
  virtual void receive() {}
  /// The device's model and firmware version, for protocols that carry them
  /// (strings that live as long as the program).
  virtual void set_identity(const char *model, const char *firmware, const uint8_t *mac) {}
#ifdef USE_TRACKER_UPLINK_FIRMWARE
  /// Whether the server's last answer asked for a firmware update.
  virtual UpdateWanted update_wanted() const { return UpdateWanted::NONE; }
  /// Ask the server where the image is; false when the request can't go now.
  /// The offer comes later, from background().
  virtual bool fetch_offer() { return false; }
  /// The image's link and MD5 once fetched, or nullptr.
  virtual const FirmwareOffer *firmware_offer() const { return nullptr; }
  /// Forget the fetched link (after a try: the next one asks again).
  virtual void drop_offer() {}
  /// Before an update downloads: let go of what the transport holds (a kept
  /// connection's memory). False while it's busy.
  virtual bool release() { return true; }
#endif
  /// The vehicle's VIN and stored fault codes ("" when unknown), for
  /// protocols that carry them; read during the send() that follows only.
  virtual void set_vehicle_text(const char *vin, const char *fault_codes, const char *pending_codes) {}
  /// Change the device's identifier at run time (1 to 32 printable ASCII
  /// characters; "" goes back to the configured one). False when the
  /// identifier isn't valid or the protocol has none.
  virtual bool set_device_id(const char *id) { return false; }
  /// The identifier when the configuration gives none (a string that lives as
  /// long as the program). Ignored by protocols without one.
  virtual void set_fallback_device_id(const char *id) {}
  /// The identifier in use ("" when the protocol has none).
  virtual const char *device_id() const { return ""; }
  /// Whether the identifier in use is the configured one.
  virtual bool device_id_is_default() const { return true; }
  /// What the server asked for in its answers since the last call (Request
  /// bits); 0 when nothing, or the protocol answers with nothing to ask.
  virtual uint8_t take_requests() { return 0; }
  /// Each loop while no batch awaits its answer: work of the transport's own
  /// between batches (an upload). It may start a request only when
  /// may_start (no batch is due) and must leave ready() true otherwise.
  virtual void background(uint32_t now, bool may_start) {}
  /// Whether that work is under way (the device should stay awake for it).
  virtual bool uploading(uint32_t now) const { return false; }
  /// Said after "took N records" in the log: how the last acknowledged batch went ("": nothing to add).
  virtual const char *ack_note() const { return ""; }
  uint32_t bytes_sent() const { return this->bytes_sent_; }

 protected:
  uint32_t bytes_sent_{0};
};

}  // namespace esphome::tracker_uplink
