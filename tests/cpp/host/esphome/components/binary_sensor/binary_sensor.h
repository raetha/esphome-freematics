#pragma once
#include "esphome/core/host.h"
namespace esphome::binary_sensor {
class BinarySensor {
 public:
  bool state{false};
  void publish_state(bool value) { this->state = value; }
};
}  // namespace esphome::binary_sensor
