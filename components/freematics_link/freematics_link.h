#pragma once

#include "esphome/components/uart/uart.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif

#include "link_parse.h"
#include "listen.h"
#include "obd_parse.h"
#include "esphome/core/preferences.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#ifdef USE_MODEM
#include "esphome/components/modem/modem_component.h"
#endif
#ifdef USE_MODEM_SUPERVISOR
#include "esphome/components/modem_supervisor/modem_supervisor.h"
#endif

#ifndef FREEMATICS_OBD_PROTOCOL
#define FREEMATICS_OBD_PROTOCOL 0  // auto
#endif

#ifndef FREEMATICS_OBD_ASK
#define FREEMATICS_OBD_ASK true
#endif

namespace esphome::freematics_link {

/// For the board's packages, which work with Wi-Fi, cellular or both: whether
/// each is connected, false when the configuration doesn't have it (an id()
/// in a lambda would fail validation without it, even inside an #ifdef).
inline bool on_wifi() {
#ifdef USE_WIFI
  return wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected();
#else
  return false;
#endif
}
/// Whether the configuration has cellular at all (network-cellular.yaml).
constexpr bool has_cellular() {
#ifdef USE_MODEM
  return true;
#else
  return false;
#endif
}
inline bool on_cellular() {
#ifdef USE_MODEM
  return modem::global_modem_component != nullptr && modem::global_modem_component->is_connected();
#else
  return false;
#endif
}
/// A SIM's first registration is awaited (modem_supervisor): nothing should cut
/// the module's search short. False without cellular.
inline bool cellular_first_registration() {
#ifdef USE_MODEM_SUPERVISOR
  auto *cell = modem_supervisor::global_modem_supervisor;
  return cell != nullptr && cell->waiting_first_registration();
#else
  return false;
#endif
}
/// Before deep sleep: power the cellular module down if it was ever started
/// (modem_supervisor's power_down()). False when there was nothing to do.
inline bool cellular_power_down() {
#ifdef USE_MODEM_SUPERVISOR
  auto *cell = modem_supervisor::global_modem_supervisor;
  if (cell == nullptr || !cell->answered())
    return false;
  cell->power_down();
  return true;
#else
  return false;
#endif
}

using ::freematics::Fix;

/// The commands this component may send. There is deliberately no way to send
/// anything else. The co-processor answers all of them itself except the
/// standard OBD-II requests, compiled in only for configs that read the car's
/// values (obd_read), which are read-only.
enum class Command : uint8_t {
  NONE,
  IDENTIFY,
  BATTERY,
  GNSS_ON,
  GNSS_READ,
  GNSS_OFF,
  LOW_POWER,
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  // Listening to the car's bus, in this order: all answered by the co-processor, none a request to the car
  LISTEN_ECHO_OFF,  // ATE0
  LISTEN_HEADERS,   // ATH1: with CAN IDs
  LISTEN_PROTOCOL,  // ATSP<n>
  LISTEN_FILTER,    // ATCF 0
  LISTEN_MASK,      // ATCM 0: with both, every ID (without them it hands over nothing)
  LISTEN_ON,        // ATM1
  LISTEN_OFF,       // ATM0
#endif
#ifdef USE_FREEMATICS_OBD
  // The answers of every module, and nothing else, before a request made the new way (obd_all_)
  ANSWERS_FILTER,  // ATCF 18DAF100, or 7E8
  ANSWERS_MASK,    // ATCM 1FFFFF00, or 7F8
  OBD_ECHO_OFF,    // ATE0 (every OBD_* command comes after this one)
  OBD_RESET,       // ATZ: resets the co-processor's OBD side, as Freematics' library does before anything else
  OBD_PROTOCOL,    // ATSP<n> (obd_protocol, ISO 15765-4): set, or found by asking 0100 on each 500 kbit/s format
#endif
#ifdef USE_FREEMATICS_OBD
  // Standard OBD-II requests, read-only (services 01, 03, 07, 09): these do reach the car
  OBD_HEADERS_OFF,     // ATH0: answers without CAN IDs, long answers as numbered lines
  OBD_SUPPORTED,       // 0100, 0120 ... 01A0: the supported-PID lists (obd_list_ says which)
  OBD_STATUS,          // 0101: check engine light, stored fault count
  OBD_FUEL,            // 012F: fuel level
  OBD_HYBRID,          // 015B: hybrid/EV battery remaining
  OBD_ODOMETER,        // 01A6: odometer
  OBD_OUTSIDE,         // 0146: outside (ambient air) temperature
  OBD_CODES,           // 03: stored fault codes
  OBD_PENDING,         // 07: pending fault codes
  OBD_PERMANENT,       // 0A: permanent fault codes (cleared only by the car, once it has seen the fault gone)
  OBD_VIN,             // 0902: VIN
  OBD_SPEED,           // 010D: vehicle speed (the check during a trip that stands still)
  OBD_MODULE_VOLTAGE,  // 0142: the control module's voltage, the car's own battery reading
  // The same requests for fault codes, each the first after a reset: every module's answer comes, not only two
  OBD_CODES_ALL,
  OBD_PENDING_ALL,
  OBD_PERMANENT_ALL,
  OBD_OPENING_ALL,  // 0100, on its own: set_obd_opening()
#endif
};

class FreematicsLink final : public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  // Just after sensors (DATA): an early on_boot check can then read the battery
  // voltage and go back to sleep before this resets the co-processor (standby).
  float get_setup_priority() const override { return setup_priority::DATA - 1.0f; }

