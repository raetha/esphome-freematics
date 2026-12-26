#pragma once
// Decides which GNSS fixes an uplink records, to keep cellular data down while
// keeping the track accurate: a record every few seconds while moving, an
// extra one on a turn, the trip's start and stop (decided once per car by
// trip.h), and an occasional heartbeat while parked. No ESPHome dependencies
// (tests/cpp).

#include <cmath>
#include <cstdint>

#include "../trip_tracker/trip.h"

namespace trackcodec {

struct SampleConfig {
  uint32_t moving_interval_s = 10;   // a record at least this often while moving; 0: none (turns neither)
  float turn_angle_deg = 30;         // course change that records a fix early; 0: none
  uint32_t min_turn_interval_s = 3;  // but no closer together than this
  uint32_t heartbeat_s = 900;        // while parked; 0: none (telelogger: 900 s)
};

enum class Decision : uint8_t { NONE, RECORD, START, STOP, HEARTBEAT };

class Sampler {
 public:
  explicit Sampler(const SampleConfig &config = SampleConfig()) : config_(config) {}
  void set_config(const SampleConfig &config) { this->config_ = config; }
  const SampleConfig &config() const { return this->config_; }

  /// A fix at time now, with what the trip detector made of it (trip), whether
  /// the car is on a trip after it (moving) and whether the fix counted as
  /// moving (going: fast, or creeping while felt moving). A trip's stop is
  /// dated now too: when the car stopped. Returns whether to record it, and
  /// why; last_record() is the record's time.
  Decision on_fix(uint32_t now, float course_deg, Trip trip, bool moving, bool going) {
    this->last_fix_ = now;
    this->has_fix_ = true;
    if (trip == Trip::START)
      return this->recorded_(now, course_deg, Decision::START);
    if (trip == Trip::STOP) {
      // Never dated before a record already sent (an impact during the stop):
      // servers ignore a position older than the newest they have
      this->stop_time_ = this->has_record_ && now <= this->last_record_ ? this->last_record_ + 1 : now;
      this->recorded_(this->stop_time_, course_deg, Decision::STOP);
      return Decision::STOP;
    }
    if (!moving) {
      if (this->config_.heartbeat_s &&
          (!this->has_record_ || elapsed(now, this->last_record_) >= this->config_.heartbeat_s))
        return this->recorded_(now, course_deg, Decision::HEARTBEAT);
      return Decision::NONE;
    }
    if (this->config_.moving_interval_s == 0 || !going)
      return Decision::NONE;  // trip starts, stops and heartbeats only; nothing while it stands still
    uint32_t since = elapsed(now, this->last_record_);
    if (since >= this->config_.moving_interval_s)
      return this->recorded_(now, course_deg, Decision::RECORD);
    if (this->config_.turn_angle_deg > 0 && since >= this->config_.min_turn_interval_s &&
        angle_between(course_deg, this->last_course_) >= this->config_.turn_angle_deg)
      return this->recorded_(now, course_deg, Decision::RECORD);
    return Decision::NONE;
  }

  /// Time passing without a fix (no signal, GNSS off). A heartbeat without a
  /// location shows the server the device is alive while parked.
  Decision on_tick(uint32_t now, bool moving) {
    if (moving || this->config_.heartbeat_s == 0)
      return Decision::NONE;
    if (this->has_fix_ && elapsed(now, this->last_fix_) < 10)
      return Decision::NONE;  // fixes are flowing
    if (!this->has_record_ || elapsed(now, this->last_record_) >= this->config_.heartbeat_s) {
      this->last_record_ = now;
      this->has_record_ = true;
      return Decision::HEARTBEAT;
    }
    return Decision::NONE;
  }

  /// Something else was recorded now (an impact, a note before sleeping):
  /// the next heartbeat counts from here.
  void recorded(uint32_t now) {
    this->last_record_ = now;
    this->has_record_ = true;
  }

  /// The time of the last record decided.
  uint32_t last_record() const { return this->last_record_; }
  /// The last stop's time: when the car stopped, or just past a record sent since.
  uint32_t stop_time() const { return this->stop_time_; }
  /// A stop dated before now: a parked record at now goes with it, so a
  /// server that confirms a stop only by a later parked position (Traccar,
  /// after 300 s) does so at once, before the car drives off. Records it.
  bool confirm_stop(uint32_t now) {
    if (this->stop_time_ >= now)
      return false;
    this->recorded(now);
    return true;
  }

  static float angle_between(float a, float b) {
    float d = std::fabs(a - b);
    while (d >= 360)
      d -= 360;
    return d > 180 ? 360 - d : d;
  }

 protected:
  Decision recorded_(uint32_t now, float course, Decision why) {
    this->recorded(now);
    this->last_course_ = course;
    return why;
  }

  SampleConfig config_;
  bool has_fix_{false};
  bool has_record_{false};
  uint32_t last_fix_{0};
  uint32_t last_record_{0};
  uint32_t stop_time_{0};
  float last_course_{0};
};

/// A stop that said when the next report comes (the device sleeps after it): whether the report before sleeping
/// would say no more. Anything queued after the stop clears it.
class ReportPromise {
 public:
  // Sleep a little later than the stop allowed for (a log upload, an update) is still within it
  static constexpr uint32_t SLACK_S = 300;
  void promise(uint32_t from, uint16_t minutes) { this->until_ = from + minutes * 60u; }
  void clear() { this->until_ = 0; }
  bool covers(uint32_t time, uint16_t next_report_min) const {
    return this->until_ != 0 && next_report_min != 0 && time + next_report_min * 60u <= this->until_ + SLACK_S;
  }

 protected:
  uint32_t until_{0};
};

/// One car's trips and one uplink's sampling together, as the host tests and
/// the data simulation use them.
struct TrackerConfig : TripConfig, SampleConfig {};

class Tracker {
 public:
  explicit Tracker(const TrackerConfig &config = TrackerConfig()) : trip_(config), sampler_(config) {}
  bool moving() const { return this->trip_.moving(); }
  void set_can_start(bool can) { this->trip_.set_can_start(can); }
  void set_creeping(bool felt) { this->trip_.set_creeping(felt); }
  void set_vehicle_still(bool still) { this->trip_.set_vehicle_still(still); }
  void resume(uint32_t last_fast) { this->trip_.resume(last_fast); }
  Decision on_fix(uint32_t now, float speed_kmh, float course_deg, float latitude = NAN, float longitude = NAN,
                  bool solid = true) {
    Trip trip = this->trip_.on_fix(now, speed_kmh, latitude, longitude, solid);
    uint32_t at = trip == Trip::STOP ? this->trip_.stopped_at() : now;
    Decision d = this->sampler_.on_fix(at, course_deg, trip, this->trip_.moving(), this->trip_.going());
    if (d == Decision::STOP)
      this->confirmed_ = this->sampler_.confirm_stop(now);
    return d;
  }
  /// Whether the last stop went out with a parked record at the time it was decided.
  bool confirmed() const { return this->confirmed_; }
  Decision on_tick(uint32_t now) { return this->sampler_.on_tick(now, this->trip_.moving()); }
  uint32_t last_record() const { return this->sampler_.last_record(); }
  uint32_t stop_time() const { return this->sampler_.stop_time(); }
  void recorded(uint32_t now) { this->sampler_.recorded(now); }

 protected:
  TripDetector trip_;
  Sampler sampler_;
  bool confirmed_{false};
};

}  // namespace trackcodec
