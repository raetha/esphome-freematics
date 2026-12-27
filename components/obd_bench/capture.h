#pragma once
// What packages/car-capture.yaml records of a car nobody has tried yet, so a
// file for it (packages/cars/) can be written from the log alone: which bus it
// uses, what it broadcasts on a drive, which modules answer, and the standard
// values it gives, to hold against the broadcasts. Meant to be posted in
// public: the VIN's serial number never gets in, nor anything heard near
// where the dongle was installed, as a car may broadcast its position. No
// ESPHome dependencies: tests/cpp builds it on the host.

#include <cmath>

#include "../freematics_link/link_parse.h"
#include "../freematics_link/obd_parse.h"
#include "bench.h"

namespace obdbench {

/// Good enough for a few km.
inline float distance_km(float lat1, float lon1, float lat2, float lon2) {
  constexpr float km_per_degree = 111.2f;
  constexpr float radians = 0.0174533f;
  float lon = std::fabs(lon1 - lon2);
  if (lon > 180.0f)
    lon = 360.0f - lon;
  const float x = lon * std::cos((lat1 + lat2) / 2 * radians) * km_per_degree;
  const float y = (lat1 - lat2) * km_per_degree;
  return std::sqrt(x * x + y * y);
}

class Capture final : public Listener {
 public:
  static constexpr size_t MAX_IDS = 192;
  static constexpr uint32_t ENOUGH_MS = 5 * 60 * 1000;   // of listening, with the asking done
  static constexpr uint32_t PLENTY_MS = 30 * 60 * 1000;  // no more is needed
  static constexpr uint32_t STILL_MS = 60000;            // standing this long before it asks: not a red light
  static constexpr uint8_t MAX_TRIES = 4;                // at the asking, cut short when the car drives off
  static constexpr float NEAR_HOME_KM = 2.0f;

  Capture(Host *host, uint32_t interval_ms) : Listener(host, true, interval_ms, MAX_IDS) {}

  void set_home(float latitude, float longitude, const ::freematics::Fix &fix, uint32_t now) {
    this->home_lat_ = latitude;
    this->home_lon_ = longitude;
    this->near_home_ = false;
    this->take_fix_(fix, now);
  }
  /// The motion sensor has felt driving for a while.
  void set_driving(bool driving) { this->driving_ = driving; }
  bool near_home() const { return this->near_home_; }
  bool standing() const { return this->still_since_ != 0; }
  /// Enough for a car's file: what it answers, and what it broadcasts, if anything.
  bool complete() const {
    return (this->asked_ || this->tries_ >= MAX_TRIES) &&
           (this->listened_ms_ >= ENOUGH_MS || (this->bus_known_ && !this->broadcasts_));
  }
  bool done() const override { return this->complete() && this->listened_ms_ >= PLENTY_MS; }

  void begin(uint32_t now) override {
    this->log_("Car capture 1: the VIN's serial number and the area where it was installed stay out of this file");
    this->damaged_ = 0;
    this->phase_ = Phase::PHASE_LISTEN;
    this->last_tick_ = now;
    this->next_ = now;
    this->clear_queue_();
    if (this->bus_known_) {
      this->queue_listening_();
    } else {
      this->phase_ = Phase::PHASE_FIND_BUS;
      this->ids_29bit_ = false;
      this->queue_listening_();
      this->queue_("", 10000, Kind::KIND_SCORE);
    }
  }

