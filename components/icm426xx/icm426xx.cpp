#include "icm426xx.h"

#include <algorithm>
#include <cmath>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::icm426xx {

ESPHOME_LOG_TAG(TAG, "icm426xx");

// Register map, bank 0 unless noted
static constexpr uint8_t REG_DEVICE_CONFIG = 0x11;
static constexpr uint8_t REG_FIFO_CONFIG = 0x16;
static constexpr uint8_t REG_TEMP_DATA1 = 0x1D;
static constexpr uint8_t REG_FIFO_COUNTH = 0x2E;
static constexpr uint8_t REG_FIFO_DATA = 0x30;
static constexpr uint8_t REG_INT_STATUS2 = 0x37;  // wake-on-motion flags, cleared by reading
static constexpr uint8_t REG_SIGNAL_PATH_RESET = 0x4B;
static constexpr uint8_t REG_PWR_MGMT0 = 0x4E;
static constexpr uint8_t REG_GYRO_CONFIG0 = 0x4F;
static constexpr uint8_t REG_ACCEL_CONFIG0 = 0x50;
static constexpr uint8_t REG_GYRO_ACCEL_CONFIG0 = 0x52;
static constexpr uint8_t REG_SMD_CONFIG = 0x57;
static constexpr uint8_t REG_FIFO_CONFIG1 = 0x5F;
static constexpr uint8_t REG_INT_SOURCE1 = 0x66;
static constexpr uint8_t REG_WHO_AM_I = 0x75;
static constexpr uint8_t REG_BANK_SEL = 0x76;
static constexpr uint8_t REG_ACCEL_WOM_X_THR = 0x4A;  // bank 4, then Y and Z

static constexpr uint8_t DEVICE_CONFIG_SOFT_RESET = 0x01;
// Bit position of GYRO_FS_SEL and ACCEL_FS_SEL
static constexpr uint8_t FS_SEL_SHIFT = 5;
// Datasheet: degrees C = raw / 132.48 + 25
static constexpr float TEMPERATURE_SENSITIVITY = 132.48f;
static constexpr float TEMPERATURE_OFFSET = 25.0f;

// FIFO packets: 1 (header, accel x/y/z, temperature) while the gyroscope is
// off, 3 (header, accel, gyro, temperature, timestamp) while it's on.
static constexpr size_t PACKET_ACCEL = 8;
static constexpr size_t PACKET_BOTH = 16;
static constexpr uint8_t HEADER_EMPTY = 0x80;
static constexpr uint8_t HEADER_ACCEL = 0x40;
static constexpr uint8_t HEADER_GYRO = 0x20;
static constexpr size_t FIFO_READ = 16 * PACKET_BOTH;  // a sixth of a second at most per read
// The first samples after the accelerometer starts are its start-up, not
// movement: a quarter of a second of them is left out.
static constexpr uint8_t SETTLE_SAMPLES = 25;
// The gyroscope takes 45 ms to start (the datasheet): its first 50 ms are left out.
static constexpr uint8_t GYRO_SETTLE_SAMPLES = 5;
// An accelerometer axis this close to the end of its range has clipped.
static constexpr int16_t CLIP_LSB = 32700;
// Samples come every 10 ms; without one for this long, the last is no longer current.
static constexpr uint32_t SAMPLE_TIMEOUT_MS = 500;

static uint32_t now_ms() { return App.get_loop_component_start_time(); }

bool ICM426xxComponent::put_(uint8_t reg, uint8_t value) { return this->write_byte(reg, value); }

const LogString *chip_name_from_who_am_i(uint8_t who_am_i) {
  switch (who_am_i) {
    case ICM426XX_WHO_AM_I_ICM42605:
      return LOG_STR("ICM-42605");
    case ICM426XX_WHO_AM_I_ICM42627:
      return LOG_STR("ICM-42627");
    case ICM426XX_WHO_AM_I_ICM42688P:
      return LOG_STR("ICM-42688-P");
    default:
      return nullptr;
  }
}

bool ICM426xxComponent::detect_() {
  // The chip stays powered through a restart, so it may still be on another bank
  uint8_t who_am_i = 0;
  if (!this->setup_check(this->put_(REG_BANK_SEL, 0) && this->read_byte(REG_WHO_AM_I, &who_am_i)))
    return false;
  this->chip_name_ = chip_name_from_who_am_i(who_am_i);
  if (this->chip_name_ == nullptr) {
    ESP_LOGE(TAG, "Unsupported WHO_AM_I 0x%02X", who_am_i);
    this->mark_failed(LOG_STR("Wrong chip ID"));
    return false;
  }
  return true;
}

