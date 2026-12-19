#pragma once

#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include "../freematics_link.h"

namespace esphome::freematics_link {

/// Sets the clock from the latest GNSS fix's date and time: at the first fix
/// after each start, then at each poll.
class FreematicsTime final : public time::RealTimeClock, public Parented<FreematicsLink> {
 public:
  // Until the first fix: the clock is set the moment it comes, not at the next
  // poll up to a minute later (after a long sleep the clock runs fast, by 47 s
  // after 91 minutes on 2026-12-18, and SNTP over LTE costs data)
  void loop() override {
    if (!this->parent_->has_fix() || this->parent_->last_fix().epoch == 0)
      return;
    ESP_LOGD("freematics_time", "Clock set from the first GNSS fix");
    this->update();
    this->disable_loop();
  }
  void update() override {
    if (!this->parent_->has_fix())
      return;
    uint32_t epoch = this->parent_->last_fix().epoch;
    if (epoch != 0)
      this->synchronize_epoch_(epoch);
  }
};

}  // namespace esphome::freematics_link