  void tick(uint32_t now) override {
    if (this->phase_ == Phase::PHASE_LISTEN && this->monitoring_ && this->may_log_(now))
      this->listened_ms_ += now - this->last_tick_;
    this->last_tick_ = now;
    if (this->phase_ == Phase::PHASE_ASK && this->driving_) {
      this->log_("The car drives off: asking again when it next stands still");
      this->still_since_ = 0;
      this->listen_again_(now);
      return;
    }
    if (static_cast<int32_t>(now - this->next_) < 0)
      return;
    if (this->pending_ != Kind::KIND_NONE) {
      const Kind kind = this->pending_;
      this->pending_ = Kind::KIND_NONE;
      this->finish_(kind, now);
    }
    if (this->queue_at_ < this->queue_n_) {
      const Item &item = this->items_[this->queue_at_++];
      this->pending_ = item.kind;
      this->next_ = now + item.wait_ms;
      this->reply_len_ = 0;
      this->reply_[0] = '\0';
      if (item.kind == Kind::KIND_HOLD) {
        this->monitoring_ = false;
        this->host_->hold_reset(true);
      } else if (item.kind == Kind::KIND_RELEASE) {
        this->host_->hold_reset(false);
      } else if (item.command[0] != '\0') {
        this->host_->write(item.command);
      }
      return;
    }
    this->clear_queue_();
    if (this->phase_ != Phase::PHASE_LISTEN)
      return;
    if (!this->asked_ && this->tries_ < MAX_TRIES && this->bus_known_ && this->standing() &&
        now - this->still_since_ >= STILL_MS && !this->driving_ && this->may_log_(now)) {
      this->ask_();
      return;
    }
    if (now - this->summary_at_ >= 30000) {
      this->summary_at_ = now;
      if (this->heard_n_ > 0 && this->may_log_(now))
        this->summary_();
    }
    this->queue_("ATGPS\r", 5000, Kind::KIND_NONE);
  }

 protected:
  enum class Phase : uint8_t { PHASE_FIND_BUS, PHASE_LISTEN, PHASE_ASK };
  enum class Kind : uint8_t {
    KIND_NONE,
    KIND_HOLD,
    KIND_RELEASE,
    KIND_MONITORING,
    KIND_SCORE,
    KIND_MODULES,
    KIND_CODES,
    KIND_LIST,
    KIND_VALUE,
    KIND_VIN,
  };
  struct Item {
    char command[16];
    uint16_t wait_ms;
    Kind kind;
  };
  static constexpr size_t MAX_ITEMS = 24;
  static constexpr uint8_t LISTS = 6;
  // Standard values worth holding against broadcasts, or that say what car it is
  static constexpr uint8_t VALUES[] = {0x0D, 0x0C, 0xA6, 0x2F, 0x5B, 0x46, 0x05, 0x0F, 0x42, 0x04,
                                       0x11, 0x5E, 0x1F, 0x31, 0x21, 0x33, 0x5C, 0x51, 0x1C, 0x9A};

  void clear_queue_() { this->queue_at_ = this->queue_n_ = 0; }
  void queue_(const char *command, uint16_t wait_ms, Kind kind) {
    if (this->queue_at_ == this->queue_n_)
      this->clear_queue_();
    if (this->queue_n_ == MAX_ITEMS)
      return;
    Item &item = this->items_[this->queue_n_++];
    snprintf(item.command, sizeof(item.command), "%s", command);
    item.wait_ms = wait_ms;
    item.kind = kind;
  }
  void queue_reset_() {
    this->queue_("", 1000, Kind::KIND_HOLD);
    this->queue_("", 3000, Kind::KIND_RELEASE);
    this->queue_("ATE0\r", 300, Kind::KIND_NONE);
  }
  /// Every frame on the bus, and GNSS: no request.
  void queue_listening_() {
    this->queue_reset_();
    this->queue_("ATGPSON\r", 300, Kind::KIND_NONE);
    this->queue_("ATH1\r", 300, Kind::KIND_NONE);
    this->queue_(this->bus_(), 300, Kind::KIND_NONE);
    this->queue_("ATCF 0\r", 300, Kind::KIND_NONE);
    this->queue_("ATCM 0\r", 300, Kind::KIND_NONE);
    this->queue_("ATM1\r", 300, Kind::KIND_MONITORING);
  }
  /// The first request after a reset, sent this way, brings every module's
  /// answer (docs/vehicle-data.md).
  void queue_every_module_(const char *request, Kind kind) {
    this->queue_reset_();
    this->queue_("ATH1\r", 300, Kind::KIND_NONE);
    this->queue_(this->bus_(), 300, Kind::KIND_NONE);
    this->queue_("ATCF 0\r", 100, Kind::KIND_NONE);
    this->queue_("ATCM 0\r", 100, Kind::KIND_NONE);
    this->queue_("ATM1\r", 5000, Kind::KIND_NONE);
    this->queue_("ATM0\r", 100, Kind::KIND_NONE);
    this->queue_(this->ids_29bit_ ? "ATCF 18DAF100\r" : "ATCF 7E8\r", 100, Kind::KIND_NONE);
    this->queue_(this->ids_29bit_ ? "ATCM 1FFFFF00\r" : "ATCM 7F8\r", 100, Kind::KIND_NONE);
    this->queue_(request, 2000, kind);
  }
  void ask_() {
    this->tries_++;
    this->phase_ = Phase::PHASE_ASK;
    this->asked_other_bus_ = false;
    this->list_n_ = 0;
    this->value_at_ = 0;
    this->log_("Standing still: asking the car's standard, read-only values (about 80 s)");
    this->queue_every_module_("0100\r", Kind::KIND_MODULES);
  }
  void listen_again_(uint32_t now) {
    this->clear_queue_();
    this->pending_ = Kind::KIND_NONE;
    this->next_ = now;
    this->phase_ = Phase::PHASE_LISTEN;
    this->queue_listening_();
  }

