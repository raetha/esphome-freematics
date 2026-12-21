#include "crash_detection.h"

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::crash_detection {

static const char *const TAG = "crash_detection";

void CrashDetection::setup() {
  this->detector_.configure(this->delta_v_kmh_, this->rollover_deg_);
  this->imu_->add_on_sample_callback([this](const movement::Sample &accel, const movement::Sample *gyro, bool clipped) {
    this->on_sample_(accel, gyro, clipped);
  });
#ifdef USE_BINARY_SENSOR
  if (this->rollover_sensor_ != nullptr)
    this->rollover_sensor_->publish_initial_state(false);
#endif
}

void CrashDetection::loop() {
  // Never in the first moments after power-up: the sensor was just being plugged in
  if (!this->started_)
    this->started_ = App.get_loop_component_start_time() >= this->startup_delay_ms_;
  bool armed = (this->trip_armed_ || this->always_armed_) && this->started_;
  if (armed == this->armed_)
    return;
  this->armed_ = armed;
  this->detector_.reset();
  this->imu_->request_gyro(armed && this->use_gyro_ && this->rollover_deg_ > 0);
  ESP_LOGD(TAG, "%s", armed ? LOG_STR_LITERAL("Armed") : LOG_STR_LITERAL("Disarmed"));
#ifdef USE_BINARY_SENSOR
  if (!armed && this->rollover_sensor_ != nullptr)
    this->rollover_sensor_->publish_state(false);
#endif
}

void CrashDetection::on_sample_(const movement::Sample &accel, const movement::Sample *gyro, bool clipped) {
  if (!this->armed_)
    return;
  crash_logic::Vec g{};
  if (gyro != nullptr)
    g = {gyro->x, gyro->y, gyro->z};
  crash_logic::Result r = this->detector_.add({accel.x, accel.y, accel.z}, gyro != nullptr ? &g : nullptr, clipped);
  if (r.crash) {
    ESP_LOGW(TAG, "Crash: speed changed by %.0f km/h, peak %.1f g%s", r.delta_v_kmh, r.peak_g,
             r.clipped ? LOG_STR_LITERAL(" (the sensor reached its 16 g limit: both read low)") : LOG_STR_LITERAL(""));
#ifdef USE_SENSOR
    PUBLISH_STATE(this->delta_v_sensor_, r.delta_v_kmh);
    PUBLISH_STATE(this->peak_sensor_, r.peak_g);
#endif
    this->crash_callbacks_.call(r.delta_v_kmh, r.peak_g);
  }
#ifdef USE_BINARY_SENSOR
  if (this->rollover_sensor_ != nullptr && !std::isnan(r.tilt_deg) && this->rollover_deg_ > 0) {
    if (r.rollover) {
      this->rollover_sensor_->publish_state(true);
    } else if (this->rollover_sensor_->state && r.tilt_deg < this->rollover_deg_ / 2) {
      this->rollover_sensor_->publish_state(false);
    }
  }
#endif
  if (r.rollover) {
    ESP_LOGW(TAG, "Rollover: tilted %.0f degrees from upright", r.tilt_deg);
    this->rollover_callbacks_.call(r.tilt_deg);
  }
}

void CrashDetection::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Crash detection:\n"
                "  Crash: a change of speed of %.1f km/h within 150 ms\n"
                "  Rollover: %.0f degrees from upright (0: off), gyroscope %s\n"
                "  Armed: %s, not in the first %" PRIu32 " s after power-up",
                this->delta_v_kmh_, this->rollover_deg_,
                this->use_gyro_ ? LOG_STR_LITERAL("on while armed") : LOG_STR_LITERAL("off"),
                this->always_armed_ ? LOG_STR_LITERAL("always") : LOG_STR_LITERAL("during trips"),
                this->startup_delay_ms_ / 1000);
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "Change of speed", this->delta_v_sensor_);
  LOG_SENSOR("  ", "Peak acceleration", this->peak_sensor_);
#endif
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Rollover", this->rollover_sensor_);
#endif
}

}  // namespace esphome::crash_detection