  void set_reset_pin(GPIOPin *pin) { this->reset_pin_ = pin; }
  void set_gnss_interval(uint32_t ms) { this->gnss_interval_ = ms; }
  void set_battery_interval(uint32_t ms) { this->battery_interval_ = ms; }
  /// Switch the GNSS off and on again after this long without a fix (0: never),
  /// as the stock firmware does for a receiver that stopped producing fixes.
  void set_gnss_restart(uint32_t ms) { this->gnss_restart_ = ms; }
  /// The esphome-freematics commit the firmware was built from, for the log.
  void set_source(const char *source) { this->source_ = source; }
#ifdef USE_SENSOR
  void set_latitude_sensor(sensor::Sensor *s) { this->latitude_ = s; }
  void set_longitude_sensor(sensor::Sensor *s) { this->longitude_ = s; }
  void set_altitude_sensor(sensor::Sensor *s) { this->altitude_ = s; }
  void set_speed_sensor(sensor::Sensor *s) { this->speed_ = s; }
  void set_course_sensor(sensor::Sensor *s) { this->course_ = s; }
  void set_satellites_sensor(sensor::Sensor *s) { this->satellites_ = s; }
  void set_hdop_sensor(sensor::Sensor *s) { this->hdop_ = s; }
  void set_battery_voltage_sensor(sensor::Sensor *s) { this->battery_voltage_ = s; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_fix_binary_sensor(binary_sensor::BinarySensor *s) { this->fix_ = s; }
#endif
#ifdef USE_TEXT_SENSOR
  void set_version_text_sensor(text_sensor::TextSensor *s) { this->version_ = s; }
  void set_device_id_text_sensor(text_sensor::TextSensor *s) { this->device_id_sensor_ = s; }
#endif

  /// The latest usable fix, and whether there is one.
  bool has_fix() const { return this->has_fix_; }
  const Fix &last_fix() const { return this->last_fix_; }
  /// The co-processor's version (14 for 1.4), 0 until known.
  int version() const { return this->version_number_; }
  /// The 8-character ID Freematics' own firmware gave this dongle, from the
  /// ESP32's factory MAC address: its users know it by this. Ready any time,
  /// before setup() too.
  const char *device_id();

  /// Before the ESP32 sleeps: switch the GNSS off (ATGPSOFF) and put the
  /// co-processor in its low-power mode (ATLP), as the stock firmware's
  /// standby does; polling stops. A reset (the next boot) wakes it again.
  void enter_standby();
  /// True once both commands have been sent (answered or not).
  bool in_standby() const { return this->state_ == State::STANDBY; }

  /// For a bench test (obd_bench): hands the co-processor and this UART over, and
  /// this component leaves both alone, GNSS included. False when it's busy, not
  /// started yet or in standby: try again.
  bool borrow();
  /// False once given back, or once the device goes to sleep.
  bool borrowed() const { return this->state_ == State::BORROWED; }
  /// Reset the co-processor and carry on as after a power-on.
  void give_back();
  /// While borrowed: hold the co-processor in reset, or let it start.
  void hold_reset(bool held) {
    if (this->reset_pin_ != nullptr)
      this->reset_pin_->digital_write(!held);
  }

  /// What the car's broadcasts say (a car's file). Both false until it has been
  /// heard, and always in a configuration that doesn't listen.
  bool car_on() { return this->car_state_() == ::freematics::CarState::CAR_STATE_ON; }
  bool car_off() { return this->car_state_() == ::freematics::CarState::CAR_STATE_OFF; }
  /// Whether the configuration has a car's file, so knows what the car broadcasts.
  static constexpr bool listens() {
#ifdef USE_FREEMATICS_LISTEN
    return true;
#else
    return false;
#endif
  }
  /// Listen from now on, or stop: stopping resets the co-processor, so it isn't a
  /// working node on the car's bus any more. The GNSS restarts with it.
  void listen(bool on) { this->listen_wanted_ = on && listens(); }
  /// The car's own speed in km/h; NaN when it isn't heard.
  float car_speed_kmh();
#ifdef USE_FREEMATICS_LISTEN
  void set_vin_id(uint32_t id) { this->listener_.set_vin_id(id); }
  void set_car_on_id(uint32_t id) { this->listener_.set_car_on_id(id); }
  void set_listen_signal(::freematics::ListenValue value, const ::freematics::ListenSignal &signal) {
    this->listener_.set_signal(value, signal);
  }
#endif

  Trigger<Fix> *get_fix_trigger() { return &this->fix_trigger_; }

  /// Volts to add to the dongle's own battery reading (its ADC), kept in
  /// flash: learned from what the car itself reports during OBD readings (0142,
  /// the control module voltage), or until it has, from the co-processor's
  /// reading (ATRV, every battery_interval while awake, no bus request), which
  /// tracks the car's within about 0.15 V. 0 until learned. Ready before setup()
  /// too (a sleep check reads it at boot).
  float battery_offset();
  /// The reading battery_offset() is added to, which it's learned for.
  void set_corrected_voltage(sensor::Sensor *s) { this->corrected_voltage_ = s; }

 protected:
  void learn_offset_(float reference, bool from_car);

 public:
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  void set_hybrid_ev_battery_sensor(sensor::Sensor *s) { this->hybrid_ev_battery_ = s; }
  void set_odometer_sensor(sensor::Sensor *s) { this->odometer_ = s; }
#ifdef USE_TEXT_SENSOR
  void set_vin_text_sensor(text_sensor::TextSensor *s) { this->vin_ = s; }
#endif
#endif
#ifdef USE_FREEMATICS_OBD
  /// The 12 V reading that tells the OBD port's power from USB: below min_v
  /// the dongle is on USB, with no car to ask. At or above on_v the car's 12 V
  /// system is charging, so the car is on: it's asked only once the reading has
  /// reached on_v since obd_allow_again() last ran (between trips), so a car
  /// moved while off (towed) is never asked.
  void set_obd_settle(uint32_t ms) { this->obd_settle_ = ms; }
  /// Testing (packages/bench-obd-opening.yaml): each start's first request is
  /// one 0100, sent alone, and nothing more goes out for a minute after it.
  void set_obd_opening(bool opening) { this->obd_opening_ = opening; }
  /// It waits until the car says it does this many km/h, and less than below
  /// (0: no limit; a car that isn't listened to isn't waited for).
  void set_obd_opening_speed(float kmh, float below) {
    this->obd_opening_speed_ = kmh;
    this->obd_opening_below_ = below;
  }
  void set_obd_voltage(sensor::Sensor *s, float min_v, float on_v) {
    this->obd_voltage_ = s;
    this->obd_min_voltage_ = min_v;
    this->obd_on_voltage_ = on_v;
  }
  void set_fuel_level_sensor(sensor::Sensor *s) { this->fuel_level_ = s; }
  void set_outside_temperature_sensor(sensor::Sensor *s) { this->outside_temperature_ = s; }
  void set_fault_count_sensor(sensor::Sensor *s) { this->fault_count_ = s; }
#ifdef USE_BINARY_SENSOR
  void set_check_engine_binary_sensor(binary_sensor::BinarySensor *s) { this->check_engine_ = s; }
#endif
#ifdef USE_TEXT_SENSOR
  void set_fault_codes_text_sensor(text_sensor::TextSensor *s) { this->fault_codes_ = s; }
  void set_pending_fault_codes_text_sensor(text_sensor::TextSensor *s) { this->pending_fault_codes_ = s; }
  void set_permanent_fault_codes_text_sensor(text_sensor::TextSensor *s) { this->permanent_fault_codes_ = s; }
#endif
  /// One pass of standard OBD-II requests, one at a time, 2 s apart: the
  /// VIN after a power-on, the supported-PID lists for a new car, then the
  /// values with an entity; pending fault codes only when pending is true (they
  /// have no count to say whether asking is worth it: once a trip is enough); a
  /// pass refused or ended before them leaves them to the next one.
  /// Then the co-processor is reset: from its first request until then it sends
  /// "0100" to the car by itself every 1.5 s (docs/vehicle-data.md).
  /// False when refused: on USB power, in standby, before the car has been on for
  /// 3 minutes, or after an error answer (until obd_allow_again() or the next restart).
  bool obd_read(bool pending = true);
  /// Lets the car be asked again after an error answer or a timeout stopped
  /// all requests, and forgets that the car was seen on; obd-read.yaml calls
  /// it while the car is parked, so both last one trip.
  void obd_allow_again();

  /// What the last check (obd_check) found.
  struct ObdCheck {
    uint16_t count;  // checks finished since boot: a new one changes it
    bool answered;   // the car answered with a value
    float speed_kmh;
    float energy_percent;  // fuel level, or the hybrid/EV battery for a car without one
    /// Switched off: no answer, or its fuel or battery reading 0 (as a car just
    /// switched off answers).
    bool off() const { return !this->answered || this->energy_percent == 0.0f; }
  };
  /// A short check while a trip stands still, two requests 2 s apart:
  /// vehicle speed (010D), then fuel level (012F), or the hybrid/EV battery
  /// (015B) for a car without one. Nothing is published; the result is
  /// obd_check_result(). False when refused, as obd_read() is, or before a
  /// first reading has found the car and the values it answers.
  bool obd_check();
  const ObdCheck &obd_check_result() const { return this->obd_check_; }
#endif

 protected:
  void send_(Command cmd);
  void reset_();
  void log_no_reply_();
  void handle_reply_(Command cmd, const char *reply);
  void handle_fix_(const char *reply);
  ::freematics::CarState car_state_();
  /// Whether the car's broadcasts gave this value, so it needn't be asked for.
  bool heard_(::freematics::ListenValue value) const;
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  void read_lines_();
  void handle_line_();
  void listen_ended_();
  void listen_next_(uint32_t now);
  void take_vin_(const char *vin);
#endif
#ifdef USE_FREEMATICS_LISTEN
  void publish_heard_();
#endif
#ifdef USE_FREEMATICS_OBD
  bool obd_can_ask_(bool quiet);
  bool obd_opening_due_() const;
  bool obd_opening_speed_ok_();
  bool obd_opening_go_(uint32_t now);
  void obd_open_();
  /// What the car does as something is about to be asked, from its broadcasts.
  void log_car_(const char *when);
  void obd_send_next_();
  void obd_check_done_();
  bool obd_all_next_(uint32_t now);
  void obd_all_answer_(Command cmd, const char *reply);
  void compare_voltage_(float car);
  void obd_answer_(Command cmd, const char *reply);
  void obd_stop_(const char *why, const char *reply);
  bool obd_wants_status_() const;
  /// Publishes the codes a reply holds; returns how many.
  uint8_t obd_publish_codes_(text_sensor::TextSensor *sensor, uint8_t service);
  void obd_take_codes_();
#endif

  GPIOPin *reset_pin_{nullptr};
  uint32_t gnss_interval_{2000};
  uint32_t battery_interval_{60000};
  uint32_t gnss_restart_{600000};
  const char *source_{"unknown"};
  uint32_t gnss_since_{0};  // loop time of the last good fix, or of switching the GNSS on
  uint16_t gnss_restarts_{0};
#ifdef USE_SENSOR
  sensor::Sensor *latitude_{nullptr};
  sensor::Sensor *longitude_{nullptr};
  sensor::Sensor *altitude_{nullptr};
  sensor::Sensor *speed_{nullptr};
  sensor::Sensor *course_{nullptr};
  sensor::Sensor *satellites_{nullptr};
  sensor::Sensor *hdop_{nullptr};
  sensor::Sensor *battery_voltage_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *fix_{nullptr};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *version_{nullptr};
  text_sensor::TextSensor *device_id_sensor_{nullptr};
#endif
  char device_id_[9]{};

  enum class State : uint8_t {
    RESETTING,
    IDENTIFYING,
    GNSS_STARTING,
    RUNNING,
    BORROWED,  // by a bench test: nothing sent or read here
    GNSS_RESTARTING,
    STANDBY_GNSS_OFF,
    STANDBY_LOW_POWER,
    STANDBY,
  };
  State state_{State::RESETTING};
  Command pending_{Command::NONE};
  uint32_t sent_at_{0};
  uint32_t state_since_{0};
  uint32_t last_gnss_{0};
  uint32_t last_battery_{0};
  uint8_t identify_tries_{0};
  bool identified_{false};     // ATI answered since the co-processor's last reset
  bool reset_skipped_{false};  // a software restart: not reset unless it doesn't answer
  // Diagnostics: every byte received since boot, and GNSS reads in a row with no reply.
  uint32_t rx_total_{0};
  uint32_t gnss_replies_{0};
  uint16_t gnss_misses_{0};
  bool fix_now_{false};  // the latest reply held a usable fix
  static constexpr uint32_t FIX_LOST_LOG = 30000;
  uint32_t fix_lost_at_{0};
  bool fix_loss_logged_{false};

  char rx_[512]{};  // eight modules' answers with their IDs are about 300 characters
  size_t rx_len_{0};

  bool has_fix_{false};
  Fix last_fix_{};
  std::optional<Fix> jumped_fix_;
  int version_number_{0};

  Trigger<Fix> fix_trigger_;
  ESPPreferenceObject offset_pref_;
  ESPPreferenceObject offset_source_pref_;
  float coproc_volts_{NAN};  // the co-processor's last ATRV
  sensor::Sensor *corrected_voltage_{nullptr};
  float battery_offset_{0};
  float saved_offset_{0};
  bool offset_loaded_{false};
#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  sensor::Sensor *hybrid_ev_battery_{nullptr};
  sensor::Sensor *odometer_{nullptr};
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *vin_{nullptr};
#endif
  static constexpr uint8_t LISTEN_STEPS = 6;  // the commands from LISTEN_ECHO_OFF to LISTEN_ON
  static constexpr uint16_t LISTEN_MAX_MISSES = 15;
  uint32_t garbled_{0};     // lines that weren't frames to their end, since boot
  uint8_t listen_step_{0};  // how many of the commands have been sent since the last reset
  bool lines_{false};       // frames may come at any time: read line by line
  size_t line_len_{0};
  char line_[512];  // several frames come joined in one line on a busy bus
#endif
#ifdef USE_FREEMATICS_LISTEN
  ::freematics::CarListener listener_;
  ::freematics::CarState car_logged_{::freematics::CarState::CAR_STATE_UNKNOWN};
  bool vin_heard_{false};  // taken since boot
  float engine_logged_{NAN};
#endif
  bool listen_wanted_{false};
  bool offset_from_car_{false};  // learned from the car (0142), which the co-processor's doesn't replace

#if defined(USE_FREEMATICS_OBD) || defined(USE_FREEMATICS_LISTEN)
  // ATSP number in use: the one set, or (auto) the car's last, else 11-bit 500 kbit/s first
  uint8_t obd_protocol_{FREEMATICS_OBD_PROTOCOL != 0 ? FREEMATICS_OBD_PROTOCOL : 6};
#endif

#ifdef USE_FREEMATICS_OBD
  enum class ObdStep : uint8_t {
    OBD_STEP_IDLE,
    OBD_STEP_RESET,
    OBD_STEP_ECHO,
    OBD_STEP_HEADERS,
    OBD_STEP_PROTOCOL,
    OBD_STEP_PROBE,
    OBD_STEP_VIN,
    OBD_STEP_SUPPORTED,
    OBD_STEP_COPROC_VOLTAGE,
    OBD_STEP_MODULE_VOLTAGE,
    OBD_STEP_STATUS,
    OBD_STEP_CODES,
    OBD_STEP_PENDING,
    OBD_STEP_PERMANENT,
    OBD_STEP_FUEL,
    OBD_STEP_HYBRID,
    OBD_STEP_ODOMETER,
    OBD_STEP_OUTSIDE,
    OBD_STEP_DONE,
    OBD_STEP_CHECK_SPEED,
    OBD_STEP_CHECK_ENERGY,
    OBD_STEP_CHECK_DONE,
  };
  static constexpr uint8_t OBD_LISTS = 6;  // 0100 to 01A0
  // What's kept in flash per car: its VIN and which PIDs it answers
  struct ObdCar {
    uint32_t vin_hash;
    uint32_t lists[OBD_LISTS];
    char vin[18];
    uint8_t list_count;  // 0: not read yet for this car
    uint8_t protocol;    // ATSP number the car last answered on (auto), 0: none yet
  };
  ObdCar obd_car_{};
  ESPPreferenceObject obd_pref_;
  ::freematics::ObdMessages obd_msgs_{};
  sensor::Sensor *obd_voltage_{nullptr};
  sensor::Sensor *fuel_level_{nullptr};
  sensor::Sensor *outside_temperature_{nullptr};
  sensor::Sensor *fault_count_{nullptr};
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *check_engine_{nullptr};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *fault_codes_{nullptr};
  text_sensor::TextSensor *pending_fault_codes_{nullptr};
  text_sensor::TextSensor *permanent_fault_codes_{nullptr};
#endif
  float obd_min_voltage_{9.0f};
  float obd_on_voltage_{13.2f};
  uint32_t obd_next_at_{0};  // loop time the next request may go out
  uint32_t obd_settle_{3 * 60 * 1000};
  uint32_t obd_on_since_{0};  // loop time the 12 V last began to say the car is on
  ObdStep obd_pass_{ObdStep::OBD_STEP_IDLE};
  uint8_t obd_list_{0};            // which supported-PID list is being read
  uint8_t obd_stored_faults_{0};   // this pass's 0101 count
  bool obd_ready_{false};          // ATZ, ATE0, ATH0, ATSP<n> sent since the co-processor's last reset
  bool obd_permanent_due_{false};  // as obd_pending_due_, for the permanent codes
  bool obd_pending_due_{false};    // asked for and not yet read: a refused or cut-short pass keeps it
  uint8_t obd_codes_read_{0};      // stored codes the last 03 answer held
  // Asking every module for its fault codes, one request to a reset
  enum class ObdAll : uint8_t {
    OBD_ALL_IDLE,
    OBD_ALL_RESET,
    OBD_ALL_LISTEN,
    OBD_ALL_FILTER,
    OBD_ALL_MASK,
    OBD_ALL_ASK
  };
  static constexpr uint32_t OBD_ALL_LISTEN_MS = 5000;
  static constexpr uint32_t OBD_OPENING_MS = 60 * 1000;  // of listening only, after the opening request
  static constexpr uint8_t OBD_ALL_OPENING = 8;          // obd_all_due_'s bit for it
  ObdAll obd_all_{ObdAll::OBD_ALL_IDLE};
  uint8_t obd_all_due_{0};       // bit 0: stored codes, 1: pending, 2: permanent, 3: the opening request
  bool obd_all_works_{true};     // false: no module answered so this trip, so they're asked the usual way
  uint8_t obd_faults_asked_{0};  // the 0101 count when the stored codes were last asked for
  uint32_t obd_all_since_{0};
  bool obd_opening_{false};
  float obd_opening_speed_{0};
  float obd_opening_below_{0};
  float obd_opening_before_{NAN};       // the speed when it was last looked at, every second
  uint32_t obd_opened_on_{UINT32_MAX};  // obd_on_since_ of the start whose opening request went out
  uint32_t obd_opened_at_{0};           // loop time it was answered
  uint32_t obd_reset_on_{UINT32_MAX};   // obd_on_since_ of the start whose first reset was made, nothing asked
  uint32_t obd_reset_at_{0};            // loop time of the co-processor's last reset
  uint32_t obd_opening_logged_{0};      // loop time obd_opening_before_ was kept
  // With a car's file the readings are 10 minutes apart
  ::freematics::FuelSmoother fuel_smoother_{static_cast<uint8_t>(listens() ? 3 : ::freematics::FuelSmoother::SIZE)};
  bool obd_vin_check_{false};  // read the VIN on this boot's first pass (a power-on: maybe another car)
  bool obd_stopped_{false};    // an error answer: no more requests until a restart
  bool obd_found_{false};      // the car answered 0100 on obd_protocol_ since boot (or it was set)
  bool obd_probing_{false};    // the 0100 in flight is the probe
  uint8_t obd_tries_{0};       // formats tried this pass without an answer
  bool obd_usb_logged_{false};
  bool obd_seen_on_{false};     // the 12 V has reached obd_on_voltage_ since the last obd_allow_again()
  bool obd_off_logged_{false};  // "not seen on" logged since then
  bool obd_checking_{false};    // the pass under way is a check
  ObdCheck obd_check_{0, false, NAN, NAN};
#endif
};

#ifdef USE_FREEMATICS_OBD
template<typename... Ts> class ObdReadAction : public Action<Ts...>, public Parented<FreematicsLink> {
 public:
  void play(const Ts &...x) override { this->parent_->obd_read(); }
};
#endif

}  // namespace esphome::freematics_link
