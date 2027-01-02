// The OBD side of freematics_link: standard read-only OBD-II requests, with
// obd-read.yaml. The same component as freematics_link.cpp, which owns the
// co-processor's UART and its fixed list of commands (command_text()): this
// file only decides when to ask and reads the answers, through send_().
#include "freematics_link.h"

#ifdef USE_FREEMATICS_OBD

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::freematics_link {

static const char *const TAG = "freematics_link";

// Timing uses the loop's start time, as ESPHome asks of components.
static uint32_t now_ms() { return App.get_loop_component_start_time(); }

// Below this, the car's own module voltage (0142) says it is switched off
static constexpr float OBD_CAR_OFF_VOLTS = 6.0f;
// Between one request and the next: the car's modules get the bus to themselves
static constexpr uint32_t OBD_GAP_MS = 2000;

bool FreematicsLink::obd_opening_due_() const {
  return this->obd_opening_ && this->reset_pin_ != nullptr && this->obd_opened_on_ != this->obd_on_since_;
}

bool FreematicsLink::obd_opening_speed_ok_() {
  if (!listens() || (this->obd_opening_speed_ <= 0 && this->obd_opening_below_ <= 0))
    return true;
  const float kmh = this->car_speed_kmh();  // not heard: NAN, never in range
  return kmh >= this->obd_opening_speed_ && (this->obd_opening_below_ <= 0 || kmh < this->obd_opening_below_);
}

// In a car that is listened to, in two steps a minute or more apart, so the log
// says which one the car minds: the co-processor's reset at any speed, then the
// request, without another reset, at the speed asked for. Elsewhere in one go.
void FreematicsLink::obd_open_() {
  const uint32_t now = now_ms();
  if (this->obd_reset_on_ == this->obd_on_since_) {
    // Something else may have reset it since (no GNSS answers): a minute from then
    if (now - this->obd_reset_at_ < OBD_OPENING_MS || this->listen_step_ < LISTEN_STEPS)
      return;
    ESP_LOGI(TAG, "OBD: this start's opening request (0100) goes out on its own once the speed allows it");
    this->obd_all_ = ObdAll::OBD_ALL_LISTEN;
    this->obd_all_since_ = now;
  } else {
    ESP_LOGI(TAG, "OBD: resetting the co-processor before this start's opening request (0100)");
    this->log_car_(LOG_STR_LITERAL("the co-processor's reset"));
  }
  this->obd_all_due_ = OBD_ALL_OPENING;
}

// True once the opening request may go out. In a car that is listened to, the
// first time (the co-processor just reset) ends with nothing asked; the next
// waits for the speed for as long as the car says it.
bool FreematicsLink::obd_opening_go_(uint32_t now) {
  const bool after_reset = listens() && this->obd_reset_on_ != this->obd_on_since_;
  const float kmh = this->car_speed_kmh();
  const bool go = now - this->obd_all_since_ >= OBD_ALL_LISTEN_MS && !after_reset && this->obd_opening_speed_ok_();
  if (go) {
    this->log_car_(LOG_STR_LITERAL("the opening request"));
    ESP_LOGI(TAG,
             "OBD: the opening request goes out %" PRIu32 " s after the co-processor's reset, at %.0f km/h (%.0f "
             "up to a second before)",
             (now - this->obd_reset_at_) / 1000, kmh, this->obd_opening_before_);
    return true;
  }
  if (now - this->obd_opening_logged_ >= 1000) {
    this->obd_opening_logged_ = now;
    this->obd_opening_before_ = kmh;
    if (after_reset)
      this->log_car_(LOG_STR_LITERAL("anything is asked"));
  }
  if (now - this->obd_all_since_ < OBD_ALL_LISTEN_MS)
    return false;
  if (after_reset) {
    ESP_LOGI(TAG, "OBD: the co-processor was reset and nothing asked; only listening for a minute or more");
    this->obd_reset_on_ = this->obd_on_since_;
  } else if (!std::isnan(kmh)) {
    return false;
  } else {
    ESP_LOGI(TAG, "OBD: the car's speed isn't heard: the opening request waits for the next try");
  }
  this->obd_all_due_ = 0;  // still listening
  this->obd_all_ = ObdAll::OBD_ALL_IDLE;
  return false;
}

void FreematicsLink::log_car_(const char *when) {
#ifdef USE_FREEMATICS_LISTEN
  const float engine = this->listener_.value(::freematics::ListenValue::LISTEN_VALUE_ENGINE);
  ESP_LOGI(TAG, "OBD: the car before %s: %.0f km/h, hybrid battery %.0f %%, engine %s, on for %" PRIu32 " s", when,
           this->listener_.speed_kmh(now_ms()), this->listener_.value(::freematics::ListenValue::LISTEN_VALUE_BATTERY),
           std::isnan(engine) ? LOG_STR_LITERAL("not heard")
           : engine > 0       ? LOG_STR_LITERAL("running")
                              : LOG_STR_LITERAL("off"),
           (now_ms() - this->obd_on_since_) / 1000);
#endif
}

// Whether the car may be asked now (quiet: say why not only at debug level).
bool FreematicsLink::obd_can_ask_(bool quiet) {
  if (!FREEMATICS_OBD_ASK || this->obd_pass_ != ObdStep::OBD_STEP_IDLE || this->obd_all_due_ != 0)
    return false;
  if (this->obd_stopped_) {
    // Said once a trip (obd_stop_ already logged the error)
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
  uint32_t on_ms = now_ms() - this->obd_on_since_;
  if (on_ms < this->obd_settle_) {
    if (!quiet)
      ESP_LOGD(TAG, "OBD: not asking yet: the car came on %" PRIu32 " s ago (waiting %" PRIu32 " s)", on_ms / 1000,
               this->obd_settle_ / 1000);
    return false;
  }
  if (this->obd_opening_ && !this->obd_opening_due_() && now_ms() - this->obd_opened_at_ < OBD_OPENING_MS)
    return false;  // what the opening request does shows before anything else is asked
  if (this->state_ != State::RUNNING && this->state_ != State::GNSS_STARTING &&
      this->state_ != State::GNSS_RESTARTING) {
    if (!quiet)
      ESP_LOGI(TAG, "OBD: not asking: the co-processor link isn't running (starting or in standby)");
    return false;
  }
  return true;
}

bool FreematicsLink::obd_read(bool pending) {
  if (pending) {
    this->obd_pending_due_ = true;
    this->obd_permanent_due_ = true;
  }
  if (!this->obd_can_ask_(false))
    return false;
  if (this->obd_opening_due_()) {
    this->obd_open_();
    return false;  // the reading itself is still to come
  }
  ESP_LOGI(TAG, "OBD: reading the car's values (%.1f V)", this->obd_voltage_->state);
  this->log_car_(LOG_STR_LITERAL("the reading"));
  this->obd_checking_ = false;
  this->obd_pass_ = ObdStep::OBD_STEP_RESET;
  this->obd_next_at_ = now_ms();
  return true;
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
  this->fuel_smoother_.clear();  // the next trip starts from its first reading
  // The next trip starts from what the 12 V reads now: this runs every 10 s
  // while parked, and the voltage is read every 30 s, so a plain reset kept
  // a car switched on in the drive from asking for a minute
  bool on = this->obd_voltage_->has_state() && this->obd_voltage_->state >= this->obd_on_voltage_;
  if (on && !this->obd_seen_on_)
    this->obd_on_since_ = now_ms();
  this->obd_seen_on_ = on;
  this->obd_off_logged_ = false;
  this->obd_all_works_ = true;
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
  if (!this->obd_found_ || this->obd_car_.list_count == 0 || this->obd_opening_due_() || !this->obd_can_ask_(true))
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
  const LogString *what = ::freematics::obd_pid_supported(this->obd_car_.lists, this->obd_car_.list_count, 0x2F)
                              ? LOG_STR("fuel level")
                              : LOG_STR("hybrid/EV battery");
  // Every minute while a trip stands still: only the answer that ends it is worth an info line
  if (this->obd_check_.off()) {
    ESP_LOGI(TAG, "OBD check: speed %.0f km/h, %s %.0f %%: switched off", this->obd_check_.speed_kmh, LOG_STR_ARG(what),
             this->obd_check_.energy_percent);
  } else {
    ESP_LOGD(TAG, "OBD check: speed %.0f km/h, %s %.0f %%: on", this->obd_check_.speed_kmh, LOG_STR_ARG(what),
             this->obd_check_.energy_percent);
  }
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
      case ObdStep::OBD_STEP_STATUS:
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
        if (this->fault_codes_ != nullptr && this->obd_all_works_) {
          // From every module, after this pass, and again when the count changes
          if (this->obd_pending_due_ || this->obd_stored_faults_ != this->obd_faults_asked_) {
            this->obd_all_due_ |= 1;
            this->obd_faults_asked_ = this->obd_stored_faults_;
          }
          continue;
        }
        if (this->fault_codes_ != nullptr && (this->obd_stored_faults_ != 0 || this->obd_pending_due_)) {
          this->send_(Command::OBD_CODES);
          return;
        }
#endif
        continue;
      case ObdStep::OBD_STEP_PENDING:
        this->obd_pass_ = ObdStep::OBD_STEP_PERMANENT;
#ifdef USE_TEXT_SENSOR
        if (this->pending_fault_codes_ != nullptr && this->obd_pending_due_) {
          if (this->obd_all_works_) {
            this->obd_all_due_ |= 2;
            continue;
          }
          this->send_(Command::OBD_PENDING);
          return;
        }
#endif
        continue;
      case ObdStep::OBD_STEP_PERMANENT:
        this->obd_pass_ = ObdStep::OBD_STEP_FUEL;
#ifdef USE_TEXT_SENSOR
        if (this->permanent_fault_codes_ != nullptr && this->obd_permanent_due_) {
          if (this->obd_all_works_) {
            this->obd_all_due_ |= 4;
            continue;
          }
          this->send_(Command::OBD_PERMANENT);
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
        if (this->hybrid_ev_battery_ == nullptr || this->heard_(::freematics::ListenValue::LISTEN_VALUE_BATTERY) ||
            !::freematics::obd_pid_supported(lists, count, 0x5B))
          continue;
        this->send_(Command::OBD_HYBRID);
        return;
      case ObdStep::OBD_STEP_ODOMETER:
        this->obd_pass_ = ObdStep::OBD_STEP_OUTSIDE;
        if (this->odometer_ == nullptr || this->heard_(::freematics::ListenValue::LISTEN_VALUE_ODOMETER) ||
            !::freematics::obd_pid_supported(lists, count, 0xA6))
          continue;
        this->send_(Command::OBD_ODOMETER);
        return;
      case ObdStep::OBD_STEP_OUTSIDE:
        this->obd_pass_ = ObdStep::OBD_STEP_DONE;
        if (this->outside_temperature_ == nullptr || !::freematics::obd_pid_supported(lists, count, 0x46))
          continue;
        this->send_(Command::OBD_OUTSIDE);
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
  this->obd_all_due_ = 0;
  this->obd_pass_ = ObdStep::OBD_STEP_IDLE;
  if (this->obd_checking_)
    this->obd_check_done_();  // a car that won't answer: as good as off
}

void FreematicsLink::obd_answer_(Command cmd, const char *reply) {
  this->obd_next_at_ = now_ms() + OBD_GAP_MS;
  if (cmd <= Command::OBD_HEADERS_OFF) {
    // ATZ, ATE0, ATSP<n>, ATH0: set-up, answered by the co-processor
    // itself (ATZ with its name, the others "OK")
    if (cmd != Command::OBD_RESET && std::strstr(reply, "OK") == nullptr) {
      this->obd_stop_("the co-processor refused its OBD set-up", reply);
      return;
    }
    // ATZ resets only the OBD side: the GNSS keeps its fix (Freematics'
    // telelogger sends it mid-drive and never restarts the GNSS after)
    if (cmd == Command::OBD_PROTOCOL)
      this->obd_ready_ = true;
    this->obd_next_at_ = now_ms();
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
      this->take_vin_(vin);
      break;
    }
    case Command::OBD_SUPPORTED: {
      uint32_t bits = 0;
      uint8_t base = static_cast<uint8_t>(this->obd_list_ * 0x20);
      if (this->obd_probing_) {
        this->obd_probing_ = false;
        if (!none && ::freematics::obd_supported(msgs, 0, &bits)) {
          this->obd_found_ = true;
          ESP_LOGI(TAG, "OBD: the car answers on %s", ::freematics::obd_protocol_name(this->obd_protocol_));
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
          ESP_LOGI(TAG, "OBD: no answer on %s; trying %s", ::freematics::obd_protocol_name(this->obd_protocol_),
                   ::freematics::obd_protocol_name(other));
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
    case Command::OBD_CODES:
      this->obd_take_codes_();
      break;
    case Command::OBD_PENDING:
      this->obd_pending_due_ = false;
      this->obd_publish_codes_(this->pending_fault_codes_, 0x07);
      break;
    case Command::OBD_PERMANENT:
      this->obd_permanent_due_ = false;
      this->obd_publish_codes_(this->permanent_fault_codes_, 0x0A);
      break;
#endif
    case Command::OBD_FUEL:
    case Command::OBD_HYBRID: {
      uint8_t len = 0;
      const uint8_t *d =
          none ? nullptr : ::freematics::obd_pid_data(msgs, cmd == Command::OBD_FUEL ? 0x2F : 0x5B, &len);
      if (d == nullptr || len < 1)
        break;
      // A Volvo switched off keeps its 12 V up and answers fuel 0: not a reading
      if (cmd == Command::OBD_FUEL && d[0] == 0) {
        ESP_LOGI(TAG, "OBD: fuel level 0 %% (the car switched off): not published");
        break;
      }
      float percent = d[0] * 100.0f / 255.0f;
      if (cmd == Command::OBD_FUEL) {
        float raw = percent;
        percent = this->fuel_smoother_.add(d[0]) * 100.0f / 255.0f;
        ESP_LOGI(TAG, "OBD: fuel level %.0f %% (this reading %.0f %%)", percent, raw);
      } else {
        ESP_LOGI(TAG, "OBD: hybrid/EV battery %.0f %%", percent);
      }
      (cmd == Command::OBD_FUEL ? this->fuel_level_ : this->hybrid_ev_battery_)->publish_state(percent);
      break;
    }
    case Command::OBD_MODULE_VOLTAGE: {
      uint8_t len = 0;
      const uint8_t *d = none ? nullptr : ::freematics::obd_pid_data(msgs, 0x42, &len);
      if (d == nullptr || len < 2)
        break;
      float car_volts = encode_uint16(d[0], d[1]) / 1000.0f;
      if (car_volts < OBD_CAR_OFF_VOLTS) {
        // Switched off (the Subaru answers 0 V after the engine stops, the
        // Volvo 0.19 V while it charges): its other values would be 0 too.
        // Nothing published, and the trip tracker hears it as a check finding
        // the car off.
        ESP_LOGI(TAG, "OBD: the car reads %.2f V: it's switched off; nothing more read", car_volts);
        this->obd_pass_ = ObdStep::OBD_STEP_IDLE;
        this->obd_check_ = {static_cast<uint16_t>(this->obd_check_.count + 1), false, NAN, NAN};
        return;
      }
      this->compare_voltage_(car_volts);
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
    case Command::OBD_OUTSIDE: {
      uint8_t len = 0;
      const uint8_t *d = none ? nullptr : ::freematics::obd_pid_data(msgs, 0x46, &len);
      // 0 (-40 degrees) is what a car just switched off answers: not a reading
      if (d == nullptr || len < 1 || d[0] == 0)
        break;
      float celsius = d[0] - 40.0f;
      ESP_LOGI(TAG, "OBD: outside temperature %.0f °C", celsius);
      this->outside_temperature_->publish_state(celsius);
      break;
    }
    default:
      break;
  }
}

// Every module's fault codes. The co-processor passes on only two modules'
// answers, except to the first request after a reset with the filter set
// beforehand and a while of listening (docs/vehicle-data.md): so a reset for
// each request. False while there's nothing to send, so GNSS reads go on.
bool FreematicsLink::obd_all_next_(uint32_t now) {
  switch (this->obd_all_) {
    case ObdAll::OBD_ALL_IDLE:
      this->obd_all_ = ObdAll::OBD_ALL_RESET;
      this->reset_();
      return true;
    case ObdAll::OBD_ALL_RESET:
      if (this->listen_step_ < LISTEN_STEPS) {
        this->listen_next_(now);
        this->obd_all_since_ = now;
        return true;
      }
      this->obd_all_ = ObdAll::OBD_ALL_LISTEN;
      return false;
    case ObdAll::OBD_ALL_LISTEN:
      if (this->obd_all_due_ == OBD_ALL_OPENING ? !this->obd_opening_go_(now)
                                                : now - this->obd_all_since_ < OBD_ALL_LISTEN_MS)
        return false;
      this->listen_ended_();
      this->obd_all_ = ObdAll::OBD_ALL_FILTER;
      this->send_(Command::LISTEN_OFF);
      return true;
    case ObdAll::OBD_ALL_FILTER:
      this->obd_all_ = ObdAll::OBD_ALL_MASK;
      this->send_(Command::ANSWERS_FILTER);
      return true;
    case ObdAll::OBD_ALL_MASK:
      this->obd_all_ = ObdAll::OBD_ALL_ASK;
      this->send_(Command::ANSWERS_MASK);
      return true;
    case ObdAll::OBD_ALL_ASK:
      this->obd_ready_ = true;  // from here it asks by itself, until its reset
      this->send_((this->obd_all_due_ & 1) != 0   ? Command::OBD_CODES_ALL
                  : (this->obd_all_due_ & 2) != 0 ? Command::OBD_PENDING_ALL
                  : (this->obd_all_due_ & 4) != 0 ? Command::OBD_PERMANENT_ALL
                                                  : Command::OBD_OPENING_ALL);
      return true;
  }
  return false;
}

void FreematicsLink::obd_all_answer_(Command cmd, const char *reply) {
  this->obd_all_ = ObdAll::OBD_ALL_IDLE;
  if (cmd == Command::OBD_OPENING_ALL) {
    // Only what it does to the car counts: the reading follows whatever came back
    this->obd_all_due_ = 0;
    this->obd_opened_on_ = this->obd_on_since_;
    this->obd_opened_at_ = now_ms();
    const bool answered = ::freematics::parse_obd_modules(reply, &this->obd_msgs_);
    ESP_LOGI(TAG, "OBD: the opening request went out, %u modules answered; only listening for a minute",
             answered ? this->obd_msgs_.count : 0);
    return;
  }
  if (!::freematics::parse_obd_modules(reply, &this->obd_msgs_)) {
    ESP_LOGW(
        TAG,
        "OBD: no module answered %s (\"%.40s\") as the first request after a reset; the usual way at the next reading",
        cmd == Command::OBD_CODES_ALL     ? LOG_STR_LITERAL("03")
        : cmd == Command::OBD_PENDING_ALL ? LOG_STR_LITERAL("07")
                                          : LOG_STR_LITERAL("0A"),
        reply);
    this->obd_all_works_ = false;
    this->obd_all_due_ = 0;
    this->obd_faults_asked_ = 0;
    return;
  }
  for (uint8_t i = 0; i < this->obd_msgs_.count; i++) {
    char hex[3 * 12 + 1] = "";
    for (uint8_t k = 0; k < this->obd_msgs_.len[i] && k < 12; k++)
      snprintf(hex + 3 * k, 4, "%02X ", this->obd_msgs_.data[i][k]);
    ESP_LOGI(TAG, "OBD: module %" PRIX32 " answered %s", this->obd_msgs_.id[i], hex);
  }
#ifdef USE_TEXT_SENSOR
  switch (cmd) {
    case Command::OBD_CODES_ALL:
      this->obd_all_due_ &= ~1;
      this->obd_take_codes_();
      break;
    case Command::OBD_PENDING_ALL:
      this->obd_all_due_ &= ~2;
      this->obd_pending_due_ = false;
      this->obd_publish_codes_(this->pending_fault_codes_, 0x07);
      break;
    default:
      this->obd_all_due_ &= ~4;
      this->obd_permanent_due_ = false;
      this->obd_publish_codes_(this->permanent_fault_codes_, 0x0A);
      break;
  }
#endif
}

#ifdef USE_TEXT_SENSOR
void FreematicsLink::obd_take_codes_() {
  uint8_t n = this->obd_publish_codes_(this->fault_codes_, 0x03);
  this->obd_codes_read_ = n;
  // Codes the status answers didn't count are still the car's: the count says so
  if (n > this->obd_stored_faults_) {
    ESP_LOGW(TAG,
             "OBD: %u stored fault codes, %u counted in the status answers: a module that keeps codes "
             "wasn't among them",
             n, this->obd_stored_faults_);
    if (this->fault_count_ != nullptr)
      this->fault_count_->publish_state(n);
  }
}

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
  ESP_LOGI(TAG, "OBD: %s fault codes: %s",
           service == 0x03   ? LOG_STR_LITERAL("stored")
           : service == 0x07 ? LOG_STR_LITERAL("pending")
                             : LOG_STR_LITERAL("permanent"),
           n != 0 ? text : LOG_STR_LITERAL("none"));
  // "None" is empty text, which is also a sensor's state before its first:
  // publish that first one whatever it is, or "none" is never sent
  if (!sensor->has_state() || sensor->get_state() != text)
    sensor->publish_state(text);
  return n;
}
#endif

}  // namespace esphome::freematics_link

#endif  // USE_FREEMATICS_OBD
