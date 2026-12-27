#pragma once

#include <memory>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/freematics_link/freematics_link.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

#include "bench.h"
#include "capture.h"

namespace esphome::obd_bench {

enum class Mode : uint8_t { MODE_LISTEN, MODE_LISTEN_AND_ASK, MODE_CAPTURE };

/// Runs a bench test inside the normal firmware: borrows the co-processor from
/// freematics_link while the car is on, writes to the normal log, and gives it
/// back. No GNSS position comes in meanwhile.
class ObdBench final : public Component, public obdbench::Host {
 public:
  ObdBench(freematics_link::FreematicsLink *link, sensor::Sensor *voltage, float on_voltage, Mode mode)
      : link_(link), voltage_(voltage), on_voltage_(on_voltage), mode_(mode) {}
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_bus_29bit(bool on) { this->bus_29bit_ = on; }
  /// listen_and_ask while driving too, without the parts a normal drive never does.
  void set_while_driving(bool on) { this->while_driving_ = on; }
  void set_run(uint32_t run) { this->run_ = run; }
  void set_broadcast_interval(uint32_t ms) { this->broadcast_interval_ = ms; }
  void set_motion(binary_sensor::BinarySensor *motion) { this->motion_ = motion; }
  /// The car isn't on a trip (its last known state): asking waits for it.
  void set_parked(bool parked) { this->parked_ = parked; }

  void write(const char *command) override { this->link_->write_str(command); }
  void hold_reset(bool held) override { this->link_->hold_reset(held); }
  void log(const char *text) override;

 protected:
  void stop_(const char *why, bool finished);
  void capture_loop_(uint32_t now, bool on);
  bool capture_may_start_();
  void capture_finished_();
  /// Where the capture was installed: nothing is captured near it.
  struct Home {
    uint32_t run;  // the run it was noted for
    float latitude;
    float longitude;
    bool finished;
  };
  Home home_{};
  bool home_known_{false};
  obdbench::Capture *capture_{nullptr};  // bench_, in that mode

  freematics_link::FreematicsLink *link_;
  sensor::Sensor *voltage_;
  binary_sensor::BinarySensor *motion_{nullptr};
  std::unique_ptr<obdbench::Bench> bench_;
  ESPPreferenceObject pref_;
  float on_voltage_;
  uint32_t run_{1};
  uint32_t broadcast_interval_{5000};
  uint32_t on_since_{0};   // loop time the 12 V said the car came on; 0: off
  uint32_t off_since_{0};  // and that it went off, while listening; 0: on
  uint32_t moved_since_{0};
  Mode mode_;
  bool bus_29bit_{true};
  bool while_driving_{false};
  bool parked_{false};
  bool running_{false};
  bool finished_{false};
};

}  // namespace esphome::obd_bench
