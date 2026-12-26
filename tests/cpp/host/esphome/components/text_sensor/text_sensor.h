#pragma once
#include "esphome/core/host.h"
namespace esphome::text_sensor {
class TextSensor {
 public:
  std::string state;
  bool has_state() const { return this->has_state_; }
  const std::string &get_state() const { return this->state; }
  void publish_state(const std::string &value) {
    this->state = value;
    this->has_state_ = true;
  }

 protected:
  bool has_state_{false};
};
}  // namespace esphome::text_sensor