bool ICM426xxComponent::woke_by_motion() {
  uint8_t who = 0, status = 0;
  if (!this->read_byte(REG_WHO_AM_I, &who) || chip_name_from_who_am_i(who) == nullptr)
    return false;
  if (this->read_register(REG_INT_STATUS2, &status, 1) != i2c::ERROR_OK)
    return false;
  this->woke_moving_ = (status & 0x07) != 0;
  return this->woke_moving_;
}

bool ICM426xxComponent::gyro_wanted_() const {
#ifdef USE_MOTION_DATA_PUBLISHER
  // `motion`'s sensors don't say which axes they show: any keeps it on
  if (this->data_publisher_ != nullptr)
    return true;
#endif
  return this->gyro_requested_;
}

void ICM426xxComponent::setup() {
  motion::MotionComponent::setup();
  this->fifo_ = std::make_unique<uint8_t[]>(FIFO_READ);  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  if (!this->detect_())
    return;
  this->analyzer_.configure(this->motion_g_);
#ifdef USE_BINARY_SENSOR
  if (this->motion_sensor_ != nullptr)
    this->motion_sensor_->publish_initial_state(false);
#endif
  // Streaming starts at the first loop(), not here: a start that only checks
  // something and goes back to deep sleep before the loop runs leaves the
  // sensor as arm_wake() set it, still watching for motion.
}

bool ICM426xxComponent::start_() {
  this->started_ = true;
  if (!this->stream_()) {
    this->mark_failed(LOG_STR("Couldn't set the motion sensor up"));
    return false;
  }
  if (this->woke_moving_)
    this->moved_(now_ms());
  return true;
}

bool ICM426xxComponent::stream_() {
  bool ok = this->put_(REG_BANK_SEL, 0x00);
  ok &= this->put_(REG_DEVICE_CONFIG, DEVICE_CONFIG_SOFT_RESET);  // wake-on-motion off, everything at its default
  delay(2);                                                       // NOLINT: the datasheet's 1 ms, once at start
  ok &= this->put_(REG_GYRO_CONFIG0, (this->gyro_range_ << FS_SEL_SHIFT) | this->gyro_odr_);
  ok &= this->put_(REG_ACCEL_CONFIG0, (this->accel_range_ << FS_SEL_SHIFT) | this->accel_odr_);
  ok &= this->put_(REG_GYRO_ACCEL_CONFIG0, 0x00);  // filters at ODR/2: short jolts pass
  ok &= this->put_(REG_FIFO_CONFIG, 0x40);         // stream into the FIFO
  this->gyro_on_ = this->gyro_wanted_();
  ok &= this->power_();
  this->analyzer_.reset();
  this->settle_ = SETTLE_SAMPLES;
  this->streaming_ = ok;
  this->wake_state_ = WakeState::WAKE_STATE_NONE;
  return ok;
}

bool ICM426xxComponent::power_() {
  bool gyro = this->gyro_on_;
  bool ok = this->put_(REG_FIFO_CONFIG1, gyro ? 0x03 : 0x01);  // accelerometer (and gyroscope) samples into the FIFO
  // Low-noise mode for the accelerometer (and gyroscope), temperature on
  ok &= this->put_(REG_PWR_MGMT0, gyro ? 0x0F : 0x03);
  delayMicroseconds(250);                         // the datasheet's wait after a power mode change
  ok &= this->put_(REG_SIGNAL_PATH_RESET, 0x02);  // flush what came before
  this->gyro_settle_ = gyro ? GYRO_SETTLE_SAMPLES : 0;
  this->last_gyro_ = {NAN, NAN, NAN};
  return ok;
}

void ICM426xxComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "ICM-426xx:");
  LOG_I2C_DEVICE(this);
  if (this->is_failed())
    return;
  ESP_LOGCONFIG(TAG,
                "  Chip: %s\n"
                "  Accelerometer range: ±%ug\n"
                "  Gyroscope range: ±%u°/s\n"
                "  Data rate: 100 Hz\n"
                "  Movement: %.2f g between samples, on for %" PRIu32 " s after\n"
                "  Gyroscope: %s",
                LOG_STR_ARG(this->chip_name_), 16u >> this->accel_range_, 2000u >> this->gyro_range_, this->motion_g_,
                this->motion_hold_ms_ / 1000,
                this->gyro_wanted_() ? LOG_STR_LITERAL("on") : LOG_STR_LITERAL("on while a listener wants it"));
  motion::MotionComponent::dump_config();
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Motion", this->motion_sensor_);
#endif
}

// Milliseconds from then to now; 0 when then is later. A stored time is
// ORed with 1 to tell it from "never", so it can be 1 ms past a now that is even.
static uint32_t since(uint32_t now, uint32_t then) { return static_cast<int32_t>(now - then) > 0 ? now - then : 0; }

