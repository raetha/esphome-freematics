#include "obd_bench.h"

#include <cmath>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::obd_bench {

static const char *const TAG = "obd_bench";

// The car's modules all up before it's asked anything (docs/vehicle-data.md)
static constexpr uint32_t SETTLE_MS = 180000;
// The 12 V below on_voltage this long: the car is off, not a dip
static constexpr uint32_t OFF_MS = 120000;
// Felt moving without a pause: the motion sensor holds on for 10 s after a door or a seat
static constexpr uint32_t DRIVING_MS = 25000;

void ObdBench::setup() {
  if (this->mode_ == Mode::MODE_LISTEN) {
    this->bench_ = std::make_unique<obdbench::Listener>(this, this->bus_29bit_, this->broadcast_interval_);
    return;
  }
  this->bench_ = std::make_unique<obdbench::ListenAndAsk>(
      this, this->bus_29bit_,
      this->while_driving_ ? obdbench::ListenAndAsk::LAST_PART_DRIVING : obdbench::ListenAndAsk::LAST_PART);
  this->pref_ = global_preferences->make_preference<uint32_t>(fnv1_hash("obd_bench_run"));
  uint32_t done;
  this->finished_ = this->pref_.load(&done) && done == this->run_;
}

void ObdBench::dump_config() {
  ESP_LOGCONFIG(TAG,
                "OBD bench test:\n"
                "  %s, on %s IDs\n"
                "  Run %" PRIu32 ": %s",
                this->mode_ == Mode::MODE_LISTEN
                    ? LOG_STR_LITERAL("Listens while the car is on, without GNSS")
                    : (this->while_driving_ ? LOG_STR_LITERAL("Listens and asks, once, parts 1 to 3, driving or not")
                                            : LOG_STR_LITERAL("Listens and asks, once, parked with the car on")),
                this->bus_29bit_ ? LOG_STR_LITERAL("29-bit") : LOG_STR_LITERAL("11-bit"), this->run_,
                this->finished_ ? LOG_STR_LITERAL("done (change bench_run to run it again)")
                                : LOG_STR_LITERAL("waiting for the car"));
}

void ObdBench::log(const char *text) { ESP_LOGI(TAG, "%s", text); }

void ObdBench::stop_(const char *why, bool finished) {
  ESP_LOGI(TAG, "Stopped: %s", why);
  this->running_ = false;
  this->link_->give_back();
  if (finished) {
    this->finished_ = true;
    this->pref_.save(&this->run_);
  }
}

void ObdBench::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  const float volts = this->voltage_->state;
  const bool on = !std::isnan(volts) && volts >= this->on_voltage_;
  if (on) {
    this->off_since_ = 0;
    if (this->on_since_ == 0)
      this->on_since_ = now | 1;
  } else if (this->off_since_ == 0) {
    this->off_since_ = now | 1;
    if (!this->running_)
      this->on_since_ = 0;
  }

  if (!this->running_) {
    if (this->finished_ || this->on_since_ == 0)
      return;
    if (this->mode_ == Mode::MODE_LISTEN_AND_ASK &&
        (now - this->on_since_ < SETTLE_MS || (!this->parked_ && !this->while_driving_)))
      return;
    if (!this->link_->borrow())
      return;  // busy, or not started yet: the next loop
    ESP_LOGI(TAG, "Taking the co-processor (%.1f V): no GNSS until it's given back", volts);
    this->running_ = true;
    this->moved_since_ = 0;
    this->bench_->begin(now);
  }

  if (!this->link_->borrowed()) {
    ESP_LOGI(TAG, "Stopped: the device goes to sleep");
    this->running_ = false;
    this->on_since_ = 0;
    return;
  }
  uint8_t c;
  while (this->link_->available() > 0 && this->link_->read_byte(&c))
    this->bench_->feed(c, now);
  this->bench_->tick(now);
  if (this->bench_->done()) {
    this->stop_("the test is finished", true);
    return;
  }
  if (this->off_since_ != 0 && now - this->off_since_ >= OFF_MS) {
    this->on_since_ = 0;
    this->stop_("the car is off", false);
    return;
  }
  if (this->mode_ != Mode::MODE_LISTEN_AND_ASK || this->while_driving_)
    return;
  if (this->motion_ == nullptr || !this->motion_->has_state() || !this->motion_->state) {
    this->moved_since_ = 0;
  } else if (this->moved_since_ == 0) {
    this->moved_since_ = now | 1;
  }
  if (this->bench_->car_moving() || (this->moved_since_ != 0 && now - this->moved_since_ >= DRIVING_MS)) {
    this->on_since_ = now | 1;  // not again for a while; GNSS says when it's parked
    this->parked_ = false;
    this->stop_("the car is moving; it starts again once parked", false);
  }
}

}  // namespace esphome::obd_bench
