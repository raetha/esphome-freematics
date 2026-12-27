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
  if (this->mode_ == Mode::MODE_CAPTURE) {
    auto capture = std::make_unique<obdbench::Capture>(this, this->broadcast_interval_);
    this->capture_ = capture.get();
    this->bench_ = std::move(capture);
    this->pref_ = global_preferences->make_preference<Home>(fnv1_hash("obd_bench_capture"));
    this->home_known_ = this->pref_.load(&this->home_) && this->home_.run == this->run_;
    this->finished_ = this->home_known_ && this->home_.finished;
    return;
  }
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
  if (this->mode_ == Mode::MODE_CAPTURE) {
    ESP_LOGCONFIG(TAG, "Car capture, run %" PRIu32 ": %s", this->run_,
                  this->finished_     ? LOG_STR_LITERAL("done (change capture_run to run it again)")
                  : this->home_known_ ? LOG_STR_LITERAL("waiting for a drive away from where it was installed")
                                      : LOG_STR_LITERAL("waiting for a first GPS fix"));
    return;
  }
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

bool ObdBench::capture_may_start_() {
  if (!this->link_->has_fix())
    return false;
  const auto &fix = this->link_->last_fix();
  if (!this->home_known_) {
    this->home_ = {this->run_, fix.latitude, fix.longitude, false};
    this->home_known_ = true;
    this->pref_.save(&this->home_);
    ESP_LOGI(TAG, "First GPS fix: nothing is captured within 3 km of here");
    return false;
  }
  return obdbench::distance_km(fix.latitude, fix.longitude, this->home_.latitude, this->home_.longitude) >= 3.0f;
}

void ObdBench::capture_finished_() {
  this->finished_ = true;
  this->home_.finished = true;
  this->pref_.save(&this->home_);
  ESP_LOGI(TAG, "The capture is complete");
}

void ObdBench::capture_loop_(uint32_t now, bool on) {
  if (this->motion_ == nullptr || !this->motion_->has_state() || !this->motion_->state) {
    this->moved_since_ = 0;
  } else if (this->moved_since_ == 0) {
    this->moved_since_ = now | 1;
  }
  // The 12 V of some cars drops below "on" as they drive: off only counts without movement
  if (on || (this->moved_since_ != 0 && !this->capture_->standing()))
    this->off_since_ = 0;
  this->capture_->set_driving(this->moved_since_ != 0 && now - this->moved_since_ >= DRIVING_MS);
  const bool off = this->off_since_ != 0 && now - this->off_since_ >= OFF_MS;
  const char *why = this->capture_->near_home() ? "near where it was installed" : off ? "the car is off" : nullptr;
  if (why == nullptr && !this->capture_->done())
    return;
  if (off)
    this->on_since_ = 0;
  const bool complete = this->capture_->complete();
  this->stop_(why != nullptr ? why : "long enough", false);
  if (complete) {
    this->capture_finished_();
  } else {
    ESP_LOGI(TAG, "Not complete yet: it goes on at the next drive");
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
    if (this->capture_ != nullptr && (!this->capture_may_start_() || now - this->on_since_ < SETTLE_MS))
      return;
    if (!this->link_->borrow())
      return;  // busy, or not started yet: the next loop
    ESP_LOGI(TAG, "Taking the co-processor (%.1f V): no GNSS until it's given back", volts);
    this->running_ = true;
    this->moved_since_ = 0;
    if (this->capture_ != nullptr)
      this->capture_->set_home(this->home_.latitude, this->home_.longitude, this->link_->last_fix(), now);
    this->bench_->begin(now);
  }

  if (!this->link_->borrowed()) {
    ESP_LOGI(TAG, "Stopped: the device goes to sleep");
    this->running_ = false;
    this->on_since_ = 0;
    if (this->capture_ != nullptr && this->capture_->complete())
      this->capture_finished_();
    return;
  }
  uint8_t c;
  while (this->link_->available() > 0 && this->link_->read_byte(&c))
    this->bench_->feed(c, now);
  this->bench_->tick(now);
  if (this->capture_ != nullptr) {
    this->capture_loop_(now, on);
    return;
  }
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