  void finish_(Kind kind, uint32_t now) {
    switch (kind) {
      case Kind::KIND_NONE:
      case Kind::KIND_HOLD:
      case Kind::KIND_RELEASE:
        return;
      case Kind::KIND_MONITORING:
        this->monitoring_ = true;
        this->scored_ = 0;
        this->damaged_ = 0;
        this->summary_at_ = now;
        return;
      case Kind::KIND_SCORE:
        this->score_(now);
        return;
      case Kind::KIND_MODULES: {
        const bool answered = ::freematics::parse_obd_modules(this->reply_, &this->messages_);
        if (!answered && !this->asked_other_bus_ && !this->broadcasts_) {
          // Nothing broadcast to go by: the other ID format, as a scan tool finds it
          this->log_("No answer on %s IDs", this->ids_name_());
          this->asked_other_bus_ = true;
          this->ids_29bit_ = !this->ids_29bit_;
          this->queue_every_module_("0100\r", Kind::KIND_MODULES);
          return;
        }
        this->log_("0100 on %s IDs: %u modules answered", this->ids_name_(), this->messages_.count);
        this->log_modules_();
        if (!answered) {
          this->asked_all_(now);
          return;
        }
        this->lists_[0] = 0;
        ::freematics::obd_supported(this->messages_, 0, &this->lists_[0]);
        this->list_n_ = 1;
        this->queue_every_module_("03\r", Kind::KIND_CODES);
        return;
      }
      case Kind::KIND_CODES:
        ::freematics::parse_obd_modules(this->reply_, &this->messages_);
        this->log_("03: %u modules answered", this->messages_.count);
        this->log_modules_();
        // The rest the usual way, answers without their IDs
        this->queue_reset_();
        this->queue_("ATZ\r", 1000, Kind::KIND_NONE);
        this->queue_("ATE0\r", 300, Kind::KIND_NONE);
        this->queue_("ATH0\r", 300, Kind::KIND_NONE);
        this->queue_(this->bus_(), 300, Kind::KIND_NONE);
        this->queue_("0902\r", 2000, Kind::KIND_VIN);
        return;
      case Kind::KIND_VIN:
        ::freematics::parse_obd_reply(this->reply_, &this->messages_);
        if (::freematics::obd_vin(this->messages_, this->vin_)) {
          // Maker, model and year; the check digit and the serial number stay out
          this->log_("VIN: %.8s*%.2s******", this->vin_, this->vin_ + 9);
        } else {
          this->vin_[0] = '\0';
          this->log_("VIN: the car gives none");
        }
        this->next_request_(now);
        return;
      case Kind::KIND_LIST: {
        uint32_t bits = 0;
        ::freematics::parse_obd_reply(this->reply_, &this->messages_);
        ::freematics::obd_supported(this->messages_, static_cast<uint8_t>(this->list_n_ * 0x20), &bits);
        this->lists_[this->list_n_++] = bits;
        this->next_request_(now);
        return;
      }
      case Kind::KIND_VALUE:
        for (size_t i = 0; i < this->reply_len_; i++) {
          if (this->reply_[i] == '\r')
            this->reply_[i] = ' ';
        }
        this->log_("%" PRIu32 " 01%02X answered: %s", now, VALUES[this->value_at_ - 1], this->reply_);
        this->next_request_(now);
        return;
    }
  }
  /// The next list of values, then each value the lists name, one by one.
  void next_request_(uint32_t now) {
    char request[8];
    if (this->list_n_ < LISTS && (this->lists_[this->list_n_ - 1] & 1) != 0) {
      snprintf(request, sizeof(request), "01%02X\r", this->list_n_ * 0x20);
      this->queue_(request, 2000, Kind::KIND_LIST);
      return;
    }
    if (this->value_at_ == 0) {
      for (uint8_t i = 0; i < this->list_n_; i++)
        this->log_("01%02X lists %08" PRIX32, i * 0x20, this->lists_[i]);
    }
    while (this->value_at_ < sizeof(VALUES)) {
      const uint8_t pid = VALUES[this->value_at_++];
      if (!::freematics::obd_pid_supported(this->lists_, this->list_n_, pid))
        continue;
      snprintf(request, sizeof(request), "01%02X\r", pid);
      this->queue_(request, 2000, Kind::KIND_VALUE);
      return;
    }
    this->asked_all_(now);
  }
  void asked_all_(uint32_t now) {
    this->asked_ = true;
    this->heard_n_ = 0;  // each once more, now that it's known where the VIN is
    this->log_("Asking is done: only listening from here on");
    this->listen_again_(now);
  }
  void score_(uint32_t now) {
    const uint32_t score = this->scored_ > this->damaged_ ? this->scored_ : 0;
    this->log_("%s IDs: %" PRIu32 " frames in 10 s, %" PRIu32 " damaged lines", this->ids_name_(), this->scored_,
               this->damaged_);
    this->clear_queue_();
    if (!this->ids_29bit_) {
      this->score_11bit_ = score;
      this->ids_29bit_ = true;
      this->queue_listening_();
      this->queue_("", 10000, Kind::KIND_SCORE);
      return;
    }
    this->bus_known_ = true;
    this->broadcasts_ = score + this->score_11bit_ > 0;
    this->phase_ = Phase::PHASE_LISTEN;
    this->ids_29bit_ = score > this->score_11bit_;
    if (this->broadcasts_) {
      this->log_("Listening on %s IDs", this->ids_name_());
    } else {
      this->log_("This car broadcasts nothing on its OBD port, so all that's left is what it answers");
    }
    this->heard_n_ = 0;
    this->queue_listening_();
  }

