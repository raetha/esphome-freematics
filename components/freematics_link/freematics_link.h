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

namespace esphome::freematics_link {

using ::freematics::Fix;

/// The commands this component may send. All are answered by the co-processor
/// itself; none reaches the vehicle bus. There is deliberately no way to send
/// anything else. The OBD_* ones, compiled in only for configs that listen to
/// the OBD port, set the co-processor up to listen and start and stop
/// listening: none is a request to the car.
enum class Command : uint8_t {
  NONE,
  IDENTIFY,
  BATTERY,
  GNSS_ON,
  GNSS_READ,
  GNSS_OFF,
  LOW_POWER,
#ifdef USE_FREEMATICS_OBD_LISTEN
  OBD_ECHO_OFF,      // ATE0
  OBD_HEADERS_ON,    // ATH1: each frame with its CAN ID
  OBD_SILENT,        // ATCSM1: silent monitoring, if the co-processor has it
  OBD_PROTOCOL,      // ATSP6: ISO 15765-4, 500 kbit/s, 11-bit IDs, fixed rather than detected
  OBD_MONITOR,       // ATM1: listen
  OBD_MONITOR_STOP,  // ATM0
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
#endif

  /// The latest usable fix, and whether there is one.
  bool has_fix() const { return this->has_fix_; }
  const Fix &last_fix() const { return this->last_fix_; }
  /// The co-processor's version (14 for 1.4), 0 until known.
  int version() const { return this->version_number_; }

  /// Before the ESP32 sleeps: switch the GNSS off (ATGPSOFF) and put the
  /// co-processor in its low-power mode (ATLP), as the stock firmware's
  /// standby does; polling stops. A reset (the next boot) wakes it again.
  void enter_standby();
  /// True once both commands have been sent (answered or not).
  bool in_standby() const { return this->state_ == State::STANDBY; }

  Trigger<Fix> *get_fix_trigger() { return &this->fix_trigger_; }

#ifdef USE_FREEMATICS_OBD_LISTEN
  /// Listen to the OBD port's CAN bus for this long, sending nothing to the
  /// car: GNSS polling pauses meanwhile, and the co-processor is reset after.
  /// Starts once the link is running; ignored while listening or in standby.
  void obd_listen(uint32_t ms);
#endif

 protected:
  void send_(Command cmd);
  void log_no_reply_();
  void handle_reply_(Command cmd, const char *reply);
  void handle_fix_(const char *reply);
#ifdef USE_FREEMATICS_OBD_LISTEN
  void obd_step_(uint32_t now);
  void obd_line_(const char *line);
  void obd_summary_();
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
#endif

  enum class State : uint8_t {
    RESETTING,
    IDENTIFYING,
    GNSS_STARTING,
    RUNNING,
    GNSS_RESTARTING,
    STANDBY_GNSS_OFF,
    STANDBY_LOW_POWER,
    STANDBY,
#ifdef USE_FREEMATICS_OBD_LISTEN
    OBD_SETTING_UP,
    OBD_LISTENING,
    OBD_STOPPING,
#endif
  };
  State state_{State::RESETTING};
  Command pending_{Command::NONE};
  uint32_t sent_at_{0};
  uint32_t state_since_{0};
  uint32_t last_gnss_{0};
  uint32_t last_battery_{0};
  uint8_t identify_tries_{0};
  // Diagnostics: every byte received since boot, and GNSS reads in a row with no reply.
  uint32_t rx_total_{0};
  uint32_t gnss_replies_{0};
  uint16_t gnss_misses_{0};
  bool fix_now_{false};  // the latest reply held a usable fix
  static constexpr uint32_t FIX_LOST_LOG = 30000;
  uint32_t fix_lost_at_{0};
  bool fix_loss_logged_{false};

  char rx_[256]{};
  size_t rx_len_{0};

  bool has_fix_{false};
  Fix last_fix_{};
  int version_number_{0};

  Trigger<Fix> fix_trigger_;

#ifdef USE_FREEMATICS_OBD_LISTEN
  static constexpr size_t OBD_IDS = 48;  // distinct CAN IDs counted; more are only added up
  struct ObdId {
    uint32_t id;
    uint32_t count;
    uint8_t data[8];
    uint8_t len;
  };
  ObdId obd_ids_[OBD_IDS]{};
  uint32_t obd_listen_ms_{0};  // requested listening time; 0: none waiting
  uint32_t obd_frames_{0};
  uint32_t obd_other_lines_{0};
  uint32_t obd_unlisted_frames_{0};
  uint8_t obd_id_count_{0};
  uint8_t obd_step_index_{0};
  bool obd_standby_after_{false};  // standby was asked for while listening
#endif
};

#ifdef USE_FREEMATICS_OBD_LISTEN
template<typename... Ts> class ObdListenAction : public Action<Ts...>, public Parented<FreematicsLink> {
 public:
  TEMPLATABLE_VALUE(uint32_t, duration)
  void play(const Ts &...x) override { this->parent_->obd_listen(this->duration_.value(x...)); }
};
#endif

}  // namespace esphome::freematics_link
