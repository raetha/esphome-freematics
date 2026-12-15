#include "freematics_link.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <esp_mac.h>

#ifdef USE_FREEMATICS_OBD
#include <esp_attr.h>
#include <esp_system.h>
#endif

namespace esphome::freematics_link {

static const char *const TAG = "freematics_link";

#ifdef USE_FREEMATICS_OBD
// ATSP<n>: send_() writes the digit in place, from obd_protocol_
static char obd_protocol_text[] = "ATSP6\r";
#endif

// Timing uses the loop's start time, as ESPHome asks of components.
static uint32_t now_ms() { return App.get_loop_component_start_time(); }

static const char *command_text(Command cmd) {
  switch (cmd) {
    case Command::IDENTIFY:
      return "ATI\r";
    case Command::BATTERY:
      return "ATRV\r";
    case Command::GNSS_ON:
      return "ATGPSON\r";
    case Command::GNSS_READ:
      return "ATGPS\r";
    case Command::GNSS_OFF:
      return "ATGPSOFF\r";
    case Command::LOW_POWER:
      return "ATLP\r";
#ifdef USE_FREEMATICS_OBD
    case Command::OBD_ECHO_OFF:
      return "ATE0\r";
    case Command::OBD_RESET:
      return "ATZ\r";
    case Command::OBD_PROTOCOL:
      return obd_protocol_text;
#endif
#ifdef USE_FREEMATICS_OBD
    case Command::OBD_HEADERS_OFF:
      return "ATH0\r";
    case Command::OBD_HEADERS_ON:
      return "ATH1\r";
    case Command::OBD_STATUS_MODULES:
      return "0101\r";
    case Command::OBD_CODES_MODULES:
      return "03\r";
    case Command::OBD_STATUS:
      return "0101\r";
    case Command::OBD_FUEL:
      return "012F\r";
    case Command::OBD_HYBRID:
      return "015B\r";
    case Command::OBD_ODOMETER:
      return "01A6\r";
    case Command::OBD_CODES:
      return "03\r";
    case Command::OBD_PENDING:
      return "07\r";
    case Command::OBD_VIN:
      return "0902\r";
    case Command::OBD_SPEED:
      return "010D\r";
    case Command::OBD_MODULE_VOLTAGE:
      return "0142\r";
    case Command::OBD_SUPPORTED:
      return "0100\r";  // send_() picks the list
#endif
    default:
      return "";
  }
}

// For logs: the command without its "\r".
#ifdef USE_FREEMATICS_OBD
static const char *obd_protocol_name(uint8_t protocol) {
  switch (protocol) {
    case 7:
      return "29-bit IDs, 500 kbit/s";
    case 8:
      return "29-bit IDs, 250 kbit/s";
    case 9:
      return "11-bit IDs, 250 kbit/s";
    default:
      return "11-bit IDs, 500 kbit/s";
  }
}
#endif

static int command_len(Command cmd) { return std::max<int>(0, static_cast<int>(strlen(command_text(cmd))) - 1); }

// How long to wait for a reply: the library's own timeouts, with room to spare.
static uint32_t command_timeout(Command cmd) {
#ifdef USE_FREEMATICS_OBD
  // Requests to the car: the library allows OBD_TIMEOUT_LONG for a long answer
  if (cmd >= Command::OBD_HEADERS_OFF)
    return 3000;
#endif
#ifdef USE_FREEMATICS_OBD
  if (cmd == Command::OBD_RESET)
    return 2000;  // a reset answers once it's done
#endif
  return cmd == Command::GNSS_READ ? 300 : 1000;
}

void FreematicsLink::enter_standby() {
  if (this->state_ == State::STANDBY_GNSS_OFF || this->state_ == State::STANDBY_LOW_POWER ||
      this->state_ == State::STANDBY)
    return;
#ifdef USE_FREEMATICS_OBD
  this->obd_pass_ = ObdStep::OBD_STEP_IDLE;
#endif
  ESP_LOGI(TAG, "Standby: GNSS off, co-processor to low power");
  this->state_ = State::STANDBY_GNSS_OFF;
}

const char *FreematicsLink::device_id() {
  if (this->device_id_[0] == '\0') {
    uint8_t mac[6]{};
    esp_efuse_mac_get_default(mac);
    ::freematics::freematics_device_id(mac, this->device_id_);
  }
  return this->device_id_;
}

float FreematicsLink::battery_offset() {
  if (!this->offset_loaded_) {
    this->offset_loaded_ = true;
    this->offset_pref_ = global_preferences->make_preference<float>(fnv1_hash("freematics_link_battery_offset"));
    float saved;
    if (this->offset_pref_.load(&saved) && std::isfinite(saved)) {
      this->battery_offset_ = saved;
      this->saved_offset_ = saved;
    }
    this->offset_source_pref_ =
        global_preferences->make_preference<uint8_t>(fnv1_hash("freematics_link_battery_offset_source"));
    uint8_t source;
    // Before the co-processor could set it, only the car did
    this->offset_from_car_ = this->offset_source_pref_.load(&source) ? source == 1 : this->battery_offset_ != 0.0f;
  }
  return this->battery_offset_;
}

// The difference between a reference (the car's reading, or the
// co-processor's) and the dongle's own, learned slowly within sane limits.
void FreematicsLink::learn_offset_(float reference, bool from_car) {
  if (!from_car && this->offset_from_car_)
    return;  // the car's figure stands
  float adc = this->corrected_voltage_ != nullptr ? this->corrected_voltage_->state - this->battery_offset() : NAN;
  // A car's 12 V system, and a dongle reading within 1.5 V of it
  if (std::isnan(adc) || std::isnan(reference) || reference < 10.5f || reference > 16.0f)
    return;
  float diff = reference - adc;
  if (diff < -1.0f || diff > 1.5f) {
    ESP_LOGW(TAG, "Battery voltage: the dongle reads %.2f V off the %s: not used to correct it", diff,
             from_car ? LOG_STR_LITERAL("car") : LOG_STR_LITERAL("co-processor"));
    return;
  }
  bool first = from_car != this->offset_from_car_ || this->battery_offset_ == 0.0f;
  float offset = first ? diff : this->battery_offset_ + 0.25f * (diff - this->battery_offset_);
  this->battery_offset_ = offset;
  // Flash only for a change worth keeping: readings come every few minutes
  if (first || std::fabs(offset - this->saved_offset_) >= 0.05f) {
    this->offset_pref_.save(&offset);
    this->saved_offset_ = offset;
    if (from_car != this->offset_from_car_) {
      this->offset_from_car_ = from_car;
      uint8_t source = from_car ? 1 : 0;
      this->offset_source_pref_.save(&source);
    }
    ESP_LOGI(TAG, "Battery voltage: the dongle's reading corrected by %+.2f V (from the %s's)", offset,
             from_car ? LOG_STR_LITERAL("car") : LOG_STR_LITERAL("co-processor"));
  }
}

void FreematicsLink::setup() {
  // In every log, the card's included, so it's clear which code a log came from.
  ESP_LOGI(TAG, "Firmware from raetha/esphome-freematics %s", this->source_);
#ifdef USE_FREEMATICS_OBD
  this->obd_voltage_->add_on_state_callback([this](float volts) {
    if (volts >= this->obd_on_voltage_)
      this->obd_seen_on_ = true;
  });
#endif
#ifdef USE_TEXT_SENSOR
  if (this->device_id_sensor_ != nullptr)
    this->device_id_sensor_->publish_state(this->device_id());
#endif
  // The library resets co-processors from version 14 on with this pin; holding
  // it low briefly is harmless for older ones, which ignore it. After a
  // software restart (an update, a restart, a crash) the co-processor kept
  // running and wasn't sent to low power: it's only asked who it is, and reset
  // only if it doesn't answer, so the car's bus side isn't reset while the car
  // may be on. After power-on or deep sleep it's reset (that's what wakes it).
  switch (esp_reset_reason()) {
    case ESP_RST_SW:
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      this->reset_skipped_ = true;
      break;
    default:
      break;
  }
  if (this->reset_pin_ != nullptr) {
    this->reset_pin_->setup();
    this->reset_pin_->digital_write(this->reset_skipped_);
  }
  this->state_ = this->reset_skipped_ ? State::IDENTIFYING : State::RESETTING;
  this->state_since_ = now_ms();
#ifdef USE_FREEMATICS_OBD
  this->obd_pref_ = global_preferences->make_preference<ObdCar>(fnv1_hash("freematics_link_obd_car"));
  if (!this->obd_pref_.load(&this->obd_car_))
    this->obd_car_ = ObdCar{};
  if (FREEMATICS_OBD_PROTOCOL != 0) {
    this->obd_found_ = true;  // set, not asked for
  } else if (this->obd_car_.protocol == 6 || this->obd_car_.protocol == 7) {
    this->obd_protocol_ = this->obd_car_.protocol;  // asked first: one request, most times
  }
  // Moving a dongle to another car takes unplugging it: after a power-on, the
  // first pass asks which car this is
  this->obd_vin_check_ = esp_reset_reason() == ESP_RST_POWERON || this->obd_car_.list_count == 0;
#ifdef USE_TEXT_SENSOR
  if (this->vin_ != nullptr && this->obd_car_.vin[0] != '\0' && !this->obd_vin_check_)
    this->vin_->publish_state(this->obd_car_.vin);
#endif
#endif
}

void FreematicsLink::dump_config() {
  ESP_LOGCONFIG(
      TAG,
      "Freematics co-processor link:\n"
      "  Firmware from raetha/esphome-freematics %s\n"
      "  Device ID (as Freematics' firmware gave it): %s\n"
      "  GNSS read every %" PRIu32 " ms (0: off)\n"
      "  Battery voltage read every %" PRIu32 " ms (0: off)\n"
      "  Sends only ATI, ATRV, ATGPSON, ATGPS, and ATGPSOFF and ATLP before sleeping: nothing reaches the vehicle bus",
      this->source_, this->device_id(), this->gnss_interval_, this->battery_interval_);
#ifdef USE_FREEMATICS_OBD
  ESP_LOGCONFIG(TAG, "  OBD bus: %s%s", obd_protocol_name(this->obd_protocol_),
                FREEMATICS_OBD_PROTOCOL != 0
                    ? LOG_STR_LITERAL(" (set)")
                    : LOG_STR_LITERAL(" (auto: found by asking 0100 on 11-, then 29-bit IDs)"));
#endif
  LOG_PIN("  Reset pin: ", this->reset_pin_);
  // Shown whenever a log viewer connects, so it says how the link is doing now.
  if (this->version_number_ != 0) {
    ESP_LOGCONFIG(TAG, "  Co-processor version: %d.%d", this->version_number_ / 10, this->version_number_ % 10);
  } else {
    ESP_LOGCONFIG(TAG, "  Co-processor version: not identified");
  }
  ESP_LOGCONFIG(TAG,
                "  Bytes received since boot: %" PRIu32 "\n"
                "  GNSS replies: %" PRIu32 ", missed in a row: %u\n"
                "  GNSS restarted after %" PRIu32 " min without a fix: %u times",
                this->rx_total_, this->gnss_replies_, this->gnss_misses_, this->gnss_restart_ / 60000,
                this->gnss_restarts_);
  if (this->fix_now_) {
    // No coordinates: logs are meant to be safe to post
    ESP_LOGCONFIG(TAG, "  GNSS fix: %u satellites, HDOP %.1f", this->last_fix_.satellites,
                  this->last_fix_.hdop / 10.0f);
  } else {
    ESP_LOGCONFIG(TAG, "  GNSS fix: none");
  }
}

void FreematicsLink::send_(Command cmd) {
  this->rx_len_ = 0;
#ifdef USE_FREEMATICS_OBD
  if (cmd == Command::OBD_PROTOCOL)
    obd_protocol_text[4] = static_cast<char>('0' + this->obd_protocol_);
#endif
#ifdef USE_FREEMATICS_OBD
  if (cmd == Command::OBD_SUPPORTED) {
    // 0100, 0120 ... 01A0: the list after the last one read
    static constexpr char HEX[] = "0123456789ABCDEF";
    uint8_t base = static_cast<uint8_t>(this->obd_list_ * 0x20);
    char text[] = {'0', '1', HEX[base >> 4], HEX[base & 0xF], '\r', '\0'};
    this->write_str(text);
    this->pending_ = cmd;
    this->sent_at_ = now_ms();
    return;
  }
#endif
  this->write_str(command_text(cmd));
  this->pending_ = cmd;
  this->sent_at_ = now_ms();
}

void FreematicsLink::loop() {
  uint32_t now = now_ms();

  // Collect what the co-processor sent, up to the "\r>" that ends a reply.
  while (this->available() > 0) {
    uint8_t c;
    if (!this->read_byte(&c))
      break;
    this->rx_total_++;
    if (this->rx_len_ < sizeof(this->rx_) - 1)
      this->rx_[this->rx_len_++] = static_cast<char>(c);
    this->rx_[this->rx_len_] = '\0';
    int end = ::freematics::reply_end(this->rx_, this->rx_len_);
    if (end >= 0) {
      this->rx_[end] = '\0';
      Command cmd = this->pending_;
      this->pending_ = Command::NONE;
      if (cmd == Command::GNSS_READ) {
        this->gnss_misses_ = 0;
        this->gnss_replies_++;
        ESP_LOGV(TAG, "GNSS: %s", this->rx_);  // every couple of seconds: verbose only
#ifdef USE_FREEMATICS_OBD
      } else if (cmd >= Command::OBD_HEADERS_OFF) {
        if (cmd == Command::OBD_SUPPORTED) {
          ESP_LOGD(TAG, "OBD: 01%02X answered: %s", this->obd_list_ * 0x20, this->rx_);
        } else {
          ESP_LOGD(TAG, "OBD: %.*s answered: %s", command_len(cmd), command_text(cmd), this->rx_);
        }
#endif
#ifdef USE_FREEMATICS_OBD
      } else if (cmd >= Command::OBD_ECHO_OFF) {
        ESP_LOGI(TAG, "OBD: reply to %.*s: %s", command_len(cmd), command_text(cmd), this->rx_);
#endif
      } else {
        ESP_LOGD(TAG, "Reply to %.*s: %s", command_len(cmd), command_text(cmd), this->rx_);
      }
      this->handle_reply_(cmd, this->rx_);
      this->rx_len_ = 0;
    }
  }

  if (this->pending_ != Command::NONE) {
    if (now - this->sent_at_ < command_timeout(this->pending_))
      return;
#ifdef USE_FREEMATICS_OBD
    if (this->obd_pass_ != ObdStep::OBD_STEP_IDLE && this->pending_ >= Command::OBD_ECHO_OFF) {
      this->rx_[this->rx_len_] = '\0';
      this->pending_ = Command::NONE;
      this->obd_stop_("no answer", this->rx_);
      this->rx_len_ = 0;
      return;
    }
#endif
    this->log_no_reply_();
    this->pending_ = Command::NONE;
    this->rx_len_ = 0;
  }

  switch (this->state_) {
    case State::RESETTING:
#ifdef USE_FREEMATICS_OBD
      this->obd_ready_ = false;  // a reset clears the co-processor's OBD settings
#endif
      if (this->reset_pin_ != nullptr && now - this->state_since_ >= 50)
        this->reset_pin_->digital_write(true);
      if (now - this->state_since_ >= 1000) {  // give the co-processor time to start
        // What arrived while it was in reset or starting is noise, not a reply.
        uint8_t c;
        while (this->available() > 0 && this->read_byte(&c)) {
        }
        this->rx_len_ = 0;
        this->state_ = State::IDENTIFYING;
        this->state_since_ = now;
      }
      return;
    case State::IDENTIFYING:
      if (!this->identified_ && this->identify_tries_ >= 3 && this->reset_skipped_) {
        ESP_LOGW(TAG, "The co-processor didn't answer after the restart; resetting it");
        this->reset_skipped_ = false;
        this->identify_tries_ = 0;
        if (this->reset_pin_ != nullptr)
          this->reset_pin_->digital_write(false);
        this->state_ = State::RESETTING;
        this->state_since_ = now;
        return;
      }
      if (this->identified_ || this->identify_tries_ >= 3) {
        if (!this->identified_)
          ESP_LOGW(TAG, "The co-processor didn't identify itself; carrying on");
        this->state_ = this->gnss_interval_ != 0 ? State::GNSS_STARTING : State::RUNNING;
        return;
      }
      this->identify_tries_++;
      this->send_(Command::IDENTIFY);
      return;
    case State::GNSS_STARTING:
      this->send_(Command::GNSS_ON);
      this->gnss_since_ = now;
      this->state_ = State::RUNNING;
      return;
    case State::GNSS_RESTARTING:
      this->send_(Command::GNSS_OFF);
      this->state_ = State::GNSS_STARTING;
      return;
    case State::RUNNING:
      break;
    case State::STANDBY_GNSS_OFF:
      this->send_(Command::GNSS_OFF);
      this->state_ = State::STANDBY_LOW_POWER;
      return;
    case State::STANDBY_LOW_POWER:
      this->send_(Command::LOW_POWER);
      this->state_ = State::STANDBY;
      return;
    case State::STANDBY:
      return;
  }

#ifdef USE_FREEMATICS_OBD
  // A request goes out between GNSS reads, at least a second after the last answer
  if (this->obd_pass_ != ObdStep::OBD_STEP_IDLE && now - this->obd_next_at_ < 0x80000000u) {
    this->obd_send_next_();
    return;
  }
#endif
  if (this->gnss_interval_ != 0 && this->gnss_restart_ != 0 && now - this->gnss_since_ >= this->gnss_restart_) {
    // Indoors this happens every gnss_restart without harm; outdoors it
    // recovers a receiver that stopped producing fixes.
    this->gnss_restarts_++;
    ESP_LOGW(TAG, "No GNSS fix for %" PRIu32 " min: switching the GNSS off and on again", this->gnss_restart_ / 60000);
    this->state_ = State::GNSS_RESTARTING;
    return;
  }
  if (this->gnss_interval_ != 0 && now - this->last_gnss_ >= this->gnss_interval_) {
    this->last_gnss_ = now;
    this->send_(Command::GNSS_READ);
    return;
  }
  if (this->battery_interval_ != 0 && now - this->last_battery_ >= this->battery_interval_) {
    this->last_battery_ = now;
    this->send_(Command::BATTERY);
  }
}

// A missing reply says a lot on the bench: whether anything at all came back
// (nothing: power, reset or wiring; bytes without the "\r>" prompt: the wrong
// baud rate or a different firmware). GNSS reads are polled, so only every
// 30th miss in a row is logged.
void FreematicsLink::log_no_reply_() {
  if (this->pending_ == Command::GNSS_READ && this->gnss_misses_++ % 30 != 0)
    return;
  // ATLP answers "OK" and goes to sleep before its prompt; sometimes it says
  // nothing at all. Neither is a fault: the ESP32 sleeps next anyway.
  if (this->pending_ == Command::LOW_POWER) {
    ESP_LOGD(TAG, "Co-processor in low power%s",
             this->rx_len_ >= 2 && this->rx_[0] == 'O' && this->rx_[1] == 'K' ? "" : " (no answer)");
    return;
  }
  char hex[3 * 16 + 1] = {};
  size_t n = std::min<size_t>(this->rx_len_, 16);
  for (size_t i = 0; i < n; i++)
    snprintf(hex + 3 * i, 4, "%02X ", static_cast<uint8_t>(this->rx_[i]));
  // A second after its reset the co-processor isn't always ready: on both
  // dongles it answered the first ATI with a couple of stray bytes at every
  // boot, then the retry properly. Only a second miss is worth a warning.
  if (this->pending_ == Command::IDENTIFY && this->identify_tries_ == 1) {
    ESP_LOGD(TAG, "No full reply to the first ATI after the reset (%u bytes, starting %s); asking again",
             static_cast<unsigned>(this->rx_len_), hex);
    return;
  }
  if (this->rx_len_ == 0) {
    ESP_LOGW(TAG, "No reply to %.*s (%" PRIu32 " bytes received since boot)", command_len(this->pending_),
             command_text(this->pending_), this->rx_total_);
  } else {
    ESP_LOGW(TAG, "Incomplete reply to %.*s: %u bytes, starting %s", command_len(this->pending_),
             command_text(this->pending_), (unsigned) this->rx_len_, hex);
  }
}

void FreematicsLink::handle_reply_(Command cmd, const char *reply) {
  switch (cmd) {
    case Command::IDENTIFY: {
      int version = ::freematics::parse_version(reply);
      this->identified_ = version != 0;
      if (version == this->version_number_)
        break;  // the same co-processor again, after a reset
      this->version_number_ = version;
      ESP_LOGI(TAG, "Co-processor: %s (version %d)", reply, this->version_number_);
#ifdef USE_TEXT_SENSOR
      if (this->version_ != nullptr && this->version_number_ != 0) {
        char buf[24];  // room for any int, so GCC sees nothing to truncate
        snprintf(buf, sizeof(buf), "%d.%d", this->version_number_ / 10, this->version_number_ % 10);
        this->version_->publish_state(buf);
      }
#endif
      break;
    }
    case Command::BATTERY: {
      float volts = ::freematics::parse_number(reply);
      this->coproc_volts_ = volts;
      // Its reading on its own (not the one an OBD reading compares with the car's)
#ifdef USE_FREEMATICS_OBD
      if (this->obd_pass_ == ObdStep::OBD_STEP_IDLE)
#endif
      {
        ESP_LOGD(TAG, "Battery voltage: the co-processor reads %.2f V, the dongle %.2f V", volts,
                 this->corrected_voltage_ != nullptr ? this->corrected_voltage_->state : NAN);
        this->learn_offset_(volts, false);
      }
#ifdef USE_SENSOR
      if (this->battery_voltage_ != nullptr && !std::isnan(volts))
        this->battery_voltage_->publish_state(volts);
#endif
      break;
    }
    case Command::GNSS_READ:
      this->handle_fix_(reply);
      break;
    default:
#ifdef USE_FREEMATICS_OBD
      if (this->obd_pass_ != ObdStep::OBD_STEP_IDLE && cmd >= Command::OBD_ECHO_OFF)
        this->obd_answer_(cmd, reply);
#endif
      break;
  }
}

void FreematicsLink::handle_fix_(const char *reply) {
  Fix fix{};
  bool good = ::freematics::parse_gnifo(reply, &fix);
  if (good && this->has_fix_ && !::freematics::plausible_jump(this->last_fix_, fix)) {
    ESP_LOGD(TAG, "Ignoring a fix that jumped from the last one");
    good = false;
  }
#ifdef USE_BINARY_SENSOR
  if (this->fix_ != nullptr)
    this->fix_->publish_state(good);
#endif
  // A weak sky (a garage) drops the fix for a reply or two at a time: only a
  // loss that lasts FIX_LOST_LOG is news; shorter ones are debug lines.
  uint32_t now = now_ms();
  if (good != this->fix_now_) {
    if (good && !this->has_fix_) {
      // How long the first fix took is what placement and radio tests compare
      ESP_LOGI(TAG, "GNSS fix: %u satellites (the first, %" PRIu32 " s after start)", fix.satellites, now / 1000);
    } else if (good && this->fix_loss_logged_) {
      ESP_LOGI(TAG, "GNSS fix: %u satellites (after %" PRIu32 " s without)", fix.satellites,
               (now - this->fix_lost_at_) / 1000);
    } else if (good) {
      ESP_LOGD(TAG, "GNSS fix back: %u satellites", fix.satellites);
    } else {
      ESP_LOGD(TAG, "GNSS fix lost for now");
      this->fix_lost_at_ = now;
    }
    this->fix_now_ = good;
    this->fix_loss_logged_ = false;
  } else if (!good && this->has_fix_ && !this->fix_loss_logged_ && now - this->fix_lost_at_ >= FIX_LOST_LOG) {
    ESP_LOGI(TAG, "GNSS fix lost (%" PRIu32 " s without one)", FIX_LOST_LOG / 1000);
    this->fix_loss_logged_ = true;
  }
  if (!good)
    return;
  this->has_fix_ = true;
  this->last_fix_ = fix;
  this->gnss_since_ = now_ms();
#ifdef USE_SENSOR
  if (this->latitude_ != nullptr)
    this->latitude_->publish_state(fix.latitude);
  if (this->longitude_ != nullptr)
    this->longitude_->publish_state(fix.longitude);
  if (this->altitude_ != nullptr)
    this->altitude_->publish_state(fix.altitude_m);
  if (this->speed_ != nullptr)
    this->speed_->publish_state(fix.speed_kmh);
  if (this->course_ != nullptr)
    this->course_->publish_state(fix.course_deg);
  if (this->satellites_ != nullptr)
    this->satellites_->publish_state(fix.satellites);
  if (this->hdop_ != nullptr)
    this->hdop_->publish_state(fix.hdop);
#endif
  this->fix_trigger_.trigger(fix);
}

#ifdef USE_FREEMATICS_OBD
// Whether the car may be asked now (quiet: say why not only at debug level).
bool FreematicsLink::obd_can_ask_(bool quiet) {
  if (this->obd_pass_ != ObdStep::OBD_STEP_IDLE)
    return false;
  if (this->obd_stopped_) {
    if (!quiet)
      ESP_LOGI(TAG, "OBD: not asking the car: an earlier answer was an error (until the next trip)");
    return false;
  }
  float volts = this->obd_voltage_ != nullptr ? this->obd_voltage_->state : NAN;
  if (std::isnan(volts)) {
    if (!quiet)
      ESP_LOGI(TAG, "OBD: not asking the car: no 12 V reading yet");
    return false;
  }
  if (volts < this->obd_min_voltage_) {
    // On USB there's no car to answer: say why once, then stay quiet
    if (!this->obd_usb_logged_)
      ESP_LOGI(TAG, "OBD: not asking: the dongle is powered over USB (%.1f V), not the OBD port", volts);
    this->obd_usb_logged_ = true;
    return false;
  }
  if (!this->obd_seen_on_) {
    // Moving with the car off (towed, or pushed): its modules may be asleep
    if (!this->obd_off_logged_) {
      ESP_LOGI(TAG, "OBD: not asking: the 12 V hasn't reached %.1f V this trip, so the car isn't on (towed?)",
               this->obd_on_voltage_);
    }
    this->obd_off_logged_ = true;
    return false;
  }
  if (this->state_ != State::RUNNING && this->state_ != State::GNSS_STARTING &&
      this->state_ != State::GNSS_RESTARTING) {
    if (!quiet)
      ESP_LOGI(TAG, "OBD: not asking: the co-processor link isn't running (starting or in standby)");
    return false;
  }
  return true;
}

void FreematicsLink::obd_read(bool pending) {
  if (pending)
    this->obd_pending_due_ = true;
  if (!this->obd_can_ask_(false))
    return;
  ESP_LOGI(TAG, "OBD: reading the car's values (%.1f V)", this->obd_voltage_->state);
  this->obd_checking_ = false;
  this->obd_pass_ = ObdStep::OBD_STEP_RESET;
  this->obd_next_at_ = now_ms();
}

// The car's reading against the dongle's and the co-processor's, all three
// logged; the car's is what the dongle's reading is corrected by.
void FreematicsLink::compare_voltage_(float car) {
  float shown = this->corrected_voltage_ != nullptr ? this->corrected_voltage_->state : NAN;
  ESP_LOGI(TAG,
           "OBD: battery voltage: the car reads %.2f V, the dongle %.2f V (%.2f V before its correction), the "
           "co-processor %.2f V",
           car, shown, shown - this->battery_offset(), this->coproc_volts_);
  this->learn_offset_(car, true);
}

void FreematicsLink::obd_allow_again() {
  this->obd_seen_on_ = false;
  this->obd_off_logged_ = false;
  if (!this->obd_stopped_)
    return;
  this->obd_stopped_ = false;
  // Its set-up runs again first
  this->obd_ready_ = false;
  ESP_LOGI(TAG, "OBD: requests allowed again (an error answer stopped them during the last trip)");
}

bool FreematicsLink::obd_check() {
  // Only a car already found on its bus, whose values are known: a check
  // never searches for the bus
  if (!this->obd_found_ || this->obd_car_.list_count == 0 || !this->obd_can_ask_(true))
    return false;
  this->obd_check_.answered = false;
  this->obd_check_.speed_kmh = NAN;
  this->obd_check_.energy_percent = NAN;
  this->obd_checking_ = true;
  this->obd_pass_ = ObdStep::OBD_STEP_RESET;
  this->obd_next_at_ = now_ms();
  return true;
}

void FreematicsLink::obd_check_done_() {
  this->obd_checking_ = false;
  this->obd_pass_ = ObdStep::OBD_STEP_IDLE;
  this->obd_check_.count++;
  ESP_LOGI(TAG, "OBD check: speed %.0f km/h, %s %.0f %%: %s", this->obd_check_.speed_kmh,
           ::freematics::obd_pid_supported(this->obd_car_.lists, this->obd_car_.list_count, 0x2F)
               ? LOG_STR_LITERAL("fuel level")
               : LOG_STR_LITERAL("hybrid/EV battery"),
           this->obd_check_.energy_percent,
           this->obd_check_.off() ? LOG_STR_LITERAL("switched off") : LOG_STR_LITERAL("on"));
}

bool FreematicsLink::obd_wants_status_() const {
  bool wants = this->fault_count_ != nullptr;
#ifdef USE_BINARY_SENSOR
  wants = wants || this->check_engine_ != nullptr;
#endif
#ifdef USE_TEXT_SENSOR
  wants = wants || this->fault_codes_ != nullptr;
#endif
  return wants;
}

// Sends the pass's next command, skipping steps with nothing to ask.
void FreematicsLink::obd_send_next_() {
  const uint32_t *lists = this->obd_car_.lists;
  uint8_t count = this->obd_car_.list_count;
  while (true) {
    // Headers left on by a pass cut short: off first, or answers don't parse
    if (this->obd_headers_on_ && this->obd_pass_ != ObdStep::OBD_STEP_IDLE &&
        this->obd_pass_ != ObdStep::OBD_STEP_MODULES_STATUS && this->obd_pass_ != ObdStep::OBD_STEP_MODULES_CODES &&
        this->obd_pass_ != ObdStep::OBD_STEP_MODULES_OFF) {
      this->send_(Command::OBD_HEADERS_OFF);
      return;
    }
    switch (this->obd_pass_) {
      case ObdStep::OBD_STEP_IDLE:
        return;
      case ObdStep::OBD_STEP_RESET:
        this->obd_tries_ = 0;
        if (this->obd_ready_) {
          this->obd_pass_ = ObdStep::OBD_STEP_PROBE;
          continue;
        }
        this->obd_pass_ = ObdStep::OBD_STEP_ECHO;
        this->send_(Command::OBD_RESET);
        return;
      case ObdStep::OBD_STEP_ECHO:
        this->obd_pass_ = ObdStep::OBD_STEP_HEADERS;
        this->send_(Command::OBD_ECHO_OFF);
        return;
      case ObdStep::OBD_STEP_HEADERS:
        this->obd_pass_ = ObdStep::OBD_STEP_PROTOCOL;
        this->send_(Command::OBD_HEADERS_OFF);
        return;
      case ObdStep::OBD_STEP_PROTOCOL:
        this->obd_pass_ = ObdStep::OBD_STEP_PROBE;
        this->send_(Command::OBD_PROTOCOL);
        return;
      case ObdStep::OBD_STEP_PROBE:
        // auto: once a boot (a wake may be in another car), 0100 says whether
        // the car answers on this format, as ISO 15765-4's own start-up asks
        this->obd_pass_ = this->obd_checking_ ? ObdStep::OBD_STEP_CHECK_SPEED : ObdStep::OBD_STEP_VIN;
        if (this->obd_found_)
          continue;
        this->obd_probing_ = true;
        this->obd_list_ = 0;
        this->send_(Command::OBD_SUPPORTED);
        return;
      case ObdStep::OBD_STEP_VIN:
        this->obd_list_ = 0;
        this->obd_pass_ = ObdStep::OBD_STEP_SUPPORTED;
        if (!this->obd_vin_check_)
          continue;
        this->send_(Command::OBD_VIN);
        return;
      case ObdStep::OBD_STEP_SUPPORTED:
        if (this->obd_car_.list_count != 0) {
          this->obd_pass_ = ObdStep::OBD_STEP_COPROC_VOLTAGE;
          continue;
        }
        this->send_(Command::OBD_SUPPORTED);  // its answer moves on to the next list or STATUS
        return;
      case ObdStep::OBD_STEP_MODULES_STATUS:
        this->obd_pass_ = ObdStep::OBD_STEP_MODULES_CODES;
        this->send_(Command::OBD_STATUS_MODULES);
        return;
      case ObdStep::OBD_STEP_MODULES_CODES:
        this->obd_pass_ = ObdStep::OBD_STEP_MODULES_OFF;
        this->send_(Command::OBD_CODES_MODULES);
        return;
      case ObdStep::OBD_STEP_MODULES_OFF:
        this->obd_pass_ = ObdStep::OBD_STEP_STATUS;
        this->send_(Command::OBD_HEADERS_OFF);
        return;
      case ObdStep::OBD_STEP_STATUS:
        // Once a start: the status and stored codes with each module's address,
        // logged, so a module that keeps a code or the light shows by name
        if (!this->obd_modules_logged_ && this->obd_wants_status_() &&
            ::freematics::obd_pid_supported(lists, count, 0x01)) {
          this->obd_modules_logged_ = true;
          this->obd_pass_ = ObdStep::OBD_STEP_MODULES_STATUS;
          this->send_(Command::OBD_HEADERS_ON);
          return;
        }
        this->obd_pass_ = ObdStep::OBD_STEP_CODES;
        this->obd_stored_faults_ = 0;
        if (!this->obd_wants_status_() || !::freematics::obd_pid_supported(lists, count, 0x01))
          continue;
        this->send_(Command::OBD_STATUS);
        return;
      case ObdStep::OBD_STEP_CODES:
        this->obd_pass_ = ObdStep::OBD_STEP_PENDING;
#ifdef USE_TEXT_SENSOR
        // Also at each trip's first reading whatever the count: a module that
        // keeps a code may not be among those that answer the status request
        if (this->fault_codes_ != nullptr && (this->obd_stored_faults_ != 0 || this->obd_pending_due_)) {
          this->send_(Command::OBD_CODES);
          return;
        }
#endif
        continue;
      case ObdStep::OBD_STEP_PENDING:
        this->obd_pass_ = ObdStep::OBD_STEP_FUEL;
#ifdef USE_TEXT_SENSOR
        if (this->pending_fault_codes_ != nullptr && this->obd_pending_due_) {
          this->send_(Command::OBD_PENDING);
          return;
        }
#endif
        continue;
      case ObdStep::OBD_STEP_FUEL:
        this->obd_pass_ = ObdStep::OBD_STEP_HYBRID;
        if (this->fuel_level_ == nullptr || !::freematics::obd_pid_supported(lists, count, 0x2F))
          continue;
        this->send_(Command::OBD_FUEL);
        return;
      case ObdStep::OBD_STEP_HYBRID:
        this->obd_pass_ = ObdStep::OBD_STEP_ODOMETER;
        if (this->hybrid_ev_battery_ == nullptr || !::freematics::obd_pid_supported(lists, count, 0x5B))
          continue;
        this->send_(Command::OBD_HYBRID);
        return;
      case ObdStep::OBD_STEP_ODOMETER:
        this->obd_pass_ = ObdStep::OBD_STEP_DONE;
        if (this->odometer_ == nullptr || !::freematics::obd_pid_supported(lists, count, 0xA6))
          continue;
        this->send_(Command::OBD_ODOMETER);
        return;
      case ObdStep::OBD_STEP_COPROC_VOLTAGE:
        // First, as a car switched off answers 0 V and then 0 for its other
        // values: the co-processor's own reading (not a bus request), to compare
        this->obd_pass_ = ObdStep::OBD_STEP_MODULE_VOLTAGE;
        if (!::freematics::obd_pid_supported(lists, count, 0x42))
          continue;
        this->coproc_volts_ = NAN;
        this->send_(Command::BATTERY);
        return;
      case ObdStep::OBD_STEP_MODULE_VOLTAGE:
        this->obd_pass_ = ObdStep::OBD_STEP_STATUS;
        if (!::freematics::obd_pid_supported(lists, count, 0x42))
          continue;
        this->send_(Command::OBD_MODULE_VOLTAGE);
        return;
      case ObdStep::OBD_STEP_DONE:
        ESP_LOGI(TAG, "OBD: values read");
        this->obd_pass_ = ObdStep::OBD_STEP_IDLE;
        return;
      case ObdStep::OBD_STEP_CHECK_SPEED:
        this->obd_pass_ = ObdStep::OBD_STEP_CHECK_ENERGY;
        if (!::freematics::obd_pid_supported(lists, count, 0x0D))
          continue;
        this->send_(Command::OBD_SPEED);
        return;
      case ObdStep::OBD_STEP_CHECK_ENERGY:
        this->obd_pass_ = ObdStep::OBD_STEP_CHECK_DONE;
        if (::freematics::obd_pid_supported(lists, count, 0x2F)) {
          this->send_(Command::OBD_FUEL);
        } else if (::freematics::obd_pid_supported(lists, count, 0x5B)) {
          this->send_(Command::OBD_HYBRID);
        } else {
          continue;
        }
        return;
      case ObdStep::OBD_STEP_CHECK_DONE:
        this->obd_check_done_();
        return;
    }
  }
}

void FreematicsLink::obd_stop_(const char *why, const char *reply) {
  // Something unexpected from the car or the co-processor: stop asking until a
  // restart rather than try again on a bus that may not want it
  ESP_LOGW(TAG, "OBD: %s (\"%s\"); no more requests until the next trip", why, reply);
  this->obd_stopped_ = true;
  this->obd_pass_ = ObdStep::OBD_STEP_IDLE;
  if (this->obd_checking_)
    this->obd_check_done_();  // a car that won't answer: as good as off
}

void FreematicsLink::obd_answer_(Command cmd, const char *reply) {
  this->obd_next_at_ = now_ms() + 1000;
  if (cmd <= Command::OBD_HEADERS_ON) {
    // ATZ, ATE0, ATSP<n>, ATH0, ATH1: set-up, answered by the co-processor
    // itself (ATZ with its name, the others "OK")
    if (cmd == Command::OBD_HEADERS_ON && std::strstr(reply, "OK") == nullptr) {
      // Only for the log: without it, the pass goes on as usual
      ESP_LOGI(TAG, "OBD: the co-processor doesn't give module addresses (%s); not logging them", reply);
      this->obd_pass_ = ObdStep::OBD_STEP_STATUS;
      this->obd_next_at_ = now_ms();
      return;
    }
    if (cmd != Command::OBD_RESET && std::strstr(reply, "OK") == nullptr) {
      this->obd_stop_("the co-processor refused its OBD set-up", reply);
      return;
    }
    if (cmd == Command::OBD_HEADERS_ON || cmd == Command::OBD_HEADERS_OFF)
      this->obd_headers_on_ = cmd == Command::OBD_HEADERS_ON;
    // ATZ also turns headers off
    if (cmd == Command::OBD_RESET)
      this->obd_headers_on_ = false;
    // ATZ resets only the OBD side: the GNSS keeps its fix (Freematics'
    // telelogger sends it mid-drive and never restarts the GNSS after)
    if (cmd == Command::OBD_PROTOCOL)
      this->obd_ready_ = true;
    this->obd_next_at_ = now_ms();
    return;
  }
  if (cmd == Command::OBD_STATUS_MODULES || cmd == Command::OBD_CODES_MODULES) {
    // Logged as they came, each module's answer behind its CAN ID; not parsed
    ESP_LOGI(TAG, "OBD: %s by module (CAN ID, then the answer): %s",
             cmd == Command::OBD_STATUS_MODULES ? LOG_STR_LITERAL("status") : LOG_STR_LITERAL("stored codes"), reply);
    return;
  }
  ::freematics::ObdMessages &msgs = this->obd_msgs_;
  ::freematics::ObdReply kind = ::freematics::parse_obd_reply(reply, &msgs);
  if (kind == ::freematics::ObdReply::OBD_REPLY_ERROR) {
    this->obd_stop_("error answer", reply);
    return;
  }
  bool none = kind == ::freematics::ObdReply::OBD_REPLY_NO_DATA;
  if (this->obd_checking_) {
    // Kept for the trip tracker, not published: a car just switched off answers 0
    uint8_t pid = cmd == Command::OBD_SPEED ? 0x0D : cmd == Command::OBD_FUEL ? 0x2F : 0x5B;
    uint8_t len = 0;
    const uint8_t *d = none ? nullptr : ::freematics::obd_pid_data(msgs, pid, &len);
    if (d != nullptr && len >= 1) {
      this->obd_check_.answered = true;
      if (pid == 0x0D) {
        // 255 km/h is what the Volvo answers once switched off: not a speed
        if (d[0] != 0xFF)
          this->obd_check_.speed_kmh = d[0];
      } else {
        this->obd_check_.energy_percent = d[0] * 100.0f / 255.0f;
      }
    }
    return;
  }
  switch (cmd) {
    case Command::OBD_VIN: {
      this->obd_vin_check_ = false;
      char vin[18];
      if (none || !::freematics::obd_vin(msgs, vin)) {
        // Without a VIN there's no telling the car: read its lists again
        ESP_LOGI(TAG, "OBD: no VIN from this car; reading which values it has");
        this->obd_car_.list_count = 0;
        break;
      }
      uint32_t hash = fnv1_hash(vin);
      if (this->obd_car_.list_count != 0 && hash != this->obd_car_.vin_hash) {
        ESP_LOGI(TAG, "OBD: a different car (VIN %s); reading which values it has", vin);
        this->obd_car_.list_count = 0;
      } else {
        ESP_LOGI(TAG, "OBD: VIN %s", vin);
      }
      this->obd_car_.vin_hash = hash;
      std::memcpy(this->obd_car_.vin, vin, sizeof(vin));
#ifdef USE_TEXT_SENSOR
      if (this->vin_ != nullptr)
        this->vin_->publish_state(vin);
#endif
      break;
    }
    case Command::OBD_SUPPORTED: {
      uint32_t bits = 0;
      uint8_t base = static_cast<uint8_t>(this->obd_list_ * 0x20);
      if (this->obd_probing_) {
        this->obd_probing_ = false;
        if (!none && ::freematics::obd_supported(msgs, 0, &bits)) {
          this->obd_found_ = true;
          ESP_LOGI(TAG, "OBD: the car answers on %s", obd_protocol_name(this->obd_protocol_));
          if (this->obd_car_.protocol != this->obd_protocol_) {
            this->obd_car_.protocol = this->obd_protocol_;
            this->obd_pref_.save(&this->obd_car_);
          }
          break;
        }
        // The other 500 kbit/s format: same bit rate, so a request the car
        // doesn't use is ignored, not an error on its bus
        if (++this->obd_tries_ < 2) {
          uint8_t other = this->obd_protocol_ == 6 ? 7 : 6;
          ESP_LOGI(TAG, "OBD: no answer on %s; trying %s", obd_protocol_name(this->obd_protocol_),
                   obd_protocol_name(other));
          this->obd_protocol_ = other;
          this->obd_pass_ = ObdStep::OBD_STEP_PROTOCOL;
          break;
        }
        ESP_LOGW(TAG,
                 "OBD: the car didn't answer 0100 on 11- or 29-bit IDs at 500 kbit/s (\"%s\"): is its ignition on? "
                 "Nothing more asked this time (a 250 kbit/s car needs obd_protocol set)",
                 reply);
        this->obd_pass_ = ObdStep::OBD_STEP_IDLE;
        return;
      }
      if (none || !::freematics::obd_supported(msgs, base, &bits)) {
        if (this->obd_list_ == 0) {
          // Silence, not an error: the car's diagnostics may be asleep (a remote start, the ignition off)
          ESP_LOGW(TAG, "OBD: the car didn't answer 0100 (\"%s\"): is its ignition on? Nothing more asked this time",
                   reply);
          this->obd_pass_ = ObdStep::OBD_STEP_IDLE;
          return;
        }
        bits = 0;
      }
      this->obd_car_.lists[this->obd_list_] = bits;
      // Bit 0 says whether the next list exists
      if ((bits & 1) != 0 && this->obd_list_ + 1 < OBD_LISTS) {
        this->obd_list_++;
        break;
      }
      this->obd_car_.list_count = static_cast<uint8_t>(this->obd_list_ + 1);
      for (uint8_t i = this->obd_list_ + 1; i < OBD_LISTS; i++)
        this->obd_car_.lists[i] = 0;
      this->obd_pref_.save(&this->obd_car_);
      ESP_LOGI(TAG,
               "OBD: the car answers fuel level %s, hybrid/EV battery %s, odometer %s, check engine status %s "
               "(lists %08" PRIX32 " %08" PRIX32 " %08" PRIX32 " %08" PRIX32 " %08" PRIX32 " %08" PRIX32 ")",
               YESNO(::freematics::obd_pid_supported(this->obd_car_.lists, this->obd_car_.list_count, 0x2F)),
               YESNO(::freematics::obd_pid_supported(this->obd_car_.lists, this->obd_car_.list_count, 0x5B)),
               YESNO(::freematics::obd_pid_supported(this->obd_car_.lists, this->obd_car_.list_count, 0xA6)),
               YESNO(::freematics::obd_pid_supported(this->obd_car_.lists, this->obd_car_.list_count, 0x01)),
               this->obd_car_.lists[0], this->obd_car_.lists[1], this->obd_car_.lists[2], this->obd_car_.lists[3],
               this->obd_car_.lists[4], this->obd_car_.lists[5]);
      this->obd_pass_ = ObdStep::OBD_STEP_COPROC_VOLTAGE;
      break;
    }
    case Command::OBD_STATUS: {
      bool mil = false;
      uint8_t faults = 0;
      if (none || !::freematics::obd_status(msgs, &mil, &faults))
        break;
      this->obd_stored_faults_ = faults;
      ESP_LOGI(TAG, "OBD: check engine light %s, %u stored fault codes", ONOFF(mil), faults);
#ifdef USE_BINARY_SENSOR
      if (this->check_engine_ != nullptr)
        this->check_engine_->publish_state(mil);
#endif
      // At least the codes last read: a module may keep codes it doesn't count
      if (this->fault_count_ != nullptr)
        this->fault_count_->publish_state(std::max(faults, this->obd_codes_read_));
      break;
    }
#ifdef USE_TEXT_SENSOR
    case Command::OBD_CODES: {
      uint8_t n = this->obd_publish_codes_(this->fault_codes_, 0x03);
      this->obd_codes_read_ = n;
      // Codes the status answers didn't count are still the car's: the count says so
      if (n > this->obd_stored_faults_) {
        ESP_LOGW(TAG,
                 "OBD: %u stored fault codes, %u counted in the status answers: a module that keeps codes "
                 "didn't count them",
                 n, this->obd_stored_faults_);
        if (this->fault_count_ != nullptr)
          this->fault_count_->publish_state(n);
      }
      break;
    }
    case Command::OBD_PENDING:
      this->obd_pending_due_ = false;
      this->obd_publish_codes_(this->pending_fault_codes_, 0x07);
      break;
#endif
    case Command::OBD_FUEL:
    case Command::OBD_HYBRID: {
      uint8_t len = 0;
      const uint8_t *d =
          none ? nullptr : ::freematics::obd_pid_data(msgs, cmd == Command::OBD_FUEL ? 0x2F : 0x5B, &len);
      if (d == nullptr || len < 1)
        break;
      float percent = d[0] * 100.0f / 255.0f;
      ESP_LOGI(TAG, "OBD: %s %.0f %%",
               cmd == Command::OBD_FUEL ? LOG_STR_LITERAL("fuel level") : LOG_STR_LITERAL("hybrid/EV battery"),
               percent);
      (cmd == Command::OBD_FUEL ? this->fuel_level_ : this->hybrid_ev_battery_)->publish_state(percent);
      break;
    }
    case Command::OBD_MODULE_VOLTAGE: {
      uint8_t len = 0;
      const uint8_t *d = none ? nullptr : ::freematics::obd_pid_data(msgs, 0x42, &len);
      if (d == nullptr || len < 2)
        break;
      if (d[0] == 0 && d[1] == 0) {
        // Switched off (the Subaru, 2026-12-11, after the dongle restarted
        // mid-trip): its other values would be 0 too. Nothing published, and the
        // trip tracker hears it as a check finding the car off.
        ESP_LOGI(TAG, "OBD: the car reads 0 V: it's switched off; nothing more read");
        this->obd_pass_ = ObdStep::OBD_STEP_IDLE;
        this->obd_check_ = {static_cast<uint16_t>(this->obd_check_.count + 1), false, NAN, NAN};
        return;
      }
      this->compare_voltage_(encode_uint16(d[0], d[1]) / 1000.0f);
      break;
    }
    case Command::OBD_ODOMETER: {
      uint8_t len = 0;
      const uint8_t *d = none ? nullptr : ::freematics::obd_pid_data(msgs, 0xA6, &len);
      if (d == nullptr || len < 4)
        break;
      float km = encode_uint32(d[0], d[1], d[2], d[3]) / 10.0f;
      ESP_LOGI(TAG, "OBD: odometer %.1f km", km);
      this->odometer_->publish_state(km);
      break;
    }
    default:
      break;
  }
}

#ifdef USE_TEXT_SENSOR
uint8_t FreematicsLink::obd_publish_codes_(text_sensor::TextSensor *sensor, uint8_t service) {
  if (sensor == nullptr)
    return 0;
  static constexpr uint8_t MAX_CODES = 8;
  uint16_t codes[MAX_CODES];
  uint8_t n = ::freematics::obd_fault_codes(this->obd_msgs_, service, codes, MAX_CODES);
  char text[MAX_CODES * 6 + 1] = "";  // empty: none
  for (uint8_t i = 0; i < n; i++) {
    ::freematics::obd_code_text(codes[i], text + 6 * i);
    text[6 * i + 5] = i + 1 < n ? ' ' : '\0';
  }
  ESP_LOGI(TAG, "OBD: %s fault codes: %s", service == 0x03 ? LOG_STR_LITERAL("stored") : LOG_STR_LITERAL("pending"),
           n != 0 ? text : LOG_STR_LITERAL("none"));
  // "None" is empty text, which is also a sensor's state before its first:
  // publish that first one whatever it is, or "none" is never sent
  if (!sensor->has_state() || sensor->get_state() != text)
    sensor->publish_state(text);
  return n;
}
#endif
#endif

}  // namespace esphome::freematics_link
