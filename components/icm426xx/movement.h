#pragma once
// What the accelerometer's samples mean: whether the device is being moved.
// No ESPHome dependencies: tests/cpp builds it on the host.

#include <cmath>
#include <cstdint>

namespace movement {

struct Sample {
  float x, y, z;  // g (the gyroscope's: degrees a second)
};

class Analyzer {
 public:
  /// motion_g: change of an axis between two samples that counts as movement.
  void configure(float motion_g) { this->motion_g_ = motion_g; }

  /// Forget the last sample (the sensor was reconfigured).
  void reset() { this->has_last_ = false; }

  /// Whether the device moved since the last sample.
  bool add(const Sample &s) {
    if (!this->has_last_) {
      this->last_ = s;
      this->has_last_ = true;
      return false;
    }
    bool moved = std::fabs(s.x - this->last_.x) > this->motion_g_ || std::fabs(s.y - this->last_.y) > this->motion_g_ ||
                 std::fabs(s.z - this->last_.z) > this->motion_g_;
    this->last_ = s;
    return moved;
  }

 protected:
  Sample last_{};
  float motion_g_{0.1f};
  bool has_last_{false};
};

}  // namespace movement
