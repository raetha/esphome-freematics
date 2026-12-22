#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/icm426xx/icm426xx.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

#include "crash.h"

namespace esphome::crash_detection {

/// Crashes and rollovers from a motion sensor's samples (crash.h), while
/// armed: during trips (set_trip_armed()), or always (set_always_armed()), but
/// never in the first moments after power-up. The gyroscope is on while armed.
class CrashDetection final : public Component {
 public:
  explicit CrashDetection(icm426xx::ICM426xxComponent *imu) : imu_(imu) {}

  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_delta_v_threshold(float kmh) { this->delta_v_kmh_ = kmh; }
  void set_rollover_angle(float deg) { this->rollover_deg_ = deg; }
  void set_startup_delay(uint32_t ms) { this->startup_delay_ms_ = ms; }
  void set_always_armed(bool always) { this->always_armed_ = always; }
  void set_use_gyroscope(bool use) { this->use_gyro_ = use; }
#ifdef USE_SENSOR
  void set_delta_v_sensor(sensor::Sensor *s) { this->delta_v_sensor_ = s; }
  void set_peak_sensor(sensor::Sensor *s) { this->peak_sensor_ = s; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_rollover_binary_sensor(binary_sensor::BinarySensor *s) { this->rollover_sensor_ = s; }
#endif

  /// Armed for a trip (the trip tracker's call), from the next sample on.
  void set_trip_armed(bool armed) { this->trip_armed_ = armed; }
  bool is_armed() const { return this->armed_; }

  /// Each crash: its largest change of speed (km/h) and peak acceleration beyond gravity (g).
  template<typename F> void add_on_crash_callback(F &&callback) {
    this->crash_callbacks_.add(std::forward<F>(callback));
  }
  /// Each rollover: the tilt from upright when it passed the rollover angle (degrees).
  template<typename F> void add_on_rollover_callback(F &&callback) {
    this->rollover_callbacks_.add(std::forward<F>(callback));
  }

 protected:
  void on_sample_(const movement::Sample &accel, const movement::Sample *gyro, bool clipped);

  icm426xx::ICM426xxComponent *imu_;
  CallbackManager<void(float, float)> crash_callbacks_;
  CallbackManager<void(float)> rollover_callbacks_;
#ifdef USE_SENSOR
  sensor::Sensor *delta_v_sensor_{nullptr};
  sensor::Sensor *peak_sensor_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *rollover_sensor_{nullptr};
#endif
  crash_logic::Detector detector_;
  float delta_v_kmh_{8};
  float rollover_deg_{60};
  uint32_t startup_delay_ms_{15000};
  bool always_armed_{false};
  bool use_gyro_{true};
  bool trip_armed_{false};
  bool started_{false};  // the start-up delay has passed
  bool armed_{false};
};

}  // namespace esphome::crash_detection