  void log_modules_() {
    for (uint8_t i = 0; i < this->messages_.count; i++) {
      char hex[3 * 8 + 1] = {};
      for (uint8_t b = 0; b < this->messages_.len[i] && b < 8; b++)
        snprintf(hex + 3 * b, 4, "%02X ", this->messages_.data[i][b]);
      this->log_("  %" PRIX32 ": %s", this->messages_.id[i], hex);
    }
  }
  const char *ids_name_() const { return this->ids_29bit_ ? "29-bit" : "11-bit"; }

  void on_text(const char *line, uint32_t now) override {
    if (this->take_gnss_(line, now) || this->phase_ != Phase::PHASE_ASK)
      return;
    const size_t len = strlen(line);
    if (this->reply_len_ + len + 2 > sizeof(this->reply_))
      return;
    memcpy(this->reply_ + this->reply_len_, line, len);
    this->reply_len_ += len;
    this->reply_[this->reply_len_++] = '\r';
    this->reply_[this->reply_len_] = '\0';
  }
  void on_damaged(const char *line, uint32_t now) override {
    if (!this->take_gnss_(line, now))
      this->damaged_++;
  }
  void on_frame(uint32_t id, const uint8_t *data, uint8_t length, uint32_t now) override {
    if (!this->monitoring_ || length == 0)
      return;
    this->scored_++;
    if (this->phase_ == Phase::PHASE_LISTEN && this->may_log_(now))
      this->Listener::on_frame(id, data, length, now);
  }

