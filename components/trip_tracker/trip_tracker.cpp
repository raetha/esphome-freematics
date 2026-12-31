#include "trip_tracker.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

namespace esphome::trip_tracker {

static const char *const TAG = "trip_tracker";

static uint32_t now_ms() { return App.get_loop_component_start_time(); }

#ifdef USE_TEXT_SENSOR
static uint32_t codes_hash(const void *codes, size_t len) {
  uint32_t hash = 2166136261UL;
  for (const auto *b = static_cast<const uint8_t *>(codes); len-- > 0; b++)
    hash = fnv1_hash_extend(hash, *b);
  return hash;
}

// Codes as text, cut after the last whole code that fits.
template<size_t N> static void copy_codes(char (&dst)[N], const char *src) {
  size_t n = strnlen(src, N);
  if (n == N) {
    n = N - 1;
    while (n > 0 && src[n] != ' ')
      n--;
  }
  std::copy_n(src, n, dst);
  dst[n] = '\0';
}
#endif

const char *TripTracker::permanent_fault_codes() const {
#ifdef USE_TEXT_SENSOR
  if (this->permanent_fault_codes_ != nullptr && this->permanent_fault_codes_->has_state())
    return this->permanent_fault_codes_->state.c_str();
  if (this->restored_codes_ != nullptr && this->restored_codes_->permanent_read)
    return this->restored_codes_->permanent;
#endif
  return nullptr;
}

void TripTracker::setup() {
  // A trip under way when the device restarted (unplugged, a power cut, a
  // crash, an update) either went on through the restart or ended before it,
  // the car parked and then the power cut: the first fix after it tells
  // (settle_trip_). Until then it counts as under way, so no heartbeat says
  // otherwise.
  this->pref_ = global_preferences->make_preference<SavedTrip>(fnv1_hash("trip_tracker_saved"));
#ifdef USE_TEXT_SENSOR
  if (this->fault_codes_ != nullptr || this->pending_fault_codes_ != nullptr)
    this->codes_pref_ = global_preferences->make_preference<SavedCodes>(fnv1_hash("trip_tracker_codes"));
#endif
  if (this->pref_.load(&this->trip_) && this->trip_.on && this->trip_.last_fast != 0) {
    this->trip_unsettled_ = true;
    this->restored_.fuel_pct = this->trip_.fuel_pct;
    this->restored_.ev_battery_pct = this->trip_.ev_battery_pct;
    this->restored_.fault_count = this->trip_.fault_count;
    this->restored_.check_engine = this->trip_.check_engine;
    this->restored_.outside_c = this->trip_.has_outside ? this->trip_.outside_c : OUTSIDE_NONE;
    this->restored_.odometer_m = this->trip_.odometer_m;
#ifdef USE_TEXT_SENSOR
    if (this->fault_codes_ != nullptr || this->pending_fault_codes_ != nullptr) {
      this->restored_codes_ = make_unique<SavedCodes>();
      if (this->codes_pref_.load(this->restored_codes_.get())) {
        this->codes_saved_hash_ = codes_hash(this->restored_codes_.get(), sizeof(SavedCodes));
      } else {
        this->restored_codes_.reset();
      }
    }
#endif
    this->detector_.resume(this->trip_.last_fast);
    this->totals_.resume(this->trip_.distance_m, this->trip_.max_speed_kmh, this->trip_.latitude,
                         this->trip_.longitude);
    ESP_LOGI(
        TAG,
        "A trip was under way before the restart: it goes on if the car is moving again, or ends where it last was");
    this->set_timeout("resume", this->detector_.config().stop_delay_s * 1000,
                      [this]() { this->settle_without_fix_(); });
  } else {
    this->trip_ = SavedTrip{};
  }
  // While parked and awake, what the start rule sees, once a minute in the
  // debug log: a drive that never became a trip can be explained afterwards.
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
  this->set_interval("status", 60000, [this]() { this->log_parked_status_(); });
#endif
#ifdef USE_BINARY_SENSOR
  if (this->motion_ != nullptr) {
    // On while the car is being moved: both edges mark movement (off comes a
    // few seconds after the last).
    this->motion_->add_on_state_callback([this](bool on) {
      this->last_motion_ms_ = now_ms() | 1;
      if (!on) {
        this->motion_run_ms_ = 0;
      } else if (this->motion_run_ms_ == 0) {
        this->motion_run_ms_ = now_ms() | 1;
      }
    });
    if (this->motion_->has_state() && this->motion_->state)
      this->last_motion_ms_ = this->motion_run_ms_ = now_ms() | 1;
  }
#endif
#ifdef USE_CRASH_DETECTION
  if (this->crash_ != nullptr) {
    // Reported at once, wherever the car is in its trip
    this->crash_->add_on_crash_callback([this](float delta_v_kmh, float peak_g) {
      Note note{};
      note.crash_kmh = static_cast<uint8_t>(std::clamp(std::lround(delta_v_kmh), 1L, 255L));
      note.impact_dg = static_cast<uint8_t>(std::clamp(std::lround(peak_g * 10), 1L, 255L));
      this->note_(note);
    });
    this->crash_->add_on_rollover_callback([this](float) {
      Note note{};
      note.rollover = true;
      this->note_(note);
    });
  }
#endif
#ifdef USE_TIME
  if (this->time_ != nullptr) {
    // A clock already set at the start ran on through deep sleep or a
    // restart: the time component reports it as synchronized at once, so it
    // takes a second report (SNTP's own) to trust it.
    this->clock_syncs_needed_ = this->time_->now().is_valid() ? 2 : 1;
    this->time_->add_on_time_sync_callback([this]() {
      if (this->clock_syncs_needed_ > 0)
        this->clock_syncs_needed_--;
    });
  }
#endif
  this->arm_crash_detection_();
}

void TripTracker::dump_config() {
  const auto &c = this->detector_.config();
  ESP_LOGCONFIG(TAG,
                "Trip tracker:\n"
                "  Moving at %.0f km/h; a trip starts after %u fixes in a row, %.0f m from where it was parked\n"
                "  Stopped after %" PRIu32 " s below that\n"
                "  Uplinks: %u",
                c.moving_speed_kmh, c.start_fixes, c.start_distance_m, c.stop_delay_s,
                (unsigned) this->listeners_.size());
  if (this->start_motion_ms_ == 0) {
    ESP_LOGCONFIG(TAG, "  Trips start on GPS alone");
  } else {
    ESP_LOGCONFIG(TAG, "  A trip starts only within %" PRIu32 " s of the motion sensor feeling the car move%s",
                  this->start_motion_ms_ / 1000, this->has_motion_sensor() ? "" : " (no motion sensor: GPS alone)");
  }
  if (this->model_[0] != '\0' || this->firmware_[0] != '\0') {
    ESP_LOGCONFIG(TAG, "  Device: %s, firmware %s", this->model_, this->firmware_);
  }
  ESP_LOGCONFIG(TAG, "  On a trip: %s", YESNO(this->is_moving()));
}

bool TripTracker::has_motion_sensor() const {
#ifdef USE_BINARY_SENSOR
  return this->motion_ != nullptr && this->motion_->has_state();
#else
  return false;
#endif
}

uint32_t TripTracker::last_motion_ms() const {
  // Felt all along (a motorway), the sensor says so only once, as it begins.
  // Never past now, as callers subtract it.
  return this->motion_run_ms_ != 0 ? (now_ms() - 1) | 1 : this->last_motion_ms_;
}

void TripTracker::set_vehicle_still(bool still) {
  if (!this->detector_.moving())
    return;
  // Said each second; GNSS noise can set the detector's own note back, so
  // it's logged by what the car said last
  if (still != this->still_logged_) {
    this->still_logged_ = still;
    ESP_LOGI(TAG, "%s",
             still ? LOG_STR_LITERAL("The car says it stands still: GNSS speed alone no longer keeps the trip going")
                   : LOG_STR_LITERAL("The car says it's moving"));
  }
  this->detector_.set_vehicle_still(still);
}

uint32_t TripTracker::still_s() const {
  uint32_t t;
  if (!this->detector_.moving() || this->detector_.going() || !this->now(&t))
    return 0;
  uint32_t still = this->detector_.last_moving();
  return t > still ? t - still : 0;
}

bool TripTracker::now(uint32_t *unix) const {
  if (this->last_fix_ms_ != 0 && this->last_fix_.time != 0) {
    *unix = this->last_fix_.time + (now_ms() - this->last_fix_ms_) / 1000;
    return true;
  }
#ifdef USE_TIME
  if (this->time_ != nullptr && this->clock_syncs_needed_ == 0) {
    auto t = this->time_->now();
    if (t.is_valid()) {
      *unix = t.timestamp;
      return true;
    }
  }
#endif
  return false;
}

Extras TripTracker::extras() const {
  Extras e;
#ifdef USE_SENSOR
  // Below the minimum it isn't the vehicle's battery (the device is on USB power): not sent
  if (this->battery_ != nullptr && this->battery_->has_state() && !std::isnan(this->battery_->state) &&
      this->battery_->state >= this->battery_min_v_)
    e.battery_mv = static_cast<uint16_t>(std::clamp(this->battery_->state * 1000.0f, 0.0f, 65535.0f));
  if (this->temperature_ != nullptr && this->temperature_->has_state() && !std::isnan(this->temperature_->state)) {
    e.has_temperature = true;
    e.temperature_c = static_cast<int8_t>(std::clamp(std::lround(this->temperature_->state), -128L, 127L));
  }
  if (this->signal_ != nullptr && this->signal_->has_state() && !std::isnan(this->signal_->state))
    e.signal_dbm = static_cast<int8_t>(std::clamp(std::lround(this->signal_->state), -128L, -1L));
  // A percentage or count as a byte, VEHICLE_NONE when unread
  auto byte_of = [](const sensor::Sensor *s, float max) -> uint8_t {
    if (s == nullptr || !s->has_state() || std::isnan(s->state))
      return VEHICLE_NONE;
    return static_cast<uint8_t>(std::lround(std::clamp(s->state, 0.0f, max)));
  };
  e.fuel_pct = byte_of(this->fuel_level_, 100.0f);
  e.ev_battery_pct = byte_of(this->ev_battery_, 100.0f);
  e.fault_count = byte_of(this->fault_count_, 254.0f);
  if (this->outside_temperature_ != nullptr && this->outside_temperature_->has_state() &&
      !std::isnan(this->outside_temperature_->state))
    e.outside_c = static_cast<int8_t>(std::clamp(std::lround(this->outside_temperature_->state), -127L, 127L));
  if (this->odometer_ != nullptr && this->odometer_->has_state() && !std::isnan(this->odometer_->state))
    e.odometer_m = static_cast<uint32_t>(std::lround(std::clamp(this->odometer_->state * 1000.0, 1.0, 4.0e9)));
#endif
#ifdef USE_BINARY_SENSOR
  if (this->check_engine_ != nullptr && this->check_engine_->has_state())
    e.check_engine = this->check_engine_->state ? 1 : 0;
#endif
  // Not read since a restart: the values saved with the trip before it
  const Extras &r = this->restored_;
  if (e.fuel_pct == VEHICLE_NONE)
    e.fuel_pct = r.fuel_pct;
  if (e.ev_battery_pct == VEHICLE_NONE)
    e.ev_battery_pct = r.ev_battery_pct;
  if (e.fault_count == VEHICLE_NONE)
    e.fault_count = r.fault_count;
  if (e.check_engine < 0)
    e.check_engine = r.check_engine;
  if (e.outside_c == OUTSIDE_NONE)
    e.outside_c = r.outside_c;
  if (e.odometer_m == 0)
    e.odometer_m = r.odometer_m;
  return e;
}

const char *TripTracker::vin() const {
#ifdef USE_TEXT_SENSOR
  if (this->vin_ != nullptr && this->vin_->has_state())
    return this->vin_->state.c_str();
#endif
  return "";
}

const char *TripTracker::fault_codes() const {
#ifdef USE_TEXT_SENSOR
  if (this->fault_codes_ != nullptr && this->fault_codes_->has_state())
    return this->fault_codes_->state.c_str();
  if (this->restored_codes_ != nullptr)
    return this->restored_codes_->stored;
#endif
  return "";
}

const char *TripTracker::pending_fault_codes() const {
#ifdef USE_TEXT_SENSOR
  if (this->pending_fault_codes_ != nullptr && this->pending_fault_codes_->has_state())
    return this->pending_fault_codes_->state.c_str();
  if (this->restored_codes_ != nullptr && this->restored_codes_->pending_read)
    return this->restored_codes_->pending;
#endif
  return nullptr;
}

void TripTracker::process_fix_(Fix fix) {
  if (fix.time == 0 && !this->now(&fix.time))
    return;  // no time yet: nothing useful to record
  if (this->trip_unsettled_)
    this->settle_trip_(&fix);
  this->last_fix_ = fix;
  this->last_fix_ms_ = now_ms() | 1;
  // GPS drift while the car sits still (a garage, a house, a desk) never
  // starts a trip: the motion sensor must have felt it move lately. Without
  // a motion sensor, GPS decides alone.
  bool can_start =
      this->start_motion_ms_ == 0 || !this->has_motion_sensor() ||
      (this->last_motion_ms() != 0 &&
       // signed: a stamp ORed with 1 can be 1 ms past now
       static_cast<int32_t>(now_ms() - this->last_motion_ms()) < static_cast<int32_t>(this->start_motion_ms_));
  this->detector_.set_can_start(can_start);
  // Creeping in traffic goes on as driving while the motion sensor feels the
  // car move; without one, GNSS noise could keep a parked car's trip going.
  this->detector_.set_creeping(this->has_motion_sensor() && this->last_motion_ms() != 0 &&
                               static_cast<int32_t>(now_ms() - this->last_motion_ms()) < CREEP_MOTION_MS);
  Trip trip = this->detector_.on_fix(fix.time, fix.speed_kmh, fix.latitude, fix.longitude, fix.solid());
  bool moving = this->detector_.moving();
  bool going = this->detector_.going();
  // The first fix of a run at moving speed: if the run becomes a trip, the
  // trip began there, or when the motion sensor's run of movement still going
  // on at that fix began, if that's earlier. (With start_fixes 1, the fix that
  // starts the trip is its own run.)
  bool run_begins = trip == Trip::START ? this->run_first_.time == 0 : !moving && this->detector_.run_length() == 1;
  if (run_begins) {
    this->run_first_ = fix;
    this->run_motion_start_ = 0;
    if (this->motion_run_ms_ != 0) {
      uint32_t ago_s = (now_ms() - this->motion_run_ms_) / 1000;
      if (ago_s > 0 && ago_s < fix.time)
        this->run_motion_start_ = fix.time - ago_s;
    }
  } else if (!moving && this->detector_.run_length() == 0) {
    this->run_first_ = Fix{};  // the run broke off: no trip from it
  }
  TripStart start;
  if (trip == Trip::START) {
    start.first = this->run_first_;
    start.time =
        ::trackcodec::trip_start_time(this->run_first_.time, this->run_motion_start_, this->start_motion_ms_ / 1000);
    start.at_first_fix = start.time == this->run_first_.time;
    this->run_first_ = Fix{};
    this->run_motion_start_ = 0;
  }
  if (trip == Trip::START) {
    const Fix &first = start.first.time != 0 ? start.first : fix;
    this->totals_.start(first.latitude, first.longitude, first.speed_kmh);
    this->totals_.add(fix.latitude, fix.longitude, fix.speed_kmh);
  } else if ((moving || trip == Trip::STOP) && !this->detector_.drifting()) {
    this->totals_.add(fix.latitude, fix.longitude, fix.speed_kmh);
  }
  this->fix_trigger_.trigger(fix);
  // A stop is dated when the car stopped (its first still fix), where it stands now
  Fix stop = fix;
  if (trip == Trip::STOP) {
    stop.time = this->detector_.stopped_at();
    stop.speed_kmh = 0;
  }
  for (auto *l : this->listeners_)
    l->on_trip_fix(trip == Trip::STOP ? stop : fix, trip, moving, going, trip == Trip::START ? &start : nullptr);
  if (trip == Trip::START) {
    ESP_LOGI(TAG, "Trip started %" PRIu32 " s before GPS confirmed it (%s)", fix.time - start.time,
             start.at_first_fix ? "its first fix at moving speed" : "when the motion sensor first felt it");
    this->trip_ = SavedTrip{.last_fast = fix.time,
                            .latitude = fix.latitude,
                            .longitude = fix.longitude,
                            .satellites = fix.satellites,
                            .on = true,
                            .distance_m = this->totals_.distance_m(),
                            .max_speed_kmh = this->totals_.max_speed_kmh()};
    this->save_trip_(true);
    this->trip_start_trigger_.trigger();
  } else if (trip == Trip::STOP) {
    ESP_LOGI(TAG, "Trip stopped: %.1f km, top speed %.0f km/h; the car stopped %" PRIu32 " s ago",
             this->totals_.distance_m() / 1000.0f, this->totals_.max_speed_kmh(), fix.time - stop.time);
    this->trip_ = SavedTrip{};
    this->save_trip_(true);
    this->trip_stop_trigger_.trigger();
  } else if (moving) {
    // Where a restart from now on ends the trip, if the car isn't moving
    // again after it: kept once a minute, at the preferences' own pace
    this->trip_ = SavedTrip{.last_fast = this->detector_.last_moving(),
                            .latitude = fix.latitude,
                            .longitude = fix.longitude,
                            .satellites = fix.satellites,
                            .on = true,
                            .distance_m = this->totals_.distance_m(),
                            .max_speed_kmh = this->totals_.max_speed_kmh()};
    if (now_ms() - this->trip_saved_ms_ >= 60000)
      this->save_trip_(false);
  }
  this->arm_crash_detection_();
}

void TripTracker::log_parked_status_() {
  // Each minute while parked, or while a trip is below moving speed: what
  // keeps it parked, or the trip going (slow fixes while movement is felt
  // count as creeping in traffic)
  if (this->detector_.moving() && (this->last_fix_ms_ == 0 || this->detector_.fast(this->last_fix_.speed_kmh)))
    return;
  char motion[48] = "no motion sensor";
  if (this->has_motion_sensor()) {
    if (this->last_motion_ms() == 0) {
      snprintf(motion, sizeof(motion), "no movement felt");
    } else {
      snprintf(motion, sizeof(motion), "movement felt %" PRIu32 " s ago", (now_ms() - this->last_motion_ms()) / 1000);
    }
  }
  if (this->last_fix_ms_ == 0) {
    ESP_LOGD(TAG, "Parked: no GPS fix yet; %s", motion);
    return;
  }
  const Fix &f = this->last_fix_;
  if (this->detector_.moving()) {
    ESP_LOGD(
        TAG,
        "Trip below moving speed: last fix %" PRIu32 " s ago, %.0f km/h, %u satellites, HDOP %.1f; %s; %s "
        "(it stops %" PRIu32 " s after the car stood still)",
        (now_ms() - this->last_fix_ms_) / 1000, f.speed_kmh, f.satellites, f.hdop / 10.0f, motion,
        this->detector_.going() ? LOG_STR_LITERAL("creeping: the trip goes on") : LOG_STR_LITERAL("standing still"),
        this->detector_.config().stop_delay_s);
    return;
  }
  ESP_LOGD(TAG,
           "Parked: last fix %" PRIu32 " s ago, %.0f km/h, %u satellites, HDOP %.1f, %.0f m from where it's parked, "
           "%u fixes at moving speed in a row; %s",
           (now_ms() - this->last_fix_ms_) / 1000, f.speed_kmh, f.satellites, f.hdop / 10.0f,
           this->detector_.from_parked_m(f.latitude, f.longitude), this->detector_.run_length(), motion);
}

void TripTracker::save_trip_(bool sync) {
#ifdef USE_TEXT_SENSOR
  if (this->trip_.on && (this->fault_codes_ != nullptr || this->pending_fault_codes_ != nullptr)) {
    SavedCodes codes{};
    copy_codes(codes.stored, this->fault_codes());
    const char *pending = this->pending_fault_codes();
    codes.pending_read = pending != nullptr;
    if (pending != nullptr)
      copy_codes(codes.pending, pending);
    const char *permanent = this->permanent_fault_codes();
    codes.permanent_read = permanent != nullptr;
    if (permanent != nullptr)
      copy_codes(codes.permanent, permanent);
    uint32_t hash = codes_hash(&codes, sizeof(codes));
    if (hash != this->codes_saved_hash_ && this->codes_pref_.save(&codes))
      this->codes_saved_hash_ = hash;
  } else if (!this->trip_.on) {
    this->restored_codes_.reset();
  }
#endif
  if (this->trip_.on) {
    Extras e = this->extras();
    this->trip_.odometer_m = e.odometer_m;
    this->trip_.fuel_pct = e.fuel_pct;
    this->trip_.ev_battery_pct = e.ev_battery_pct;
    this->trip_.fault_count = e.fault_count;
    this->trip_.check_engine = e.check_engine;
    this->trip_.has_outside = e.outside_c != OUTSIDE_NONE;
    this->trip_.outside_c = e.outside_c;
  }
  this->pref_.save(&this->trip_);
  this->trip_saved_ms_ = now_ms();
  // A start or stop is written at once: a restart soon after must still find it.
  if (sync)
    global_preferences->sync();
}

void TripTracker::settle_trip_(const Fix *fix) {
  this->trip_unsettled_ = false;
  this->cancel_timeout("resume");
  uint32_t stop_delay_s = this->detector_.config().stop_delay_s;
  if (fix != nullptr && ::trackcodec::trip_went_on(fix->time, this->trip_.last_fast, stop_delay_s)) {
    ESP_LOGI(TAG, "The trip from before the restart goes on");
    return;  // the detector resumed it from its last fast fix
  }
  // The car parked, then the power went: the stop is dated just after the
  // trip's last moving fix, where the car was last seen. Nothing is recorded
  // while a trip stands still, so it follows every record sent before the
  // power went (servers ignore a stop older than the newest position they have).
  Fix stop{};
  stop.time = this->trip_.last_fast + 1;
  stop.latitude = this->trip_.latitude;
  stop.longitude = this->trip_.longitude;
  stop.course_deg = 0;
  stop.altitude_m = NAN;
  stop.satellites = this->trip_.satellites;
  ESP_LOGI(TAG, "The trip from before the restart stopped %s: reporting its stop where the car was last seen",
           fix != nullptr ? "before it (the car isn't moving now)" : "before it (no GPS fix since)");
  this->detector_.abandon();
  for (auto *l : this->listeners_)
    l->on_trip_fix(stop, Trip::STOP, false, false, nullptr);
  this->trip_ = SavedTrip{};
  this->save_trip_(true);
  this->trip_stop_trigger_.trigger();
  this->arm_crash_detection_();
}

void TripTracker::settle_without_fix_() {
  if (!this->trip_unsettled_)
    return;
  uint32_t stop_delay_ms = this->detector_.config().stop_delay_s * 1000;
  // Still felt moving: driving on while the receiver finds its first fix
  // (minutes, at times), so the first fix decides.
  if (this->has_motion_sensor() && this->last_motion_ms() != 0 && now_ms() - this->last_motion_ms() < stop_delay_ms) {
    this->set_timeout("resume", stop_delay_ms, [this]() { this->settle_without_fix_(); });
    return;
  }
  // No fix and no movement for the stop delay (a garage): the car hasn't been
  // driven since.
  this->settle_trip_(nullptr);
}

void TripTracker::note_(const Note &note) {
  uint32_t unix;
  if (!this->now(&unix))
    return;
  for (auto *l : this->listeners_)
    l->on_trip_note(unix, note);
}

void TripTracker::arm_crash_detection_() {
#ifdef USE_CRASH_DETECTION
  // Armed through a trip, from start to stop: a car hit at a red light too
  if (this->crash_ != nullptr)
    this->crash_->set_trip_armed(this->is_moving());
#endif
}

void TripTracker::going_to_sleep(uint32_t next_report_s) {
  uint32_t minutes = (next_report_s + 59) / 60;
  Note note{};
  note.next_report_min = static_cast<uint16_t>(std::clamp<uint32_t>(minutes, 1, 65535));
  this->note_(note);
}

size_t TripTracker::queued() const {
  size_t n = 0;
  for (auto *l : this->listeners_)
    n += l->queued();
  return n;
}

bool TripTracker::all_delivered() const {
  for (auto *l : this->listeners_) {
    if (!l->delivered_any())
      return false;
  }
  return !this->listeners_.empty();
}

void TripTracker::flush() {
  for (auto *l : this->listeners_)
    l->flush();
}

}  // namespace esphome::trip_tracker
