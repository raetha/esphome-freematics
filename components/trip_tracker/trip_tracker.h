#pragma once

#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

#ifdef USE_CRASH_DETECTION
#include "esphome/components/crash_detection/crash_detection.h"
#endif

#include "trip.h"

namespace esphome::trip_tracker {

using ::trackcodec::Trip;

/// A GNSS fix, as the trip tracker passes it on.
struct Fix {
  uint32_t time;  // Unix seconds, UTC
  float latitude;
  float longitude;
  float speed_kmh;
  float course_deg;
  float altitude_m;  // NAN: unknown
  uint8_t satellites;
  uint8_t hdop;  // x 10

  bool solid() const { return ::trackcodec::solid_fix(this->satellites, this->hdop); }
};

/// A vehicle value not read (a byte).
static constexpr uint8_t VEHICLE_NONE = 0xFF;
/// An outside temperature not read (deg C).
static constexpr int8_t OUTSIDE_NONE = -128;

/// What rides along with trip starts, stops, heartbeats and notes.
struct Extras {
  uint16_t battery_mv{0};  // 0: unknown
  bool has_temperature{false};
  int8_t temperature_c{0};
  int8_t signal_dbm{0};  // 0: unknown (cellular off)
  // The vehicle's latest values (vehicle:), for trip stops; VEHICLE_NONE, -1 or 0: none
  uint8_t fuel_pct{VEHICLE_NONE};
  uint8_t ev_battery_pct{VEHICLE_NONE};
  uint8_t fault_count{VEHICLE_NONE};
  int8_t check_engine{-1};
  int8_t outside_c{OUTSIDE_NONE};
  uint32_t odometer_m{0};
};

/// How a trip GNSS has just confirmed began (trackcodec::trip_start_time).
struct TripStart {
  uint32_t time{0};          // Unix seconds
  bool at_first_fix{false};  // it began at first; otherwise earlier, still where the car was parked
  Fix first{};               // the run's first fix at moving speed
};

/// Something to report at once (on_trip_note).
struct Note {
  uint16_t next_report_min{0};  // going to sleep: the next report comes within this many minutes
  uint8_t impact_dg{0};         // a crash: its peak acceleration, tenths of g
  uint8_t crash_kmh{0};         // a crash: its change of speed, km/h
  bool rollover{false};         // the car rolled over
};

/// An uplink (tracker_uplink) that reports this car's trips.
class Listener {
 public:
  /// A fix, with what the trip detector made of it; going: it counted as
  /// moving (fast, or creeping while felt moving). start is set only when
  /// trip is START. A STOP's fix is dated when the car stopped (the first
  /// still fix), with the position where it stands now.
  virtual void on_trip_fix(const Fix &fix, Trip trip, bool moving, bool going, const TripStart *start) = 0;
  /// Something to report now, out of the usual sampling: a crash or a
  /// rollover, or that the device goes to sleep (Note).
  virtual void on_trip_note(uint32_t time, const Note &note) = 0;
  virtual size_t queued() const = 0;
  virtual bool delivered_any() const = 0;
  virtual void flush() = 0;
};

/// Decides once per car when a trip starts and stops (trip.h), from GNSS fixes
/// and the motion sensor, and hands each fix to the uplinks, which decide what
/// to report. A trip starts only soon after the motion sensor felt the car
/// move, so GPS drift in a garage never starts one.
class TripTracker : public Component {
 public:
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_config(const ::trackcodec::TripConfig &config) { this->detector_.set_config(config); }
  void set_start_motion(uint32_t ms) { this->start_motion_ms_ = ms; }
#ifdef USE_BINARY_SENSOR
  void set_motion(binary_sensor::BinarySensor *s) { this->motion_ = s; }
#endif
#ifdef USE_SENSOR
  void set_battery(sensor::Sensor *s) { this->battery_ = s; }
  void set_battery_min_voltage(float v) { this->battery_min_v_ = v; }
  void set_temperature(sensor::Sensor *s) { this->temperature_ = s; }
  void set_signal(sensor::Sensor *s) { this->signal_ = s; }
  /// The cellular signal in dBm; NAN without a signal sensor or a reading.
  float signal_dbm() const { return this->signal_ != nullptr ? this->signal_->state : NAN; }
  void set_fuel_level(sensor::Sensor *s) { this->fuel_level_ = s; }
  void set_outside_temperature(sensor::Sensor *s) { this->outside_temperature_ = s; }
  void set_ev_battery(sensor::Sensor *s) { this->ev_battery_ = s; }
  void set_odometer(sensor::Sensor *s) { this->odometer_ = s; }
  void set_fault_count(sensor::Sensor *s) { this->fault_count_ = s; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_check_engine(binary_sensor::BinarySensor *s) { this->check_engine_ = s; }
#endif
#ifdef USE_CRASH_DETECTION
  void set_crash_detection(crash_detection::CrashDetection *c) { this->crash_ = c; }
#endif
#ifdef USE_TEXT_SENSOR
  void set_vin(text_sensor::TextSensor *s) { this->vin_ = s; }
  void set_fault_codes(text_sensor::TextSensor *s) { this->fault_codes_ = s; }
  void set_pending_fault_codes(text_sensor::TextSensor *s) { this->pending_fault_codes_ = s; }
  void set_permanent_fault_codes(text_sensor::TextSensor *s) { this->permanent_fault_codes_ = s; }
#endif
#ifdef USE_TIME
  void set_time(time::RealTimeClock *t) { this->time_ = t; }
#endif
  void set_model(const char *model) { this->model_ = model; }
  void set_firmware(const char *firmware) { this->firmware_ = firmware; }
  /// The device's model and firmware version ("" when not set).
  const char *model() const { return this->model_; }
  const char *firmware() const { return this->firmware_; }
  void add_listener(Listener *l) { this->listeners_.push_back(l); }

  /// A valid GNSS fix from any source with these members (a GNSS
  /// component's own fix type): epoch (Unix seconds; 0 when unknown), latitude, longitude,
  /// speed_kmh, course_deg, altitude_m, satellites, hdop.
  template<typename F> void add_fix(const F &f) {
    Fix fix{f.epoch,
            f.latitude,
            f.longitude,
            std::isnan(f.speed_kmh) ? 0.0f : f.speed_kmh,
            std::isnan(f.course_deg) ? 0.0f : f.course_deg,
            f.altitude_m,
            f.satellites,
            f.hdop};
    this->process_fix_(fix);
  }

  bool is_moving() const { return this->detector_.moving(); }
  /// What the car itself says (OBD) while a trip stands still: still
  /// (stopped, or switched off), or moving. While it says still, GNSS fixes
  /// at moving speed don't keep the trip going unless the car is felt moving,
  /// so drift (a parking garage) doesn't hold its stop back. Ignored when
  /// parked; cleared when a trip starts or stops.
  void set_vehicle_still(bool still);
  /// Seconds the trip under way has stood still (below moving speed); 0 while
  /// it moves or parked.
  uint32_t still_s() const;
  /// The trip under way's distance (m) and top speed (km/h) from every fix,
  /// or the last trip's once it has stopped.
  float trip_distance_m() const { return this->totals_.distance_m(); }
  float trip_max_speed_kmh() const { return this->totals_.max_speed_kmh(); }
  /// The time now (Unix seconds), from the last fix or the clock once it has
  /// been set since the start; false when unknown. After deep sleep the clock
  /// runs on, but its slow oscillator drifts by minutes over a night, so it
  /// isn't trusted until SNTP or a fix has set it.
  bool now(uint32_t *unix) const;
  /// Loop time of the last fix; 0: none yet.
  uint32_t last_fix_ms() const { return this->last_fix_ms_; }
  const Fix &last_fix() const { return this->last_fix_; }
  Extras extras() const;
  /// The vehicle's VIN and stored fault codes (space-separated), "" when unknown.
  const char *vin() const;
  const char *fault_codes() const;
  /// The pending fault codes, space-separated (empty: none); nullptr: not read.
  const char *pending_fault_codes() const;
  /// The permanent fault codes, space-separated (empty: none); nullptr: not read since the start.
  const char *permanent_fault_codes() const;
  /// Loop time the motion sensor last felt the car move; 0: not since start.
  uint32_t last_motion_ms() const;
  /// Whether a motion sensor is reporting.
  bool has_motion_sensor() const;

  /// Records waiting in all uplinks together.
  size_t queued() const;
  /// Whether every uplink has delivered something since the start.
  bool all_delivered() const;
  /// Send what's queued in every uplink at the next chance.
  void flush();
  /// The device goes to sleep and reports again within this many seconds:
  /// each uplink records that (Home Assistant shows the dongle as reporting
  /// until then) and sends it.
  void going_to_sleep(uint32_t next_report_s);
  /// The longest a stop can wait for the next report when the device sleeps after it (packages/standby.yaml: the
  /// time to sleep, then the heartbeat wake); 0: no such promise (no sleep, or no heartbeat wakes).
  void set_report_after_stop(uint32_t s) { this->report_after_stop_s_ = s; }
  uint32_t report_after_stop_s() const { return this->report_after_stop_s_; }

  Trigger<> *get_trip_start_trigger() { return &this->trip_start_trigger_; }
  Trigger<> *get_trip_stop_trigger() { return &this->trip_stop_trigger_; }
  Trigger<Fix> *get_fix_trigger() { return &this->fix_trigger_; }

 protected:
  void process_fix_(Fix fix);
  void note_(const Note &note);
  void arm_crash_detection_();

  ::trackcodec::TripDetector detector_;
  ::trackcodec::TripTotals totals_;
  uint32_t start_motion_ms_{300000};
  // Movement felt this recently keeps a trip going through creeping speed
  static constexpr int32_t CREEP_MOTION_MS = 60000;
  std::vector<Listener *> listeners_;
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *motion_{nullptr};
#endif
#ifdef USE_CRASH_DETECTION
  crash_detection::CrashDetection *crash_{nullptr};
#endif
#ifdef USE_SENSOR
  sensor::Sensor *battery_{nullptr};
  float battery_min_v_{0};  // below: not the vehicle's battery, not sent
  sensor::Sensor *temperature_{nullptr};
  sensor::Sensor *signal_{nullptr};
  sensor::Sensor *fuel_level_{nullptr};
  sensor::Sensor *ev_battery_{nullptr};
  sensor::Sensor *outside_temperature_{nullptr};
  sensor::Sensor *odometer_{nullptr};
  sensor::Sensor *fault_count_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *check_engine_{nullptr};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *vin_{nullptr};
  text_sensor::TextSensor *fault_codes_{nullptr};
  text_sensor::TextSensor *pending_fault_codes_{nullptr};
  text_sensor::TextSensor *permanent_fault_codes_{nullptr};
#endif
#ifdef USE_TIME
  time::RealTimeClock *time_{nullptr};
#endif
  // A trip under way, kept across restarts: when it was last at moving speed
  // and where it was last seen, where it ends if the device restarts after
  // the car parked.
  struct SavedTrip {
    uint32_t last_fast;  // the last fix at moving speed, Unix seconds; 0 with on false
    float latitude;      // the last fix, at any speed
    float longitude;
    uint8_t satellites;
    bool on;
    // In what was padding, so a trip saved by an older version still loads
    // (its padding was 0: no temperature)
    bool has_outside;
    int8_t outside_c;  // deg C
    float distance_m;  // the totals so far
    float max_speed_kmh;
    // The vehicle's latest values (vehicle:), so a stop reported after a
    // restart (the dongle unplugged once parked) still carries them
    uint32_t odometer_m;
    uint8_t fuel_pct;
    uint8_t ev_battery_pct;
    uint8_t fault_count;
    int8_t check_engine;
  };
  ESPPreferenceObject pref_;
  SavedTrip trip_{};            // as last saved, or to be saved
  uint32_t trip_saved_ms_{0};   // when trip_ was last saved
  bool trip_unsettled_{false};  // trip_ is from before the restart: went on, or ended then?
  Extras restored_{};           // the vehicle's values saved before the restart, until the sensors have their own
#ifdef USE_TEXT_SENSOR
  // The fault codes' text, saved in a record of its own beside the trip: the
  // preferences write it only when it changes, which is seldom.
  struct SavedCodes {
    char stored[49];  // up to 8 codes, as freematics_link lists them
    char pending[49];
    char permanent[49];
    bool pending_read;
    bool permanent_read;
  };
  ESPPreferenceObject codes_pref_;
  uint32_t codes_saved_hash_{0};  // of the codes last saved: a save only when they change
  // Held only from a restart during a trip to the trip's end (save_trip_).
  std::unique_ptr<SavedCodes> restored_codes_;
#endif
  void save_trip_(bool sync);
  void settle_trip_(const Fix *fix);
  void settle_without_fix_();
  void log_parked_status_();
  const char *model_{""};
  const char *firmware_{""};
  Fix last_fix_{};
  uint32_t last_fix_ms_{0};
  uint32_t last_motion_ms_{0};
  // The motion sensor's current run of movement: when it began (0: none now).
  // The sensor stays on a few seconds after the last movement, so a pause
  // longer than that (loading the car, then a wait) ends a run.
  uint32_t motion_run_ms_{0};
  bool still_logged_{false};  // the car's own word, as last logged
  // The run of fixes at moving speed that may become a trip: its first fix,
  // and when the motion sensor's run under way at that fix began (0: none).
  Fix run_first_{};
  uint32_t run_motion_start_{0};
  uint32_t report_after_stop_s_{0};
  uint8_t clock_syncs_needed_{1};  // until 0, the clock isn't trusted
  Trigger<> trip_start_trigger_;
  Trigger<> trip_stop_trigger_;
  Trigger<Fix> fix_trigger_;
};

template<typename... Ts> class TripMovingCondition : public Condition<Ts...>, public Parented<TripTracker> {
 public:
  bool check(const Ts &...x) override { return this->parent_->is_moving(); }
};

}  // namespace esphome::trip_tracker
