#include "freematics_link.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <esp_mac.h>
#include <sdkconfig.h>

#ifdef USE_FREEMATICS_OBD
#include <esp_attr.h>
#include <esp_system.h>
#endif

namespace esphome::freematics_link {

static const char *const TAG = "freematics_link";

// ATI tries before a co-processor not reset (after a restart or deep sleep) is
// reset after all: waking from low power can cost the first command or two
static constexpr uint8_t IDENTIFY_TRIES_NO_RESET = 5;

#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
// ATSP<n>: send_() writes the digit in place, from obd_protocol_
static char obd_protocol_text[] = "ATSP6\r";
// ATSP7 and ATSP8 are the 29-bit formats
static bool ids_29bit() { return obd_protocol_text[4] == '7' || obd_protocol_text[4] == '8'; }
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
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
    case Command::LISTEN_ECHO_OFF:
      return "ATE0\r";
    case Command::LISTEN_HEADERS:
      return "ATH1\r";
    case Command::LISTEN_PROTOCOL:
      return obd_protocol_text;
    case Command::LISTEN_FILTER:
      return "ATCF 0\r";
    case Command::LISTEN_MASK:
      return "ATCM 0\r";
    case Command::LISTEN_ON:
      return "ATM1\r";
    case Command::LISTEN_OFF:
      return "ATM0\r";
#endif
#ifdef USE_FREEMATICS_OBD
    case Command::ANSWERS_FILTER:
      return ids_29bit() ? "ATCF 18DAF100\r" : "ATCF 7E8\r";
    case Command::ANSWERS_MASK:
      return ids_29bit() ? "ATCM 1FFFFF00\r" : "ATCM 7F8\r";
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
    case Command::OBD_STATUS:
      return "0101\r";
    case Command::OBD_FUEL:
      return "012F\r";
    case Command::OBD_HYBRID:
      return "015B\r";
    case Command::OBD_ODOMETER:
      return "01A6\r";
    case Command::OBD_OUTSIDE:
      return "0146\r";
    case Command::OBD_CODES:
    case Command::OBD_CODES_ALL:
      return "03\r";
    case Command::OBD_PENDING:
    case Command::OBD_PENDING_ALL:
      return "07\r";
    case Command::OBD_PERMANENT:
    case Command::OBD_PERMANENT_ALL:
      return "0A\r";
    case Command::OBD_VIN:
      return "0902\r";
    case Command::OBD_SPEED:
      return "010D\r";
    case Command::OBD_MODULE_VOLTAGE:
      return "0142\r";
    case Command::OBD_SUPPORTED:
    case Command::OBD_OPENING_ALL:
      return "0100\r";  // send_() picks the list
#endif
    default:
      return "";
  }
}

// For logs: the command without its "\r".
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
  this->obd_all_ = ObdAll::OBD_ALL_IDLE;
  this->obd_all_due_ = 0;
#endif
  ESP_LOGI(TAG, "Standby: GNSS off, co-processor to low power");
  this->state_ = State::STANDBY_GNSS_OFF;
}

void FreematicsLink::reset_() {
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  this->listen_ended_();
#endif
  this->reset_skipped_ = false;
  // Asked who it is again before the GNSS is switched on: a second after a reset it isn't always ready
  this->identified_ = false;
  this->identify_tries_ = 0;
  if (this->reset_pin_ != nullptr)
    this->reset_pin_->digital_write(false);
  this->state_ = State::RESETTING;
  this->state_since_ = now_ms();
#ifdef USE_FREEMATICS_OBD
  this->obd_reset_at_ = this->state_since_;
#endif
}

bool FreematicsLink::borrow() {
  if (this->state_ != State::RUNNING || this->pending_ != Command::NONE)
    return false;
#ifdef USE_FREEMATICS_OBD
  if (this->obd_pass_ != ObdStep::OBD_STEP_IDLE || this->obd_all_due_ != 0)
    return false;
#endif
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  this->listen_ended_();
#endif
  this->state_ = State::BORROWED;
  return true;
}

void FreematicsLink::give_back() {
  if (this->borrowed())
    this->reset_();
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
    if (volts >= this->obd_on_voltage_ && !this->obd_seen_on_) {
      this->obd_seen_on_ = true;
      this->obd_on_since_ = App.get_loop_component_start_time();
    }
  });
#endif
#ifdef USE_TEXT_SENSOR
  if (this->device_id_sensor_ != nullptr)
    this->device_id_sensor_->publish_state(this->device_id());
