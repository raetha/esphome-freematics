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

// The module addresses Volvo's diagnostic tool (VIDA) lists, the last byte of
// each module's 29-bit ID (18DAxxF1): the engine module, 11, answers OBD-II
// on the owner's XC60 at that address. From an older Volvo's table, so a SPA
// car may use others; read-only requests, for the survey button only.
static constexpr uint8_t VOLVO_MODULES[] = {0x01, 0x0B, 0x10, 0x11, 0x18, 0x23, 0x29, 0x2D, 0x2E, 0x30,
                                            0x40, 0x43, 0x45, 0x49, 0x50, 0x51, 0x52, 0x54, 0x58, 0x63,
                                            0x64, 0x66, 0x68, 0x6D, 0x70, 0x71, 0x75, 0x7B, 0x7C};

void FreematicsLink::obd_ask_modules() {
  if (::freematics::obd_make(this->obd_car_.vin) != ::freematics::ObdMake::OBD_MAKE_VOLVO) {
    ESP_LOGI(TAG, "OBD: asking every module: only for a car whose VIN says Volvo (the VIN read so far: %s)",
             this->obd_car_.vin[0] != '\0' ? this->obd_car_.vin : LOG_STR_LITERAL("none"));
    return;
  }
  if (!this->obd_can_ask_(false))
    return;
  ESP_LOGI(TAG, "OBD: asking %u Volvo module addresses for their fault codes, one at a time",
           static_cast<unsigned>(sizeof(VOLVO_MODULES)));
  this->obd_survey_ = true;
  this->obd_modules_logged_ = false;  // the pass takes the module steps again
  this->obd_read(false);
}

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
  if (pending) {
    this->obd_pending_due_ = true;
    this->obd_permanent_due_ = true;
  }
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
  this->fuel_smoother_.clear();  // the next trip starts from its first reading
  // A survey cut short isn't taken up by the next trip; one under way (the button, parked) goes on
  if (this->obd_pass_ == ObdStep::OBD_STEP_IDLE)
    this->obd_survey_ = false;
  // The next trip starts from what the 12 V reads now: this runs every 10 s
  // while parked, and the voltage is read every 30 s, so a plain reset kept
  // the button and a car switched on in the drive from asking for a minute
  this->obd_seen_on_ = this->obd_voltage_->has_state() && this->obd_voltage_->state >= this->obd_on_voltage_;
  this->obd_off_logged_ = false;
  if (!this->obd_stopped_)
    return;
  this->obd_stopped_ = false;
  // Its set-up runs again first
  this->obd_ready_ = false;
  ESP_LOGI(TAG, "OBD: requests allowed again (an error answer stopped them during the last trip)");
}

// UDS ReadDTCInformation (19 02 FF) answers, by module: every code each keeps, emissions or not, with its status
// byte. Published: the codes confirmed, pending or lighting a warning (status bits 3, 2, 7); the log has them all.
void FreematicsLink::obd_make_codes_(const char *reply) {
  ESP_LOGI(TAG, "OBD: Volvo fault codes from module %02X (CAN ID, then the answer): %s",
           this->obd_make_list_[this->obd_make_index_ - 1], reply);
#ifdef USE_TEXT_SENSOR
  static constexpr uint8_t SHOWN = 0x80 | 0x08 | 0x04;
  ::freematics::UdsCodes u;  // once a start: on the stack, not held
  ::freematics::parse_uds_codes(reply, &u);
  if (u.modules == 0) {
    if (u.negative != 0) {
      ESP_LOGI(TAG, "OBD: Volvo fault codes: refused (reason %02X)", u.last_refusal);
    } else {
      ESP_LOGI(TAG, "OBD: Volvo fault codes: no answer");
    }
    return;
  }
  this->obd_make_answered_++;
  char *text = this->obd_make_text_;
  size_t pos = std::strlen(text);
  for (uint8_t i = 0; i < u.count; i++) {
    const ::freematics::UdsCode &c = u.codes[i];
    char code[6];
    ::freematics::obd_code_text(c.code, code);
    ESP_LOGI(TAG, "OBD: Volvo fault code %s-%02X from %08" PRIX32 ", status %02X", code, c.failure_type, c.can_id,
             c.status);
    if ((c.status & SHOWN) == 0 || std::strstr(text, code) != nullptr)
      continue;
    if (pos != 0 && pos + 1 < sizeof(this->obd_make_text_))
      text[pos++] = ' ';
    for (const char *s = code; *s != '\0' && pos + 1 < sizeof(this->obd_make_text_); s++)
      text[pos++] = *s;
    text[pos] = '\0';
  }
#endif
}