void ICM426xxComponent::moved_(uint32_t now) {
  if (this->last_motion_ms_ == 0 || since(now, this->last_motion_ms_) >= 60000) {
    ESP_LOGV(TAG, "Moved");
  }
  this->last_motion_ms_ = now | 1;
#ifdef USE_BINARY_SENSOR
  if (this->motion_sensor_ != nullptr)
    this->motion_sensor_->publish_state(true);
#endif
}

void ICM426xxComponent::loop() {
  if (!this->started_ && !this->start_())
    return;
  uint32_t now = now_ms();
#ifdef USE_BINARY_SENSOR
  if (this->motion_sensor_ != nullptr && this->motion_sensor_->state &&
      since(now, this->last_motion_ms_) >= this->motion_hold_ms_)
    this->motion_sensor_->publish_state(false);
#endif
  if (!this->streaming_)
    return;
  bool gyro = this->gyro_wanted_();
  if (gyro != this->gyro_on_) {
    this->gyro_on_ = gyro;
    ESP_LOGD(TAG, "Gyroscope %s", gyro ? LOG_STR_LITERAL("on") : LOG_STR_LITERAL("off"));
    if (!this->power_())
      ESP_LOGW(TAG, "Couldn't switch the gyroscope");
  }
  if (now - this->last_read_ms_ < 50)
    return;
  this->last_read_ms_ = now;
  this->read_fifo_();
}

static int16_t be16(const uint8_t *p) { return static_cast<int16_t>((p[0] << 8) | p[1]); }

void ICM426xxComponent::read_fifo_() {
  uint8_t count_bytes[2];
  if (!this->status_comm_result(this->read_bytes(REG_FIFO_COUNTH, count_bytes, 2)))
    return;
  size_t count = (static_cast<size_t>(count_bytes[0]) << 8) | count_bytes[1];  // bytes, big-endian
  // Whole packets only; the gyroscope's switch can leave either size in the FIFO
  size_t packet = this->gyro_on_ ? PACKET_BOTH : PACKET_ACCEL;
  count = std::min(count - count % packet, FIFO_READ);
  if (count == 0)
    return;
  if (!this->status_comm_result(this->read_bytes(REG_FIFO_DATA, this->fifo_.get(), count)))
    return;
  uint32_t now = now_ms();
  const float g_per_lsb = static_cast<float>(16u >> this->accel_range_) / 32768.0f;
  const float dps_per_lsb = static_cast<float>(2000u >> this->gyro_range_) / 32768.0f;
  for (size_t i = 0; i + PACKET_ACCEL <= count;) {
    const uint8_t *p = this->fifo_.get() + i;
    uint8_t kind = p[0] & (HEADER_EMPTY | HEADER_ACCEL | HEADER_GYRO);
    size_t size = kind == HEADER_ACCEL ? PACKET_ACCEL : kind == (HEADER_ACCEL | HEADER_GYRO) ? PACKET_BOTH : 0;
    if (size == 0 || i + size > count) {
      // Not a packet with acceleration (empty, or out of step): start afresh.
      if (++this->fifo_errors_ == 1 || this->fifo_errors_ % 100 == 0)
        ESP_LOGW(TAG, "Unexpected FIFO header 0x%02X; flushing", p[0]);
      this->put_(REG_SIGNAL_PATH_RESET, 0x02);
      this->analyzer_.reset();
      return;
    }
    i += size;
    if (this->settle_ > 0) {
      this->settle_--;
      continue;
    }
    int16_t raw[3] = {be16(p + 1), be16(p + 3), be16(p + 5)};
    bool clipped = false;
    for (int16_t r : raw)
      clipped |= r >= CLIP_LSB || r <= -CLIP_LSB;
    // last_accel_ and last_gyro_ stay in the chip's axes: update() maps them
    this->last_accel_ = {raw[0] * g_per_lsb, raw[1] * g_per_lsb, raw[2] * g_per_lsb};
    this->last_sample_ms_ = now;
    if (this->analyzer_.add(this->last_accel_))
      this->moved_(now);
    bool has_gyro = false;
    if (size == PACKET_BOTH) {
      if (this->gyro_settle_ > 0) {
        this->gyro_settle_--;
      } else {
        this->last_gyro_ = {be16(p + 7) * dps_per_lsb, be16(p + 9) * dps_per_lsb, be16(p + 11) * dps_per_lsb};
        has_gyro = true;
      }
    }
    if (this->sample_callbacks_.size() == 0)
      continue;
    movement::Sample accel, gyro;
    this->map_sample_(accel, this->last_accel_);
    if (has_gyro)
      this->map_sample_(gyro, this->last_gyro_);
    this->sample_callbacks_.call(accel, has_gyro ? &gyro : nullptr, clipped);
  }
}

