#pragma once

#include <memory>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/components/motion/motion_component.h"
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

#include "movement.h"

namespace esphome::icm426xx {

// WHO_AM_I values of the supported chips, whose registers used here are the same
static constexpr uint8_t ICM426XX_WHO_AM_I_ICM42627 = 0x20;
static constexpr uint8_t ICM426XX_WHO_AM_I_ICM42605 = 0x42;
static constexpr uint8_t ICM426XX_WHO_AM_I_ICM42688P = 0x47;

// Accelerometer full-scale range: ACCEL_FS_SEL, bits [7:5] of ACCEL_CONFIG0
enum ICM426xxAccelRange : uint8_t {
  ICM426XX_ACCEL_RANGE_16G = 0x00,
  ICM426XX_ACCEL_RANGE_8G = 0x01,
  ICM426XX_ACCEL_RANGE_4G = 0x02,
  ICM426XX_ACCEL_RANGE_2G = 0x03,
};

// Gyroscope full-scale range: GYRO_FS_SEL, bits [7:5] of GYRO_CONFIG0
enum ICM426xxGyroRange : uint8_t {
  ICM426XX_GYRO_RANGE_2000 = 0x00,
  ICM426XX_GYRO_RANGE_1000 = 0x01,
  ICM426XX_GYRO_RANGE_500 = 0x02,
  ICM426XX_GYRO_RANGE_250 = 0x03,
  ICM426XX_GYRO_RANGE_125 = 0x04,
};

// Output data rate: bits [3:0] of ACCEL_CONFIG0 and GYRO_CONFIG0
enum ICM426xxODR : uint8_t {
  ICM426XX_ODR_100 = 0x08,
};

/// Chip name for a WHO_AM_I value, or nullptr when the chip is not supported.
const LogString *chip_name_from_who_am_i(uint8_t who_am_i);

/// TDK's ICM-426xx motion sensors (only the ICM-42627 has been tested), as a `motion` platform. Awake, the
/// accelerometer, and the gyroscope while something wants it, stream 100 samples
/// a second through the chip's FIFO: `motion` takes the latest at each update, a
/// movement binary sensor is on while the device is being moved, and listeners
/// get every sample, in `motion`'s axes. Before deep sleep, arm_wake() leaves it
/// in low-power wake-on-motion, which woke_by_motion() reads after the next start.
class ICM426xxComponent final : public motion::MotionComponent, public i2c::I2CDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_accel_range(ICM426xxAccelRange range) { this->accel_range_ = range; }
  void set_accel_odr(ICM426xxODR odr) { this->accel_odr_ = odr; }
  void set_gyro_range(ICM426xxGyroRange range) { this->gyro_range_ = range; }
  void set_gyro_odr(ICM426xxODR odr) { this->gyro_odr_ = odr; }
  void set_motion_threshold(float g) { this->motion_g_ = g; }
  void set_motion_hold(uint32_t ms) { this->motion_hold_ms_ = ms; }
#ifdef USE_BINARY_SENSOR
  void set_motion_binary_sensor(binary_sensor::BinarySensor *s) { this->motion_sensor_ = s; }
#endif

  /// Every sample, 100 a second, in `motion`'s axes (its axis map and
  /// calibration): acceleration (g) and, while the gyroscope is on, rotation
  /// (degrees a second; nullptr while it's off). clipped: an acceleration axis
  /// reached the end of its range.
  template<typename F> void add_on_sample_callback(F &&callback) {
    this->sample_callbacks_.add(std::forward<F>(callback));
  }
  /// Whether a listener wants the gyroscope (it costs about 0.6 mA); taken at the next loop().
  void request_gyro(bool on) { this->gyro_requested_ = on; }

  /// Whether a supported sensor answered.
  bool is_present() const { return this->chip_name_ != nullptr && !this->is_failed(); }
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
  bool update_data(motion::MotionData &data) override;
  void map_sample_(movement::Sample &out, const movement::Sample &in) const;
  bool gyro_wanted_() const;
  bool detect_();
  bool start_();
  bool stream_();
  bool power_();
  bool samples_current_() const;
  void read_fifo_();
  void moved_(uint32_t now);
  bool put_(uint8_t reg, uint8_t value);

  enum class WakeState : uint8_t { WAKE_STATE_NONE, WAKE_STATE_ARMING, WAKE_STATE_ARMED, WAKE_STATE_FAILED };

  CallbackManager<void(const movement::Sample &, const movement::Sample *, bool)> sample_callbacks_;
  const LogString *chip_name_{nullptr};
  std::unique_ptr<uint8_t[]> fifo_;  // NOLINT(cppcoreguidelines-avoid-c-arrays)
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *motion_sensor_{nullptr};
#endif
  movement::Sample last_accel_{NAN, NAN, NAN};
  movement::Sample last_gyro_{NAN, NAN, NAN};
  movement::Analyzer analyzer_;
  float motion_g_{0.1f};
  uint32_t motion_hold_ms_{10000};
  uint32_t last_motion_ms_{0};
  uint32_t last_read_ms_{0};
  uint32_t last_sample_ms_{0};
  ICM426xxAccelRange accel_range_{ICM426XX_ACCEL_RANGE_4G};
  ICM426xxODR accel_odr_{ICM426XX_ODR_100};
  ICM426xxGyroRange gyro_range_{ICM426XX_GYRO_RANGE_2000};
  ICM426xxODR gyro_odr_{ICM426XX_ODR_100};
  uint8_t fifo_errors_{0};
  uint8_t settle_{0};       // samples still to ignore after the accelerometer starts
  uint8_t gyro_settle_{0};  // gyroscope samples still to ignore after it starts
  WakeState wake_state_{WakeState::WAKE_STATE_NONE};
  bool started_{false};  // the first loop() has started streaming
  bool streaming_{false};
  bool woke_moving_{false};
  bool gyro_requested_{false};  // a listener wants the gyroscope
  bool gyro_on_{false};         // the gyroscope streams now
};

template<typename... Ts> class ArmWakeAction final : public Action<Ts...>, public Parented<ICM426xxComponent> {
 public:
  TEMPLATABLE_VALUE(float, threshold)
  void play(const Ts &...x) override { this->parent_->arm_wake(this->threshold_.value(x...)); }
};

}  // namespace esphome::icm426xx
