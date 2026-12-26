#pragma once
// Decides when a trip starts and stops from GNSS fixes, once per car: every
// uplink reports the same trips. No ESPHome dependencies: tests/cpp builds it
// on the host.

#include <cmath>
#include <cstdint>
#include <numbers>

namespace trackcodec {

struct TripConfig {
  float moving_speed_kmh = 6;  // at or above: moving
  // Standing still this long: the trip is over (the telelogger waited 180 s).
  // The stop is dated when the car stopped, not when it's decided, so a
  // longer wait costs only how soon the stop is known.
  uint32_t stop_delay_s = 300;
  // A trip under way goes on through fixes at this speed or more while the
  // car is felt moving (set_creeping): stop-and-go traffic below moving speed
  // isn't a stop. A full stop reads under it; a still, parked car's GNSS noise
  // can read above it, which is why the motion sensor must agree.
  float creep_speed_kmh = 2;
  // A trip starts only after this many fixes in a row at moving speed, and
  // this far from where the car was parked: a still receiver with a weak fix
  // (indoors, few satellites) reports speeds above walking pace for a fix or
  // two, and drifts tens of metres.
  uint8_t start_fixes = 3;
  float start_distance_m = 50;
  uint32_t reanchor_s = 900;  // while parked, the parked position is taken again this often
  // GNSS alone is believed over the motion sensor (which may feel nothing on a
  // smooth road) and over the car having said it stands still: this many fixes
  // in a row at this speed or more, far above drift, and to start a trip also
  // this far from where the car was parked. Only fixes with a clear view of the
  // sky count (solid_fix): in a garage a few satellites gave 163 km/h.
  float sure_speed_kmh = 30;
  uint8_t sure_fixes = 3;
  float sure_distance_m = 300;
};

enum class Trip : uint8_t { NONE, START, STOP };

/// Whether a fix is good enough for its speed to be believed on its own.
inline bool solid_fix(uint8_t satellites, uint8_t hdop_x10) { return satellites >= 6 && hdop_x10 <= 30; }

/// Whether a trip under way before a restart went on through it: the car was
/// at moving speed again (now, a fix's time) within the stop delay of the
/// trip's last fast fix. Otherwise the trip ended while the device was off (the
/// car parked, then the dongle unplugged or the power cut).
inline bool trip_went_on(uint32_t now, uint32_t last_fast, uint32_t stop_delay_s) {
  return now < last_fast || now - last_fast < stop_delay_s;
}

/// When a trip GNSS has just confirmed began (Unix seconds). GNSS decides
/// whether the car is on a trip; when it began is earlier than its confirming
/// fix: at the first fix of the run at moving speed, or earlier still when the
/// motion sensor had been feeling movement without a pause since before that
/// fix (motion_start, 0: no such run), as when the receiver is still finding
/// its first fix while the car drives off. max_back_s bounds how far before
/// the first fast fix the motion sensor may take the start: loading the car
/// just before driving off is not the trip.
inline uint32_t trip_start_time(uint32_t first_fast, uint32_t motion_start, uint32_t max_back_s) {
  if (motion_start == 0 || motion_start >= first_fast)
    return first_fast;
  uint32_t earliest = first_fast > max_back_s ? first_fast - max_back_s : 0;
  return motion_start > earliest ? motion_start : earliest;
}

/// Seconds from then to now; 0 when the clock has stepped back past then (a
/// clock corrected after waking from deep sleep).
inline uint32_t elapsed(uint32_t now, uint32_t then) { return now > then ? now - then : 0; }

/// A trip's distance and top speed, from every fix while it's on, so a
/// server sent only its start and stop still learns them. Distance counts from
/// the last point counted, and a fix counts only at or above min_speed_kmh: a
/// car standing at a light drifts a few metres a fix, which would add up,
/// while a car creeping below that speed gets its distance at its next fix
/// above it.
class TripTotals {
 public:
  static constexpr float MIN_SPEED_KMH = 3;