#endif
  // The library resets co-processors from version 14 on with this pin; holding
  // it low briefly is harmless for older ones, which ignore it. After a
  // software restart (an update, a restart, a crash) the co-processor kept
  // running, and after deep sleep it's in low power (ATLP), which any command
  // ends (Freematics' leaveLowPowerMode(); the stock firmware resets it
  // instead): either way it's only asked who it is, and reset only if it
  // doesn't answer, so the car's bus side isn't reset while the car may be on
  // (a brief ESC warning on the Volvo, 2026-12-18, came after a wake's reset
  // with the car on). After power-on it's reset.
  switch (esp_reset_reason()) {
    case ESP_RST_DEEPSLEEP:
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
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  // It may still be listening from before the restart
  if (this->reset_skipped_)
    this->write_str(command_text(Command::LISTEN_OFF));
#endif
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
  ESP_LOGCONFIG(TAG,
                "Freematics co-processor link:\n"
                "  Firmware from raetha/esphome-freematics %s\n"
                "  Device ID (as Freematics' firmware gave it): %s\n"
                "  GNSS read every %" PRIu32 " ms (0: off)\n"
                "  Battery voltage read every %" PRIu32 " ms (0: off)",
                this->source_, this->device_id(), this->gnss_interval_, this->battery_interval_);
#ifndef USE_FREEMATICS_OBD
  ESP_LOGCONFIG(TAG, "  Sends only ATI, ATRV, ATGPSON, ATGPS, and ATGPSOFF and ATLP before sleeping: nothing reaches "
                     "the vehicle bus");
#else
  ESP_LOGCONFIG(TAG, "  OBD bus: %s%s", ::freematics::obd_protocol_name(this->obd_protocol_),
                FREEMATICS_OBD_PROTOCOL != 0
                    ? LOG_STR_LITERAL(" (set)")
                    : LOG_STR_LITERAL(" (auto: found by asking 0100 on 11-, then 29-bit IDs)"));
#endif
#ifdef USE_FREEMATICS_LISTEN
  ESP_LOGCONFIG(TAG, "  Listens to the car's broadcasts: %s; %" PRIu32 " garbled lines since boot",
                this->lines_ ? LOG_STR_LITERAL("listening") : LOG_STR_LITERAL("not now"), this->garbled_);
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
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  // The format the car is on, for the commands that name it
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
  if (this->borrowed())
    return;
  uint32_t now = now_ms();

#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  this->read_lines_();
#endif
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
        ESP_LOGD(TAG, "OBD: reply to %.*s: %s", command_len(cmd), command_text(cmd), this->rx_);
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
      if (this->obd_checking_) {
        // A check at a stop that gets nothing: the car is off (the Subaru,
        // 2026-12-18), not a fault: no stop for the rest of the trip, so it's
        // read again once it drives on
        this->obd_check_done_();
      } else {
        this->obd_stop_("no answer", this->rx_);
      }
      this->rx_len_ = 0;
      return;
    }
