#pragma once

#include <memory>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/i2c/i2c.h"
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

#include "motion.h"

namespace esphome::icm426xx {

/// TDK's ICM-426xx motion sensors (the ICM-42627 so far: others are refused by
/// their WHO_AM_I until someone tests them). Awake, the accelerometer, and the
/// gyroscope while something wants it, stream 100 samples a second through the
/// chip's FIFO: a motion binary sensor is on while the device is being moved,
/// sensors report acceleration, rotation and the chip's temperature, and
/// listeners get every sample. Before deep sleep, arm_wake() leaves it in
/// low-power wake-on-motion, which woke_by_motion() reads after the next start.
class ICM426xx : public PollingComponent, public i2c::I2CDevice {
 public:
  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;

  void set_motion_threshold(float g) { this->motion_g_ = g; }
  void set_motion_hold(uint32_t ms) { this->motion_hold_ms_ = ms; }
#ifdef USE_BINARY_SENSOR
  void set_motion_binary_sensor(binary_sensor::BinarySensor *s) { this->motion_sensor_ = s; }
#endif
#ifdef USE_SENSOR
  void set_temperature_sensor(sensor::Sensor *s) { this->temperature_sensor_ = s; }
  void set_accel_sensors(sensor::Sensor *x, sensor::Sensor *y, sensor::Sensor *z) {
    this->accel_sensors_[0] = x;
    this->accel_sensors_[1] = y;
    this->accel_sensors_[2] = z;
  }
  /// Gyroscope sensors keep the gyroscope on whenever the sensor streams.
  void set_gyro_sensors(sensor::Sensor *x, sensor::Sensor *y, sensor::Sensor *z) {
    this->gyro_sensors_[0] = x;
    this->gyro_sensors_[1] = y;
    this->gyro_sensors_[2] = z;
    this->gyro_always_ = x != nullptr || y != nullptr || z != nullptr;
  }
#endif

  /// Every sample, 100 a second: acceleration (g) and, while the gyroscope is
  /// on, rotation (degrees a second; nullptr while it's off). clipped: an
  /// acceleration axis reached the end of the range (+-16 g).
  template<typename F> void add_on_sample_callback(F &&callback) {
    this->sample_callbacks_.add(std::forward<F>(callback));
  }
  /// Whether a listener wants the gyroscope (it costs about 0.6 mA); taken at the next loop().
  void request_gyro(bool on) { this->gyro_requested_ = on; }

  /// Whether a supported sensor answered.
  bool is_present() const { return this->present_; }
  /// Loop time of the last movement; 0: none since start.
  uint32_t last_motion_ms() const { return this->last_motion_ms_; }

  /// After a timer wake from deep sleep, before the first loop(): whether the
  /// sensor's wake-on-motion flag is set (reading clears it). Wake-on-motion
  /// stays armed until the first loop(), which counts the flag as movement.
  bool woke_by_motion();
  /// Before deep sleep: low-power wake-on-motion at this threshold (0: the
  /// accelerometer off). Takes about a quarter of a second; wake_armed() says when done.
  void arm_wake(float threshold_g);
  bool wake_armed() const { return this->wake_state_ == WakeState::WAKE_STATE_ARMED; }

 protected:
  bool detect_();
  bool start_();
  bool stream_();
  bool power_();
  void read_fifo_();
  void moved_(uint32_t now);
  bool put_(uint8_t reg, uint8_t value);

  enum class WakeState : uint8_t { WAKE_STATE_NONE, WAKE_STATE_ARMING, WAKE_STATE_ARMED, WAKE_STATE_FAILED };

  CallbackManager<void(const motion::Sample &, const motion::Sample *, bool)> sample_callbacks_;
  std::unique_ptr<uint8_t[]> fifo_;  // NOLINT(cppcoreguidelines-avoid-c-arrays)
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *motion_sensor_{nullptr};
#endif
#ifdef USE_SENSOR
  sensor::Sensor *temperature_sensor_{nullptr};
  sensor::Sensor *accel_sensors_[3]{};  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  sensor::Sensor *gyro_sensors_[3]{};   // NOLINT(cppcoreguidelines-avoid-c-arrays)
#endif
  motion::Sample last_accel_{NAN, NAN, NAN};
  motion::Sample last_gyro_{NAN, NAN, NAN};
  motion::Analyzer analyzer_;
  float motion_g_{0.1f};
  uint32_t motion_hold_ms_{10000};
  uint32_t last_motion_ms_{0};
  uint32_t last_read_ms_{0};
  uint8_t fifo_errors_{0};
  uint8_t settle_{0};       // samples still to ignore after the accelerometer starts
  uint8_t gyro_settle_{0};  // gyroscope samples still to ignore after it starts
  WakeState wake_state_{WakeState::WAKE_STATE_NONE};
  bool present_{false};
  bool started_{false};  // the first loop() has started streaming
  bool streaming_{false};
  bool woke_moving_{false};
  bool gyro_always_{false};     // gyroscope sensors are configured
  bool gyro_requested_{false};  // a listener wants the gyroscope
  bool gyro_on_{false};         // the gyroscope streams now
};

template<typename... Ts> class ArmWakeAction : public Action<Ts...>, public Parented<ICM426xx> {
 public:
  TEMPLATABLE_VALUE(float, threshold)
  void play(const Ts &...x) override { this->parent_->arm_wake(this->threshold_.value(x...)); }
};

}  // namespace esphome::icm426xx