  /// A trip begins: its first fix (the run's first fix at moving speed).
  void start(float latitude, float longitude, float speed_kmh) {
    this->distance_m_ = 0;
    this->max_speed_kmh_ = 0;
    this->has_point_ = false;
    this->add(latitude, longitude, speed_kmh, true);
  }
  /// Carry on from saved totals (a restart during the trip), from a point.
  void resume(float distance_m, float max_speed_kmh, float latitude, float longitude) {
    this->distance_m_ = distance_m;
    this->max_speed_kmh_ = max_speed_kmh;
    this->has_point_ = false;
    this->add(latitude, longitude, 0, true);
  }
  /// A fix during the trip; counted is for the first point, whatever its speed.
  void add(float latitude, float longitude, float speed_kmh, bool counted = false) {
    if (std::isnan(latitude) || std::isnan(longitude))
      return;
    if (!std::isnan(speed_kmh) && speed_kmh > this->max_speed_kmh_)
      this->max_speed_kmh_ = speed_kmh;
    if (!counted && this->has_point_ && !(speed_kmh >= MIN_SPEED_KMH))
      return;
    if (this->has_point_)
      this->distance_m_ += metres(this->lat_, this->lon_, latitude, longitude);
    this->lat_ = latitude;
    this->lon_ = longitude;
    this->has_point_ = true;
  }
  float distance_m() const { return this->distance_m_; }
  float max_speed_kmh() const { return this->max_speed_kmh_; }

  /// Great-circle distance (haversine), in metres.
  static float metres(float lat1, float lon1, float lat2, float lon2) {
    constexpr double rad = std::numbers::pi / 180.0;
    double dlat = (lat2 - lat1) * rad;
    double dlon = (lon2 - lon1) * rad;
    double a = std::sin(dlat / 2) * std::sin(dlat / 2) +
               std::cos(lat1 * rad) * std::cos(lat2 * rad) * std::sin(dlon / 2) * std::sin(dlon / 2);
    return static_cast<float>(2 * 6371000.0 * std::asin(std::sqrt(a)));
  }

 protected:
  float distance_m_{0};
  float max_speed_kmh_{0};
  bool has_point_{false};
  float lat_{0};
  float lon_{0};
};

class TripDetector {
 public:
  explicit TripDetector(const TripConfig &config = TripConfig()) : config_(config) {}
  void set_config(const TripConfig &config) { this->config_ = config; }
  const TripConfig &config() const { return this->config_; }

  bool moving() const { return this->moving_; }
  /// Fixes in a row at moving speed while parked (0 on a trip): 1 at a run's first.
  uint8_t run_length() const { return this->fast_fixes_; }
  /// Metres from where the car is parked; infinite when unknown.
  float from_parked_m(float latitude, float longitude) const { return this->distance_m_(latitude, longitude); }
  /// Whether a fix at this speed counts as moving.
  bool fast(float speed_kmh) const { return speed_kmh >= this->config_.moving_speed_kmh; }

  /// Whether a trip may start now: false while the car sits still, so GPS
  /// drift in a garage or a house never starts one (unless GNSS is sure:
  /// sure_speed_kmh and sure_distance_m). A trip under way isn't affected.
  void set_can_start(bool can) { this->can_start_ = can; }
  /// Whether the car has been felt moving lately (the motion sensor): a trip
  /// under way then goes on through fixes at creeping speed.
  void set_creeping(bool felt) { this->felt_moving_ = felt; }
  /// What the car itself says (OBD), on a trip: still (stopped, or switched
  /// off) or moving. While it says still, a fix at moving speed counts only
  /// while the car is felt moving (GNSS drift in a garage doesn't keep the trip
  /// going); the first fix that counts so, the car saying it moves, or
  /// sure_fixes at sure_speed_kmh ends that. Cleared when a trip starts or stops.
  void set_vehicle_still(bool still) { this->vehicle_still_ = still; }
  bool vehicle_still() const { return this->vehicle_still_; }
  /// The trip's last fix at moving speed, or creeping speed while felt moving
  /// (Unix seconds): the stop delay counts from it.
  uint32_t last_moving() const { return this->last_fast_; }
  /// Whether the last fix counted as moving (fast, or creeping while felt moving).
  bool going() const { return this->going_; }
  /// Whether the last fix was taken for drift: the car says it stands still.
  /// Its speed and distance aren't the trip's.
  bool drifting() const { return this->drifting_; }
  /// When the car stopped: the first fix after the trip's last moving one
  /// (Unix seconds). What a stop is dated.
  uint32_t stopped_at() const { return this->still_since_ != 0 ? this->still_since_ : this->last_fast_; }

  /// Carry on a trip that was under way before a restart (trip_went_on): the
  /// stop delay counts from last_fast, the trip's last fix at moving speed.
  void resume(uint32_t last_fast) {
    this->moving_ = true;
    this->fast_fixes_ = 0;
    this->last_fast_ = last_fast;
    // When it stopped isn't known: just after its last moving fix, until a fix says it's moving
    this->still_since_ = last_fast + 1;
    this->vehicle_still_ = false;
  }
  /// The trip under way ended without a stop from this detector (it ended
  /// while the device was off): parked again.
  void abandon() {
    this->moving_ = false;
    this->vehicle_still_ = false;
  }