#endif
#ifdef USE_FREEMATICS_OBD
    if (this->pending_ >= Command::OBD_CODES_ALL) {
      const Command cmd = this->pending_;
      this->pending_ = Command::NONE;
      this->rx_[this->rx_len_] = '\0';
      this->obd_all_answer_(cmd, this->rx_);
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
      if (!this->identified_ && this->identify_tries_ >= IDENTIFY_TRIES_NO_RESET && this->reset_skipped_) {
        ESP_LOGW(TAG, "The co-processor didn't answer %u ATI without a reset; resetting it", this->identify_tries_);
        this->reset_skipped_ = false;
        this->identify_tries_ = 0;
        if (this->reset_pin_ != nullptr)
          this->reset_pin_->digital_write(false);
        this->state_ = State::RESETTING;
        this->state_since_ = now;
        return;
      }
      if (this->identified_ || this->identify_tries_ >= (this->reset_skipped_ ? IDENTIFY_TRIES_NO_RESET : 3)) {
        if (!this->identified_) {
          ESP_LOGW(TAG, "The co-processor didn't identify itself; carrying on");
        } else {
          ESP_LOGI(TAG, "Co-processor awake: ATI answered at try %u, %s", this->identify_tries_,
                   this->reset_skipped_ ? LOG_STR_LITERAL("without a reset") : LOG_STR_LITERAL("after a reset"));
        }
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
    case State::BORROWED:
      return;
    case State::STANDBY_GNSS_OFF:
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
      if (this->lines_) {
        this->listen_ended_();
        this->send_(Command::LISTEN_OFF);
        return;
      }
#endif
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
  if (this->obd_pass_ != ObdStep::OBD_STEP_IDLE) {
    if (this->listen_step_ != 0) {
      this->reset_();  // it answers requests reliably only from a fresh start
      return;
    }
    if (now - this->obd_next_at_ < 0x80000000u) {
      this->obd_send_next_();
      return;
    }
  } else if (this->reset_pin_ != nullptr) {
    if (this->obd_all_due_ != 0) {
      if (this->obd_all_next_(now))
        return;
    } else if (this->obd_ready_) {
      ESP_LOGD(TAG, "OBD: done; resetting the co-processor, which goes on asking by itself otherwise");
      this->reset_();
      return;
    }
  }
#endif
#ifdef USE_FREEMATICS_LISTEN
#ifdef USE_FREEMATICS_OBD
  const bool asking = this->obd_pass_ != ObdStep::OBD_STEP_IDLE || this->obd_all_due_ != 0;
#else
  const bool asking = false;
#endif
  if (!asking && this->listen_wanted_ && this->listen_step_ < LISTEN_STEPS) {
    if (this->listen_step_ == LISTEN_STEPS - 1) {
      ESP_LOGD(TAG, "Listening to the car");
    }
    this->listen_next_(now);
    return;
  }
  if (!asking && !this->listen_wanted_ && this->listen_step_ != 0) {
    ESP_LOGI(TAG, "No longer listening to the car; resetting the co-processor so it leaves the bus");
    this->reset_();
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
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  if (this->lines_ && this->pending_ == Command::GNSS_READ) {
    // One lost among the frames is normal
    if (++this->gnss_misses_ >= LISTEN_MAX_MISSES) {
      ESP_LOGW(TAG, "No GNSS answer %u times in a row while listening; resetting the co-processor", this->gnss_misses_);
      this->gnss_misses_ = 0;
      this->reset_();
    }
    return;
  }
#endif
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
    ESP_LOGD(TAG, "No full reply to the first ATI %s (%u bytes, starting %s); asking again",
             this->reset_skipped_ ? LOG_STR_LITERAL("without a reset") : LOG_STR_LITERAL("after the reset"),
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

::freematics::CarState FreematicsLink::car_state_() {
#ifdef USE_FREEMATICS_LISTEN
  return this->listener_.state(now_ms());
#else
  return ::freematics::CarState::CAR_STATE_UNKNOWN;
#endif
}

float FreematicsLink::car_speed_kmh() {
#ifdef USE_FREEMATICS_LISTEN
  return this->listener_.speed_kmh(now_ms());
#else
  return NAN;
#endif
}

bool FreematicsLink::heard_(::freematics::ListenValue value) const {
#ifdef USE_FREEMATICS_LISTEN
  return !std::isnan(this->listener_.value(value));
#else
  return false;
#endif
}

#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
void FreematicsLink::listen_ended_() {
  this->listen_step_ = 0;
  this->lines_ = false;
#ifdef USE_FREEMATICS_LISTEN
  this->listener_.stop();
#endif
}

// Sends the next of the commands that start listening.
void FreematicsLink::listen_next_(uint32_t now) {
  const auto cmd = static_cast<Command>(static_cast<uint8_t>(Command::LISTEN_ECHO_OFF) + this->listen_step_++);
  if (cmd == Command::LISTEN_ON) {
    this->lines_ = true;
    this->line_len_ = 0;
#ifdef USE_FREEMATICS_LISTEN
    this->listener_.start(now);
#endif
  }
  this->send_(cmd);
}

void FreematicsLink::take_vin_(const char *vin) {
#ifdef USE_FREEMATICS_OBD
  this->obd_vin_check_ = false;
  const uint32_t hash = fnv1_hash(vin);
  if (hash != this->obd_car_.vin_hash) {
    if (this->obd_car_.list_count != 0)
      ESP_LOGI(TAG, "OBD: a different car; reading which values it has");
    this->obd_car_.list_count = 0;
    this->obd_car_.vin_hash = hash;
    std::strncpy(this->obd_car_.vin, vin, sizeof(this->obd_car_.vin) - 1);
  }
#endif
#ifdef USE_TEXT_SENSOR
  if (this->vin_ != nullptr && (!this->vin_->has_state() || this->vin_->get_state() != vin)) {
    ESP_LOGI(TAG, "VIN %s", vin);
    this->vin_->publish_state(vin);
  }
#endif
}

// While it listens, frames and answers come mixed, each on a line of its own.
void FreematicsLink::read_lines_() {
  uint8_t c;
  while (this->lines_ && this->available() > 0 && this->read_byte(&c)) {
    this->rx_total_++;
    if (c != '\r' && c != '\n' && c != '>') {
      if (this->line_len_ < sizeof(this->line_) - 1)
        this->line_[this->line_len_++] = static_cast<char>(c);
      continue;
    }
    this->line_[this->line_len_] = '\0';
    if (this->line_len_ != 0)
      this->handle_line_();
    this->line_len_ = 0;
  }
#ifdef USE_FREEMATICS_LISTEN
  if (this->lines_)
    this->publish_heard_();
#endif
}

void FreematicsLink::handle_line_() {
  const uint32_t now = now_ms();
  const char *reply = this->line_;
  if (strncmp(this->line_, "$MON", 4) == 0) {
    if (::freematics::parse_mon_line(this->line_, this->line_len_, ids_29bit() ? 4 : 2,
                                     [this, now](uint32_t id, const uint8_t *data, uint8_t length) {
#ifdef USE_FREEMATICS_LISTEN
                                       this->listener_.on_frame(id, data, length, now);
#endif
                                     }))
      return;
    this->garbled_++;
    reply = strstr(this->line_, "$GNIFO");  // an answer can land inside a line of frames
    if (reply == nullptr)
      return;
  }
  const Command cmd = this->pending_;
  if (cmd == Command::NONE || (cmd == Command::GNSS_READ && strstr(reply, "$GNIFO") == nullptr))
    return;
  this->pending_ = Command::NONE;
  if (cmd == Command::GNSS_READ) {
    this->gnss_misses_ = 0;
    this->gnss_replies_++;
  } else {
    ESP_LOGD(TAG, "Reply to %.*s: %s", command_len(cmd), command_text(cmd), reply);
  }
  this->handle_reply_(cmd, reply);
}
#endif

#ifdef USE_FREEMATICS_LISTEN
void FreematicsLink::publish_heard_() {
  const ::freematics::CarState state = this->car_state_();
  if (state != this->car_logged_) {
    this->car_logged_ = state;
#ifdef USE_FREEMATICS_OBD
    if (state == ::freematics::CarState::CAR_STATE_ON) {
      // Every start counts, one in the middle of a trip too (at a petrol pump)
      this->obd_on_since_ = now_ms();
      this->obd_seen_on_ = true;
    }
#endif
    ESP_LOGI(TAG, "Heard from the car: it's %s",
             state == ::freematics::CarState::CAR_STATE_ON ? LOG_STR_LITERAL("on") : LOG_STR_LITERAL("off"));
  }
  const float engine = this->listener_.value(::freematics::ListenValue::LISTEN_VALUE_ENGINE);
  if (!std::isnan(engine) && engine != this->engine_logged_) {
    this->engine_logged_ = engine;
    ESP_LOGI(TAG, "Heard from the car: its engine is %s, at %.0f km/h",
             engine > 0 ? LOG_STR_LITERAL("running") : LOG_STR_LITERAL("off"), this->listener_.speed_kmh(now_ms()));
  }
  const auto publish = [](sensor::Sensor *sensor, float value, float step) {
    if (sensor != nullptr && !std::isnan(value) &&
        (!sensor->has_state() || std::fabs(value - sensor->get_raw_state()) >= step))
      sensor->publish_state(value);
  };
  publish(this->odometer_, this->listener_.value(::freematics::ListenValue::LISTEN_VALUE_ODOMETER), 0.1f);
  publish(this->hybrid_ev_battery_, this->listener_.value(::freematics::ListenValue::LISTEN_VALUE_BATTERY), 1.0f);
  if (const char *vin = this->listener_.vin(); vin != nullptr && !this->vin_heard_) {
    this->vin_heard_ = true;
    this->take_vin_(vin);
  }
}
#endif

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
      if (cmd >= Command::OBD_CODES_ALL) {
        this->obd_all_answer_(cmd, reply);
      } else if (this->obd_pass_ != ObdStep::OBD_STEP_IDLE && cmd >= Command::OBD_ECHO_OFF) {
        this->obd_answer_(cmd, reply);
      }
#endif
      break;
  }
}

void FreematicsLink::handle_fix_(const char *reply) {
  Fix fix{};
  bool good = ::freematics::parse_gnifo(reply, &fix);
  if (good && this->has_fix_ && !::freematics::accept_fix(this->last_fix_, &this->jumped_fix_, fix)) {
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
    this->hdop_->publish_state(fix.hdop / 10.0f);
#endif
  this->fix_trigger_.trigger(fix);
}

}  // namespace esphome::freematics_link

#ifdef CONFIG_MBEDTLS_CUSTOM_MEM_ALLOC
// mbedTLS's allocator (CONFIG_MBEDTLS_CUSTOM_MEM_ALLOC in the board package):
// PSRAM first, internal memory if there's no PSRAM or it's full. Here because
// this file is always linked in on the board.
#include <esp_heap_caps.h>
extern "C" void *esp_mbedtls_mem_calloc(size_t n, size_t size) {
  void *p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p != nullptr ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
extern "C" void esp_mbedtls_mem_free(void *ptr) { heap_caps_free(ptr); }
#endif
