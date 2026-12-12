#pragma once
// Crash and rollover detection from a motion sensor fixed in a vehicle. No
// ESPHome dependencies: tests/cpp builds it on the host.
//
// A crash is a change of the vehicle's speed of at least 8 km/h within 150 ms
// along the ground, the trigger of the event data recorders cars carry (US 49
// CFR 563.5, UN Regulation 160 section 5.3.1: either of them along the
// vehicle's length or across it). The sensor's orientation in the vehicle
// isn't known, so the change is taken along the ground in any direction: a
// little more sensitive than either rule for a hit at an angle, and blind to
// bumps and drops, which are up and down. Its severity is the largest change
// of speed in the 300 ms from the start of that window (the recorders'
// "maximum delta-V"), with the peak acceleration.
//
// A rollover is the sensor tilting past an angle from how it sat while the
// vehicle was upright: the gyroscope follows the tilt through the roll and
// the accelerometer corrects it while the vehicle is still; without the
// gyroscope, the tilt shows once the vehicle comes to rest.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace crash_logic {

struct Vec {
  float x, y, z;
};

inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec operator*(Vec a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float norm(Vec a) { return std::sqrt(dot(a, a)); }
inline Vec unit(Vec a) {
  float n = norm(a);
  return n > 0 ? a * (1.0f / n) : Vec{0, 0, 1};
}

static constexpr float STANDARD_G = 9.80665f;  // m/s2
static constexpr float DEG = std::numbers::pi_v<float> / 180.0f;
static constexpr int RATE_HZ = 100;                             // samples a second
static constexpr int WINDOW = RATE_HZ * 150 / 1000;             // the trigger's 150 ms
static constexpr int EVENT = RATE_HZ * 300 / 1000;              // severity: 300 ms from the window's start
static constexpr int QUIET = RATE_HZ;                           // after an event: a second before the next
static constexpr int REFERENCE_AFTER = RATE_HZ;                 // upright learnt from the first second
static constexpr float STATIC_BAND = 0.15f;                     // g: still enough to trust the accelerometer's gravity
static constexpr float FOLLOW_GYRO = 1.0f / (2 * RATE_HZ);      // gravity corrected over 2 s with the gyroscope
static constexpr float FOLLOW_ACCEL = 1.0f / RATE_HZ;           // over 1 s without
static constexpr float UPRIGHT_FOLLOW = 1.0f / (60 * RATE_HZ);  // upright follows slopes over a minute
static constexpr float UPRIGHT_FOLLOW_DEG = 20;                 // while tilted less than this

struct Result {
  bool crash{false};     // a crash just ended its 300 ms
  float delta_v_kmh{0};  // its largest change of speed
  float peak_g{0};       // its peak acceleration beyond gravity
  bool clipped{false};   // the sensor reached the end of its range in it: both read low
  bool rollover{false};  // the tilt just passed the rollover angle
  float tilt_deg{NAN};   // tilt from upright; NAN until upright is known
};

class Detector {
 public:
  /// delta_v_kmh: the trigger (8 by the rules); rollover_deg: tilt that counts as a rollover (0: none).
  void configure(float delta_v_kmh, float rollover_deg) {
    this->trigger_ms_ = delta_v_kmh / 3.6f;
    this->rollover_deg_ = rollover_deg;
  }

  /// Start afresh: gravity and upright are learnt again from the next samples.
  void reset() {
    Detector fresh;
    fresh.configure(this->trigger_ms_ * 3.6f, this->rollover_deg_);
    *this = fresh;
  }

  /// One sample: acceleration in g, rotation in degrees a second (nullptr:
  /// none), and whether the acceleration clipped.
  Result add(Vec accel, const Vec *gyro, bool clipped) {
    Result r;
    const float dt = 1.0f / RATE_HZ;
    if (this->samples_ == 0) {
      this->down_ = unit(accel);
    } else if (gyro != nullptr) {
      // A direction fixed in the world turns the other way in the sensor's frame
      this->down_ = unit(this->down_ - cross(*gyro * (DEG * dt), this->down_));
    }
    if (this->samples_ < 0x7FFFFFFF)
      this->samples_++;
    bool still = std::fabs(norm(accel) - 1.0f) < STATIC_BAND;
    if (still && this->event_ == 0 && this->quiet_ == 0) {
      float k = gyro != nullptr ? FOLLOW_GYRO : FOLLOW_ACCEL;
      this->down_ = unit(this->down_ + (unit(accel) - this->down_) * k);
    }

    // Acceleration beyond gravity, and its part along the ground
    Vec dynamic = accel - this->down_;
    Vec ground = dynamic - this->down_ * dot(dynamic, this->down_);
    float dynamic_g = norm(dynamic);
    this->ring_[this->head_] = ground;
    this->ring_peak_[this->head_] = dynamic_g;
    this->ring_clipped_[this->head_] = clipped;
    this->head_ = (this->head_ + 1) % WINDOW;
    const float to_ms = STANDARD_G * dt;

    if (this->event_ > 0) {
      this->total_ = this->total_ + ground;
      this->event_max_ = std::max(this->event_max_, norm(this->total_) * to_ms);
      this->event_peak_ = std::max(this->event_peak_, dynamic_g);
      this->event_clipped_ |= clipped;
      if (--this->event_ == 0) {
        r.crash = true;
        r.delta_v_kmh = this->event_max_ * 3.6f;
        r.peak_g = this->event_peak_;
        r.clipped = this->event_clipped_;
        this->quiet_ = QUIET;
        this->clear_window_();
      }
    } else if (this->quiet_ > 0) {
      this->quiet_--;
      this->clear_window_();
    } else if (this->samples_ > WINDOW) {
      Vec sum{0, 0, 0};
      for (const Vec &v : this->ring_)
        sum = sum + v;
      float window = norm(sum) * to_ms;
      if (window >= this->trigger_ms_) {
        // Time zero is the window's start: 300 ms from there
        this->event_ = EVENT - WINDOW;
        this->total_ = sum;
        this->event_max_ = window;
        this->event_peak_ = *std::max_element(this->ring_peak_, this->ring_peak_ + WINDOW);
        this->event_clipped_ = std::any_of(this->ring_clipped_, this->ring_clipped_ + WINDOW, [](bool c) { return c; });
      }
    }

    // Tilt from upright
    if (this->samples_ == REFERENCE_AFTER)
      this->upright_ = this->down_;
    if (this->samples_ >= REFERENCE_AFTER) {
      float tilt = std::acos(std::clamp(dot(this->down_, this->upright_), -1.0f, 1.0f)) / DEG;
      r.tilt_deg = tilt;
      if (tilt < UPRIGHT_FOLLOW_DEG && still && this->event_ == 0)
        this->upright_ = unit(this->upright_ + (this->down_ - this->upright_) * UPRIGHT_FOLLOW);
      if (this->rollover_deg_ > 0) {
        if (!this->rolled_ && tilt >= this->rollover_deg_) {
          this->rolled_ = true;
          r.rollover = true;
        } else if (this->rolled_ && tilt < this->rollover_deg_ / 2) {
          this->rolled_ = false;  // upright again: a later rollover counts
        }
      }
    }
    return r;
  }

 protected:
  void clear_window_() {
    for (int i = 0; i < WINDOW; i++) {
      this->ring_[i] = {0, 0, 0};
      this->ring_peak_[i] = 0;
      this->ring_clipped_[i] = false;
    }
  }

  Vec ring_[WINDOW]{};         // NOLINT(cppcoreguidelines-avoid-c-arrays)
  float ring_peak_[WINDOW]{};  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  Vec down_{0, 0, 1};
  Vec upright_{0, 0, 1};
  Vec total_{0, 0, 0};
  float trigger_ms_{8.0f / 3.6f};
  float rollover_deg_{60};
  float event_max_{0};
  float event_peak_{0};
  int32_t samples_{0};
  int16_t event_{0};  // samples left in an event
  int16_t quiet_{0};  // samples left before the next can start
  uint8_t head_{0};
  bool ring_clipped_[WINDOW]{};  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  bool event_clipped_{false};
  bool rolled_{false};
};

}  // namespace crash_logic