  bool take_gnss_(const char *line, uint32_t now) {
    const char *reply = strstr(line, "$GNIFO");
    if (reply == nullptr)
      return false;
    ::freematics::Fix fix{};
    if (!::freematics::parse_gnifo(reply, &fix))
      return true;
    this->take_fix_(fix, now);
    if (this->phase_ == Phase::PHASE_LISTEN && this->may_log_(now))
      this->log_("%" PRIu32 " GPS speed %.1f km/h", now, fix.speed_kmh);
    return true;
  }
  void take_fix_(const ::freematics::Fix &fix, uint32_t now) {
    this->home_km_ = distance_km(fix.latitude, fix.longitude, this->home_lat_, this->home_lon_);
    this->near_home_ = this->home_km_ < NEAR_HOME_KM;
    this->fix_at_ = now;
    if (fix.speed_kmh >= 4.0f) {
      this->still_since_ = 0;
    } else if (this->still_since_ == 0) {
      this->still_since_ = now | 1;
    }
  }
  /// Without a fix, the car may have come this much closer to home: 35 m/s.
  bool may_log_(uint32_t now) const {
    const float since = this->standing() && !this->driving_ ? 0.0f : static_cast<float>(now - this->fix_at_) / 1000.0f;
    return this->home_km_ - since * 0.035f > 1.0f;
  }

  static bool is_vin_char(uint8_t c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'); }
  /// Leaves the VIN out of a frame, whatever the ID: only where it is.
  void log_frame(uint32_t id, const uint8_t *data, uint8_t length, uint32_t now, bool is_new) override {
    for (uint8_t i = 0; i < this->hidden_n_; i++) {
      if (this->hidden_[i] == id && this->vin_[0] == '\0')
        return;
    }
    for (uint8_t at = 0; at + 3 <= length; at++) {
      if (this->vin_[0] == '\0') {
        // Not known yet: anything that looks like three of its characters, and
        // the whole ID once five do
        uint8_t n = 0;
        while (at + n < length && is_vin_char(data[at + n]))
          n++;
        if (n >= 5)
          this->hide_(id);
        if (n >= 3)
          return;
        continue;
      }
      for (uint8_t from = 0; from + 3 <= 17; from++) {
        uint8_t n = 0;
        while (at + n < length && from + n < 17 && data[at + n] == static_cast<uint8_t>(this->vin_[from + n]))
          n++;
        if (n < 3)
          continue;
        this->hide_(id);
        if ((this->vin_parts_ >> from & 1) == 0) {
          this->vin_parts_ |= 1u << from;
          this->log_("%" PRIu32 " %" PRIX32 ": characters %u to %u of the VIN from byte %u, not logged (byte 0: %02X)",
                     now, id, from + 1, from + n, at, at > 0 ? data[0] : 0);
        }
        return;
      }
    }
    // A garbled part of the VIN isn't recognised, but its ID is
    for (uint8_t i = 0; i < this->hidden_n_; i++) {
      if (this->hidden_[i] == id && this->confirmed_ >> i & 1)
        return;
    }
    this->Listener::log_frame(id, data, length, now, is_new);
  }
  void hide_(uint32_t id) {
    uint8_t i = 0;
    while (i < this->hidden_n_ && this->hidden_[i] != id)
      i++;
    if (i == sizeof(this->hidden_) / sizeof(this->hidden_[0]))
      return;
    if (i == this->hidden_n_)
      this->hidden_[this->hidden_n_++] = id;
    if (this->vin_[0] != '\0')
      this->confirmed_ |= 1u << i;
  }

  Item items_[MAX_ITEMS]{};
  ::freematics::ObdMessages messages_{};
  char reply_[512]{};
  char vin_[18]{};
  uint32_t lists_[LISTS]{};
  uint32_t hidden_[16]{};  // IDs that carry the VIN, or look like it until it's known
  size_t queue_at_{0};
  size_t queue_n_{0};
  size_t reply_len_{0};
  uint32_t last_tick_{0};
  uint32_t listened_ms_{0};
  uint32_t scored_{0};
  uint32_t score_11bit_{0};
  uint32_t fix_at_{0};
  uint32_t still_since_{0};  // when GNSS first said so; 0: moving
  uint32_t vin_parts_{0};
  float home_lat_{0};
  float home_lon_{0};
  float home_km_{0};
  uint16_t confirmed_{0};
  Phase phase_{Phase::PHASE_FIND_BUS};
  Kind pending_{Kind::KIND_NONE};
  uint8_t hidden_n_{0};
  uint8_t tries_{0};
  uint8_t list_n_{0};
  uint8_t value_at_{0};
  bool near_home_{false};
  bool driving_{false};
  bool monitoring_{false};
  bool bus_known_{false};
  bool broadcasts_{false};
  bool asked_{false};
  bool asked_other_bus_{false};
};

}  // namespace obdbench
