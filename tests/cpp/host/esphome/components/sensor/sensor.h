#pragma once
#include "esphome/core/host.h"
namespace esphome::sensor {
class Sensor {
 public:
  float state{NAN};
  bool has_state() const { return !std::isnan(this->state); }
  float get_raw_state() const { return this->state; }
  void add_on_state_callback(std::function<void(float)> &&callback) { this->callback_ = std::move(callback); }
  void publish_state(float value) {
    this->state = value;
    if (this->callback_)
      this->callback_(value);
  }

 protected:
  std::function<void(float)> callback_;
};
}  // namespace esphome::sensor