  /// A valid fix at time now (Unix seconds). Without a position (NaN), only
  /// the speed decides a trip's start. solid: solid_fix().
  Trip on_fix(uint32_t now, float speed_kmh, float latitude = NAN, float longitude = NAN, bool solid = true) {
    if (solid && speed_kmh >= this->config_.sure_speed_kmh) {
      if (this->sure_run_ < this->config_.sure_fixes)
        this->sure_run_++;
    } else {
      this->sure_run_ = 0;
    }
    const bool sure = this->sure_run_ >= this->config_.sure_fixes;
    if (sure)
      this->vehicle_still_ = false;  // it said so at a stop it has since driven on from
    // The car says it stands still: only a fix while it's felt moving counts
    bool drift = this->moving_ && this->vehicle_still_ && !this->felt_moving_;
    this->drifting_ = drift;
    bool is_fast = this->fast(speed_kmh) && !drift;
    bool creeping = this->moving_ && this->felt_moving_ && speed_kmh >= this->config_.creep_speed_kmh;
    this->going_ = is_fast || creeping;
    if (this->going_) {
      this->last_fast_ = now;
      this->still_since_ = 0;
      this->vehicle_still_ = false;
    } else if (this->moving_ && this->still_since_ == 0) {
      this->still_since_ = now;
    }
    if (!this->moving_) {
      if (!this->has_anchor_ || elapsed(now, this->anchored_at_) >= this->config_.reanchor_s)
        this->anchor_(now, latitude, longitude);
      const float from_parked = this->distance_m_(latitude, longitude);
      const bool may_start =
          this->can_start_ || (sure && std::isfinite(from_parked) && from_parked >= this->config_.sure_distance_m);
      this->fast_fixes_ = is_fast && may_start ? this->fast_fixes_ + 1 : 0;
      if (this->fast_fixes_ >= this->config_.start_fixes && from_parked >= this->config_.start_distance_m) {
        this->moving_ = true;
        this->fast_fixes_ = 0;
        this->still_since_ = 0;
        this->vehicle_still_ = false;
        return Trip::START;
      }
      return Trip::NONE;
    }
    // Standing still the stop delay, counted from when the car stopped: the
    // stop and the parked record sent with it are that far apart, which
    // confirms the stop for servers that wait for it (Traccar: 300 s)
    if (!this->going_ && this->still_since_ != 0 && elapsed(now, this->still_since_) >= this->config_.stop_delay_s) {
      this->moving_ = false;
      this->vehicle_still_ = false;
      this->anchor_(now, latitude, longitude);
      return Trip::STOP;
    }
    return Trip::NONE;
  }

 protected:
  // Where the car is parked, for the start distance.
  void anchor_(uint32_t now, float latitude, float longitude) {
    this->anchor_lat_ = latitude;
    this->anchor_lon_ = longitude;
    this->anchored_at_ = now;
    this->has_anchor_ = !std::isnan(latitude) && !std::isnan(longitude);
  }

  // Metres from the parked position (equirectangular, plenty for tens of
  // metres); infinite when either position is unknown, so speed alone decides.
  float distance_m_(float latitude, float longitude) const {
    if (!this->has_anchor_ || std::isnan(latitude) || std::isnan(longitude))
      return INFINITY;
    constexpr float deg_to_m = 111195.0f;  // metres per degree of latitude
    float dlat = (latitude - this->anchor_lat_) * deg_to_m;
    float dlon = (longitude - this->anchor_lon_) * deg_to_m * std::cos(latitude * std::numbers::pi_v<float> / 180.0f);
    return std::sqrt(dlat * dlat + dlon * dlon);
  }

  TripConfig config_;
  bool moving_{false};
  bool can_start_{true};
  bool felt_moving_{false};
  bool going_{false};
  bool vehicle_still_{false};
  bool drifting_{false};
  uint8_t sure_run_{0};      // fixes in a row at sure_speed_kmh or more, at most sure_fixes
  uint32_t still_since_{0};  // a trip under way: the first fix since its last moving one; 0: moving
  uint8_t fast_fixes_{0};
  uint32_t last_fast_{0};
  bool has_anchor_{false};
  uint32_t anchored_at_{0};
  float anchor_lat_{0};
  float anchor_lon_{0};
};

}  // namespace trackcodec
