#pragma once
// Listening to what a car broadcasts on its OBD port, without a request: the
// co-processor's "$MON" lines, and the values a car's file (packages/cars/)
// says they hold. No ESPHome dependencies: tests/cpp builds it on the host.

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace freematics {

/// Calls frame(id, data, length) for each CAN frame in a line the co-processor
/// prints while it listens: "$MON,18,DA,F1,10,08,03,41,...", the ID's bytes, the
/// data length, the data. On a busy bus several frames come joined in one line,
/// each ID right after the last frame's data. False when the line, or its end, isn't
/// frames.
template<typename F> bool parse_mon_line(const char *line, size_t len, uint8_t id_bytes, F &&frame) {
  if (len < 5 || strncmp(line, "$MON", 4) != 0)
    return false;
  size_t at = 4;
  while (at < len) {
    uint8_t b[16];
    size_t count = 0;
    size_t want = id_bytes + 1u;
    while (count < want && at + 2 < len && line[at] == ',' && isxdigit(static_cast<uint8_t>(line[at + 1])) != 0 &&
           isxdigit(static_cast<uint8_t>(line[at + 2])) != 0) {
      const char hex[3] = {line[at + 1], line[at + 2], '\0'};
      b[count++] = static_cast<uint8_t>(strtoul(hex, nullptr, 16));
      at += 3;
      if (count == id_bytes + 1u) {
        if (b[id_bytes] > 8)
          return false;
        want += b[id_bytes];
      }
    }
    if (count != want)
      return false;
    uint32_t id = 0;
    for (uint8_t i = 0; i < id_bytes; i++)
      id = id << 8 | b[i];
    frame(id, static_cast<const uint8_t *>(b + id_bytes + 1), b[id_bytes]);
  }
  return true;
}

/// Where a value sits in a broadcast: length bytes from byte (the first one the
/// highest), the bits of mask, times multiply plus offset.
struct ListenSignal {
  uint32_t id;  // 0: not broadcast by this car
  uint32_t mask;
  float multiply;
  float offset;
  float max_step;  // two in a row this close confirm each other
  uint8_t byte;
  uint8_t length;
};

enum class ListenValue : uint8_t {
  LISTEN_VALUE_SPEED,
  LISTEN_VALUE_ODOMETER,
  LISTEN_VALUE_BATTERY,
  LISTEN_VALUE_ENGINE,  // anything but 0: it runs
  LISTEN_VALUE_COUNT
};

enum class CarState : uint8_t { CAR_STATE_UNKNOWN, CAR_STATE_ON, CAR_STATE_OFF };

/// What the car's broadcasts say. The co-processor garbles about one frame in a
/// hundred, so a value counts only when the one before it agrees.
class CarListener {
 public:
  static constexpr uint32_t OFF_AFTER_MS =
      10000;  // the broadcast that comes only while it's on, unheard this long: off
  static constexpr uint32_t STALE_MS = 5000;

  void set_car_on_id(uint32_t id) { this->on_id_ = id; }
  /// The VIN's broadcast: the part first, 1 to 3, then 7, 7 and 3 characters.
  void set_vin_id(uint32_t id) { this->vin_id_ = id; }
  void set_signal(ListenValue value, const ListenSignal &signal) { this->slot_(value).signal = signal; }

  /// Listening begins or ends. What was heard stays: a car heard going off is
  /// off until it's heard again.
  void start(uint32_t now) {
    this->listening_ = true;
    this->since_ = now;
  }
  void stop() { this->listening_ = false; }

  void on_frame(uint32_t id, const uint8_t *data, uint8_t length, uint32_t now) {
    if (!this->heard_) {
      this->heard_ = true;
      this->since_ = now;
    }
    if (id == this->on_id_) {
      this->since_ = now;
      this->on_ = true;
      this->off_ = false;
    }
    if (id == this->vin_id_ && length == 8)
      this->vin_part_(data);
    for (Slot &slot : this->slots_) {
      const ListenSignal &s = slot.signal;
      if (s.id == 0 || s.id != id || s.byte + s.length > length)
        continue;
      uint32_t raw = 0;
      for (uint8_t i = 0; i < s.length; i++)
        raw = raw << 8 | data[s.byte + i];
      raw &= s.mask;
      if (&slot == &this->slot_(ListenValue::LISTEN_VALUE_ENGINE)) {
        raw = raw != 0 ? 1 : 0;
      } else if (raw == 0 && &slot != &this->slot_(ListenValue::LISTEN_VALUE_SPEED)) {
        // Only a speed is ever really 0: the Volvo sends 0 % for a second or two as its modules wake
        continue;
      }
      const float value = static_cast<float>(raw) * s.multiply + s.offset;
      if (std::fabs(value - slot.last) <= s.max_step) {
        slot.value = value;
        slot.at = now;
      }
      slot.last = value;
    }
  }

  CarState state(uint32_t now) {
    if (!this->heard_)
      return CarState::CAR_STATE_UNKNOWN;
    if (this->listening_ && now - this->since_ >= OFF_AFTER_MS)
      this->off_ = true;
    if (!this->on_ && !this->off_)
      return CarState::CAR_STATE_UNKNOWN;
    return this->off_ ? CarState::CAR_STATE_OFF : CarState::CAR_STATE_ON;
  }

  /// The last confirmed value, NaN when there's none (yet).
  float value(ListenValue value) const { return this->slots_[static_cast<uint8_t>(value)].value; }
  /// The VIN, or nullptr until every part has been heard twice the same.
  const char *vin() const { return this->vin_parts_ == 7 ? this->vin_ : nullptr; }
  /// The car's own speed in km/h, forwards or back; NaN when it isn't heard now.
  float speed_kmh(uint32_t now) const {
    const Slot &slot = this->slots_[static_cast<uint8_t>(ListenValue::LISTEN_VALUE_SPEED)];
    return this->listening_ && now - slot.at < STALE_MS ? std::fabs(slot.value) : NAN;
  }

 protected:
  struct Slot {
    ListenSignal signal{};
    float last{NAN};
    float value{NAN};
    uint32_t at{0};
  };
  void vin_part_(const uint8_t *data) {
    const uint8_t part = static_cast<uint8_t>(data[0] - 1);
    if (part > 2)
      return;
    const uint8_t n = part == 2 ? 3 : 7;
    char *text = this->vin_ + 7 * part;
    for (uint8_t i = 0; i < n; i++) {
      if (std::isdigit(data[1 + i]) == 0 && std::isupper(data[1 + i]) == 0)
        return;  // garbled
    }
    if (std::memcmp(text, data + 1, n) == 0) {
      this->vin_parts_ |= 1 << part;
    } else {
      std::memcpy(text, data + 1, n);
      this->vin_parts_ &= ~(1 << part);
    }
  }
  Slot &slot_(ListenValue value) { return this->slots_[static_cast<uint8_t>(value)]; }

  Slot slots_[static_cast<uint8_t>(ListenValue::LISTEN_VALUE_COUNT)];
  uint32_t on_id_{0};
  uint32_t vin_id_{0};
  char vin_[18]{};
  uint8_t vin_parts_{0};  // a bit for each part heard twice the same
  uint32_t since_{0};     // when the car was last heard on, or listening began
  bool listening_{false};
  bool heard_{false};  // anything from the car: off too, while it charges
  bool on_{false};
  bool off_{false};
};

}  // namespace freematics