void FreematicsLink::obd_make_publish_() {
#ifdef USE_TEXT_SENSOR
  if (this->obd_make_answered_ == 0) {
    ESP_LOGI(TAG, "OBD: Volvo fault codes: no module answered");
    return;  // nothing known: the sensor keeps its value
  }
  const char *text = this->obd_make_text_;
  ESP_LOGI(TAG, "OBD: Volvo fault codes: %s (%u module(s))", text[0] == '\0' ? LOG_STR_LITERAL("none") : text,
           this->obd_make_answered_);
  this->make_fault_codes_->publish_state(text);
#endif
}

void FreematicsLink::obd_release_bus() {
  if (!this->obd_ready_ || this->reset_pin_ == nullptr || this->state_ != State::RUNNING ||
      this->obd_pass_ != ObdStep::OBD_STEP_IDLE || this->pending_ != Command::NONE)
    return;  // nothing set up, or busy: tried again at the next call
  ESP_LOGI(TAG, "OBD: trip over; resetting the co-processor so it leaves the car's bus");
  this->reset_skipped_ = false;
  this->obd_header_one_ = false;  // a reset addresses every module again
  // Asked who it is again before the GNSS is switched on: a second after a reset it isn't always ready
  this->identified_ = false;
  this->identify_tries_ = 0;
  this->reset_pin_->digital_write(false);
  this->state_ = State::RESETTING;
  this->state_since_ = now_ms();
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
    // A pass cut short while asking one module: every module again first
    if (this->obd_header_one_ && this->obd_pass_ != ObdStep::OBD_STEP_IDLE &&
        this->obd_pass_ != ObdStep::OBD_STEP_PROBE_PRIORITY && this->obd_pass_ != ObdStep::OBD_STEP_PROBE_HEADER &&
        this->obd_pass_ != ObdStep::OBD_STEP_PROBE_ASK && this->obd_pass_ != ObdStep::OBD_STEP_MAKE_HEADER &&
        this->obd_pass_ != ObdStep::OBD_STEP_MAKE_ASK && this->obd_pass_ != ObdStep::OBD_STEP_MAKE_ALL) {
      this->send_(Command::OBD_HEADER_ALL);
      return;
    }
    // Headers left on by a pass cut short: off first, or answers don't parse
    if (this->obd_headers_on_ && this->obd_pass_ != ObdStep::OBD_STEP_IDLE &&
        this->obd_pass_ != ObdStep::OBD_STEP_MODULES_STATUS && this->obd_pass_ != ObdStep::OBD_STEP_MODULES_CODES &&
        this->obd_pass_ != ObdStep::OBD_STEP_MODULES_MAKE && this->obd_pass_ != ObdStep::OBD_STEP_MAKE_HEADER &&
        this->obd_pass_ != ObdStep::OBD_STEP_MAKE_ASK && this->obd_pass_ != ObdStep::OBD_STEP_MAKE_ALL &&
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
        this->obd_pass_ = ObdStep::OBD_STEP_MODULES_MAKE;
        this->send_(Command::OBD_CODES_MODULES);
        return;
      case ObdStep::OBD_STEP_MODULES_MAKE:
        this->obd_pass_ = ObdStep::OBD_STEP_MODULES_OFF;
#ifdef USE_TEXT_SENSOR
        // The make's own fault codes, once a start like the logs by module: only
        // for a make the VIN identifies, and only of modules that answered 0101
        if (this->obd_survey_) {
          this->obd_make_list_ = VOLVO_MODULES;
          this->obd_make_list_count_ = sizeof(VOLVO_MODULES);
        } else {
          this->obd_make_list_ = this->obd_make_modules_;
          this->obd_make_list_count_ = this->obd_make_count_;
        }
        this->obd_survey_ = false;
        if (this->make_fault_codes_ != nullptr && this->obd_make_list_count_ != 0 &&
            ::freematics::obd_make(this->obd_car_.vin) == ::freematics::ObdMake::OBD_MAKE_VOLVO) {
          this->obd_make_index_ = 0;
          this->obd_make_answered_ = 0;
          this->obd_make_text_[0] = '\0';
          this->obd_pass_ = ObdStep::OBD_STEP_MAKE_HEADER;
          if (this->obd_header_bytes_ == 0 && this->obd_make_count_ != 0) {
            // First, once a boot: does a standard request to one module that
            // answers OBD-II reach only that module, in the short form or the long?
            this->obd_probe_module_ = this->obd_make_modules_[0];
            this->obd_probe_bytes_ = 3;
            this->obd_pass_ = ObdStep::OBD_STEP_PROBE_PRIORITY;
          }
        }
#endif
        continue;
      case ObdStep::OBD_STEP_PROBE_PRIORITY:
        this->obd_pass_ = ObdStep::OBD_STEP_PROBE_HEADER;
        this->send_(Command::OBD_PRIORITY);
        return;
      case ObdStep::OBD_STEP_PROBE_HEADER:
        this->obd_pass_ = ObdStep::OBD_STEP_PROBE_ASK;
        this->send_(Command::OBD_HEADER_MODULE);
        return;
      case ObdStep::OBD_STEP_PROBE_ASK:
        this->send_(Command::OBD_PROBE_STATUS);  // its answer picks the next step
        return;
      case ObdStep::OBD_STEP_MAKE_HEADER:
        if (this->obd_header_bytes_ == 0xFF) {
          // Neither form reaches one module: asking each would only repeat the functional request
          this->obd_pass_ = ObdStep::OBD_STEP_MAKE_ALL;
          continue;
        }
        if (this->obd_make_index_ >= this->obd_make_list_count_) {
          this->obd_pass_ = ObdStep::OBD_STEP_MAKE_ALL;
          continue;
        }
        this->obd_pass_ = ObdStep::OBD_STEP_MAKE_ASK;
        this->send_(Command::OBD_HEADER_MODULE);
        return;
      case ObdStep::OBD_STEP_MAKE_ASK:
        this->obd_pass_ = ObdStep::OBD_STEP_MAKE_HEADER;
        this->send_(Command::OBD_MAKE_CODES_MODULES);
        this->obd_make_index_++;
        return;
      case ObdStep::OBD_STEP_MAKE_ALL:
        this->obd_pass_ = ObdStep::OBD_STEP_MODULES_OFF;
        this->obd_make_publish_();
        this->send_(Command::OBD_HEADER_ALL);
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
        this->obd_pass_ = ObdStep::OBD_STEP_PERMANENT;
#ifdef USE_TEXT_SENSOR
        if (this->pending_fault_codes_ != nullptr && this->obd_pending_due_) {
          this->send_(Command::OBD_PENDING);
          return;
        }
#endif
        continue;
      case ObdStep::OBD_STEP_PERMANENT:
        this->obd_pass_ = ObdStep::OBD_STEP_FUEL;
#ifdef USE_TEXT_SENSOR
        if (this->permanent_fault_codes_ != nullptr && this->obd_permanent_due_) {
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
  if (cmd == Command::OBD_PRIORITY) {
    // Only for the log: either way the probe goes on
    ESP_LOGI(TAG, "OBD: ATCP18 answered: %s", reply);
    this->obd_next_at_ = now_ms();
    return;
  }
  if (cmd == Command::OBD_PROBE_STATUS) {
    // Which modules answered a request meant for one (headers are on: each answer starts with its CAN ID)
    char own[9];
    std::snprintf(own, sizeof(own), "18DAF1%02X", this->obd_probe_module_);
    uint8_t found[3];
    uint8_t ids = ::freematics::uds_module_addresses(reply, found, 3);
    bool mine = std::strstr(reply, own) != nullptr;
    const char *meaning = ids == 0 ? LOG_STR_LITERAL("no module answered")
                          : (mine && ids == 1)
                              ? LOG_STR_LITERAL("only that module answered: this form reaches one module")
                              : LOG_STR_LITERAL("other modules answered too: this form doesn't reach one module");
    ESP_LOGI(TAG, "OBD: 0101 to module %02X with the %u-byte address: %s (%s)", this->obd_probe_module_,
             this->obd_probe_bytes_, meaning, reply);
    if (mine && ids == 1) {
      this->obd_header_bytes_ = this->obd_probe_bytes_;
      this->obd_pass_ = ObdStep::OBD_STEP_MAKE_HEADER;
    } else if (this->obd_probe_bytes_ == 3) {
      this->obd_probe_bytes_ = 4;
      this->obd_pass_ = ObdStep::OBD_STEP_PROBE_HEADER;
    } else {
      this->obd_header_bytes_ = 0xFF;
      ESP_LOGI(TAG, "OBD: the co-processor reaches no single module with either form; no Volvo fault codes by "
                    "module");
      this->obd_pass_ = ObdStep::OBD_STEP_MAKE_ALL;
    }
    this->obd_next_at_ = now_ms();
    return;
  }
  if (cmd == Command::OBD_HEADER_MODULE || cmd == Command::OBD_HEADER_ALL) {
    bool ok = std::strstr(reply, "OK") != nullptr;
    if (ok) {
      this->obd_header_one_ = cmd == Command::OBD_HEADER_MODULE;
      if (cmd == Command::OBD_HEADER_MODULE)
        this->obd_header_long_ =
            (this->obd_pass_ == ObdStep::OBD_STEP_PROBE_ASK ? this->obd_probe_bytes_ : this->obd_header_bytes_) == 4;
    } else if (cmd == Command::OBD_HEADER_ALL) {
      this->obd_stop_("the co-processor refused to address every module again", reply);
      return;
    } else if (this->obd_pass_ == ObdStep::OBD_STEP_PROBE_ASK && this->obd_probe_bytes_ == 3) {
      ESP_LOGI(TAG, "OBD: the co-processor refused the 3-byte address (%s); trying 4 bytes", reply);
      this->obd_probe_bytes_ = 4;
      this->obd_pass_ = ObdStep::OBD_STEP_PROBE_HEADER;
    } else {
      ESP_LOGI(TAG, "OBD: the co-processor doesn't address one module (%s); no Volvo fault codes", reply);
      this->obd_header_bytes_ = 0xFF;
      this->obd_make_index_ = this->obd_make_list_count_;  // no more modules
      this->obd_pass_ = this->obd_header_one_ ? ObdStep::OBD_STEP_MAKE_ALL : ObdStep::OBD_STEP_MODULES_OFF;
    }
    this->obd_next_at_ = now_ms();
    return;
  }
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
    if (cmd == Command::OBD_RESET) {
      this->obd_headers_on_ = false;
      this->obd_header_one_ = false;
    }
    // ATZ resets only the OBD side: the GNSS keeps its fix (Freematics'
    // telelogger sends it mid-drive and never restarts the GNSS after)
    if (cmd == Command::OBD_PROTOCOL)
      this->obd_ready_ = true;
    this->obd_next_at_ = now_ms();
    return;
  }
  if (cmd == Command::OBD_MAKE_CODES_MODULES) {
    this->obd_make_codes_(reply);
    return;
  }
  if (cmd == Command::OBD_STATUS_MODULES)
    this->obd_make_count_ = ::freematics::uds_module_addresses(reply, this->obd_make_modules_, 3);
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