void ICM426xxComponent::map_sample_(movement::Sample &out, const movement::Sample &in) const {
  const float chip[3] = {in.x, in.y, in.z};
  float mapped[3];
  this->map_axes_(mapped, chip);
  out = {mapped[0], mapped[1], mapped[2]};
}

bool ICM426xxComponent::samples_current_() const {
  // None yet after a start (of the gyroscope either), or the reads have been failing
  return this->streaming_ && !std::isnan(this->last_accel_.x) && (!this->gyro_on_ || !std::isnan(this->last_gyro_.x)) &&
         static_cast<int32_t>(now_ms() - this->last_sample_ms_) < static_cast<int32_t>(SAMPLE_TIMEOUT_MS);
}

bool ICM426xxComponent::update_data(motion::MotionData &data) {
  if (!this->samples_current_())
    return false;
  // The latest sample of each, in the chip's axes (`motion` maps them)
  data.acceleration[motion::X_AXIS] = this->last_accel_.x;
  data.acceleration[motion::Y_AXIS] = this->last_accel_.y;
  data.acceleration[motion::Z_AXIS] = this->last_accel_.z;
  data.angular_rate[motion::X_AXIS] = this->last_gyro_.x;
  data.angular_rate[motion::Y_AXIS] = this->last_gyro_.y;
  data.angular_rate[motion::Z_AXIS] = this->last_gyro_.z;
#ifdef USE_MOTION_TEMPERATURE_PUBLISHER
  uint8_t raw[2];
  if (this->temperature_publisher_ != nullptr && this->status_comm_result(this->read_bytes(REG_TEMP_DATA1, raw, 2)))
    this->temperature_publisher_(be16(raw) / TEMPERATURE_SENSITIVITY + TEMPERATURE_OFFSET);
#endif
  return true;
}

void ICM426xxComponent::arm_wake(float threshold_g) {
  if (!this->is_present()) {
    this->wake_state_ = WakeState::WAKE_STATE_FAILED;
    return;
  }
  this->started_ = true;  // the first loop() mustn't start streaming over it
  this->streaming_ = false;
  this->wake_state_ = WakeState::WAKE_STATE_ARMING;
  bool ok = this->put_(REG_BANK_SEL, 0x00);
  ok &= this->put_(REG_FIFO_CONFIG, 0x00);  // FIFO bypassed
  if (threshold_g <= 0) {
    ok &= this->put_(REG_SMD_CONFIG, 0x00);
    ok &= this->put_(REG_PWR_MGMT0, 0x00);  // all off
    this->wake_state_ = ok ? WakeState::WAKE_STATE_ARMED : WakeState::WAKE_STATE_FAILED;
    return;
  }
  // Wake-on-motion thresholds are in 1/256 g whatever the range, up to 1 g.
  const auto threshold = static_cast<uint8_t>(std::clamp(std::lround(threshold_g * 256.0f), 1L, 255L));
  ok &= this->put_(REG_ACCEL_CONFIG0, 0x69);  // +-2 g, 50 Hz
  ok &= this->put_(REG_PWR_MGMT0, 0x02);      // accelerometer low power, gyro off
  delay(2);                                   // NOLINT: a one-off before sleep
  ok &= this->put_(REG_BANK_SEL, 0x04);
  ok &= this->put_(REG_ACCEL_WOM_X_THR, threshold);
  ok &= this->put_(REG_ACCEL_WOM_X_THR + 1, threshold);
  ok &= this->put_(REG_ACCEL_WOM_X_THR + 2, threshold);
  ok &= this->put_(REG_BANK_SEL, 0x00);
  ok &= this->put_(REG_INT_SOURCE1, 0x07);  // wake-on-motion on all axes
  if (!ok) {
    ESP_LOGW(TAG, "Couldn't set wake-on-motion up");
    this->wake_state_ = WakeState::WAKE_STATE_FAILED;
    return;
  }
  // Wake-on-motion goes on a moment later, compared with the previous sample;
  // its first comparisons can set the flag, so it's cleared once they've passed.
  this->set_timeout("arm", 50, [this, threshold_g]() {
    if (!this->put_(REG_SMD_CONFIG, 0x05)) {
      this->wake_state_ = WakeState::WAKE_STATE_FAILED;
      return;
    }
    this->set_timeout("arm", 200, [this, threshold_g]() {
      uint8_t status;
      this->read_register(REG_INT_STATUS2, &status, 1);
      ESP_LOGD(TAG, "Wake on motion above %.2f g", threshold_g);
      this->wake_state_ = WakeState::WAKE_STATE_ARMED;
    });
  });
}

}  // namespace esphome::icm426xx
