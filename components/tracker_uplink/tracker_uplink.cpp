#include "tracker_uplink.h"

#include <algorithm>
#include <cmath>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/components/network/util.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif

namespace esphome::tracker_uplink {

static const char *const TAG = "tracker_uplink";
static constexpr uint32_t RESTART_TIMEOUT_ID = 0;

// Timing uses the loop's start time, as ESPHome asks of components.
static uint32_t now_ms() { return App.get_loop_component_start_time(); }

void TrackerUplink::setup() {
  // Everything that needs memory is allocated here, once. With a store (the
  // card) memory holds only the next records to send: two sends' worth.
  this->backlog_.init(this->memory_records_(), this->store_);
  if (!this->backlog_.empty())
    ESP_LOGI(TAG, "%u records from before the restart to send", (unsigned) this->backlog_.size());
  this->last_tick_ = now_ms();
  if (!this->transport_->setup(this->batch_max_))
    this->mark_failed();
  get_mac_address_raw(this->mac_.data());
  this->transport_->set_identity(this->parent_->model(), this->parent_->firmware(), this->mac_.data());
}

bool TrackerUplink::set_device_id(const std::string &id) {
  if (!this->transport_->set_device_id(id.c_str())) {
    ESP_LOGW(TAG, "Device ID not changed: 1 to 32 printable ASCII characters, or empty for the configured one");
    return false;
  }
  if (this->transport_->device_id_is_default()) {
    ESP_LOGD(TAG, "%s device ID: the configured one", this->transport_->server());
  } else {
    ESP_LOGI(TAG, "%s device ID: set at run time, %u characters", this->transport_->server(), (unsigned) id.size());
  }
  return true;
}

void TrackerUplink::dump_config() {
  const auto &c = this->sampler_.config();
  ESP_LOGCONFIG(TAG,
                "Uplink to %s:\n"
                "  Send interval: %" PRIu32 " s\n"
                "  Queue: %u records in memory%s, up to %u per send",
                this->transport_->server(), this->send_interval_ / 1000, (unsigned) this->memory_records_(),
                this->store_ != nullptr ? LOG_STR_LITERAL(" (the next to send; every record on the card)") : "",
                this->batch_max_);
  if (c.moving_interval_s == 0) {
    ESP_LOGCONFIG(TAG, "  Moving: trip starts and stops only (with each trip's distance and top speed)");
  } else if (c.turn_angle_deg > 0) {
    ESP_LOGCONFIG(TAG, "  Moving: a record every %" PRIu32 " s or on a %.0f deg turn", c.moving_interval_s,
                  c.turn_angle_deg);
  } else {
    ESP_LOGCONFIG(TAG, "  Moving: a record every %" PRIu32 " s", c.moving_interval_s);
  }
  if (c.heartbeat_s == 0) {
    ESP_LOGCONFIG(TAG, "  Parked: no heartbeats");
  } else {
    ESP_LOGCONFIG(TAG, "  Parked: a heartbeat every %" PRIu32 " s", c.heartbeat_s);
  }
  if (this->next_report_on_stop_) {
    ESP_LOGCONFIG(TAG, "  Sleeping after a stop: the stop says when the next report comes, with no report of its own");
  }
  if (this->report_on_wifi_) {
    ESP_LOGCONFIG(TAG, "  Reports each time Wi-Fi connects");
  }
  this->transport_->dump_config();
#ifdef USE_FILE_QUEUE
  if (this->store_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  Records kept on file until delivered (%s)",
                  this->backlog_.stored() ? "ready" : "unavailable");
  }
#endif
  // Shown whenever a log viewer connects, so it says how the uplink is doing now.
  ESP_LOGCONFIG(TAG, "  Waiting: %u records; delivered since boot: %" PRIu32 " (%" PRIu32 " bytes sent)",
                (unsigned) this->queued(), this->records_sent_, this->transport_->bytes_sent());
  if (this->last_ack_at_ != 0) {
    ESP_LOGCONFIG(TAG, "  Last answer from %s: %" PRIu32 " s ago", this->transport_->server(),
                  (now_ms() - this->last_ack_at_) / 1000);
  } else {
    ESP_LOGCONFIG(TAG, "  Last answer from %s: none since boot", this->transport_->server());
  }
}

Record TrackerUplink::base_record_(uint32_t time, Decision why) const {
  Record r{};
  r.time = time;
  r.kind = static_cast<uint8_t>(why);
  r.motion = -1;
  // Battery, temperature, signal and motion ride along on trip starts, stops,
  // heartbeats and notes only.
  if (why == Decision::START || why == Decision::STOP || why == Decision::HEARTBEAT) {
    r.motion = this->parent_->is_moving() ? 1 : 0;
    this->set_extras_(r);
  }
  if (why == Decision::STOP) {
    // The trip's distance and top speed, from every fix: a server sent only
    // the start and the stop still gets them.
    r.has_trip_totals = true;
    r.trip_distance_m = static_cast<uint32_t>(std::lround(std::max(this->parent_->trip_distance_m(), 0.0f)));
    r.trip_max_kmh = static_cast<uint8_t>(std::lround(std::clamp(this->parent_->trip_max_speed_kmh(), 0.0f, 255.0f)));
    // The vehicle's latest values, once a trip
    trip_tracker::Extras e = this->parent_->extras();
    r.fuel_pct = e.fuel_pct;
    r.ev_battery_pct = e.ev_battery_pct;
    r.fault_count = e.fault_count;
    r.check_engine = e.check_engine;
    r.odometer_m = e.odometer_m;
  }
  return r;
}

void TrackerUplink::set_extras_(Record &r) const {
  trip_tracker::Extras e = this->parent_->extras();
  r.battery_mv = e.battery_mv;
  r.has_temperature = e.has_temperature;
  r.temperature_c = e.temperature_c;
  r.signal_dbm = e.signal_dbm;
}

void TrackerUplink::set_location_(Record &r, const trip_tracker::Fix &fix) const {
  r.has_location = true;
  r.latitude = fix.latitude;
  r.longitude = fix.longitude;
  r.speed_kmh = fix.speed_kmh;
  r.course_deg = fix.course_deg;
  r.satellites = fix.satellites;
  r.hdop = fix.hdop;
  if (this->altitude_ && !std::isnan(fix.altitude_m)) {
    r.has_altitude = true;
    r.altitude_m = static_cast<int16_t>(std::lround(std::clamp(fix.altitude_m, -32768.0f, 32767.0f)));
  }
}

void TrackerUplink::on_trip_fix(const trip_tracker::Fix &fix, trip_tracker::Trip trip, bool moving, bool going,
                                const trip_tracker::TripStart *start) {
  Decision why = this->sampler_.on_fix(fix.time, fix.course_deg, trip, moving, going);
  if (why == Decision::NONE)
    return;
  if (why == Decision::START && start != nullptr && start->time < fix.time) {
    // The trip began before the fix that confirmed it: the start record is
    // dated then. Begun at the run's first fast fix, it has that fix's
    // position; begun earlier (the motion sensor felt the car move before
    // GNSS saw it), none, as the car was still where it was parked: servers
    // keep the last position they have. The first fast fix, then this one,
    // follow as fixes of the trip.
    Record s = this->base_record_(start->time, Decision::START);
    if (start->at_first_fix)
      this->set_location_(s, start->first);
    this->enqueue_(s);
    if (!start->at_first_fix && start->first.time > start->time && start->first.time < fix.time) {
      Record first = this->base_record_(start->first.time, Decision::RECORD);
      this->set_location_(first, start->first);
      this->enqueue_(first);
    }
    why = Decision::RECORD;
  }
  // A stop is dated when the car stopped, or just after a record sent since
  Record r = this->base_record_(why == Decision::STOP ? this->sampler_.stop_time() : fix.time, why);
  this->set_location_(r, fix);
  // The stop's fix is dated when the car stopped; the fix that decided it is now
  uint32_t decided = this->parent_->last_fix().time;
  bool parked = why == Decision::STOP && this->sampler_.confirm_stop(decided);
  // The device sleeps after a stop, so the stop can say when it reports next, in the batch's newest record
  uint32_t promise_s = why == Decision::STOP && this->next_report_on_stop_ ? this->parent_->report_after_stop_s() : 0;
  uint16_t promise_min = static_cast<uint16_t>(std::min<uint32_t>((promise_s + 59) / 60, 65535));
  if (promise_s != 0 && !parked)
    r.next_report_min = promise_min;
  this->enqueue_(r);
  if (parked) {
    // Parked now, where it stopped: confirms the stop to a server that waits
    // for a later parked position, before the car can drive off again
    Record p = this->base_record_(decided, Decision::HEARTBEAT);
    this->set_location_(p, fix);
    if (promise_s != 0)
      p.next_report_min = promise_min;
    this->enqueue_(p);
  }
  if (promise_s != 0)
    this->promise_.promise(parked ? decided : r.time, promise_min);
  // The parking spot and heartbeats go out at once.
  if (why == Decision::STOP || why == Decision::HEARTBEAT)
    this->flush_requested_ = true;
}

void TrackerUplink::on_trip_note(uint32_t time, const trip_tracker::Note &note) {
  // Going to sleep soon after a stop that already said when the next report comes: nothing new to say
  if (note.impact_dg == 0 && note.crash_kmh == 0 && !note.rollover &&
      this->promise_.covers(time, note.next_report_min)) {
    ESP_LOGD(TAG, "No report before sleeping to %s: the stop said when the next one comes", this->transport_->server());
    return;
  }
  bool moving = this->parent_->is_moving();
  // On a trip it's a fix (the trip goes on); parked, a heartbeat.
  Record r = this->base_record_(time, moving ? Decision::RECORD : Decision::HEARTBEAT);
  if (moving)
    this->set_extras_(r);  // the extras a heartbeat carries
  r.impact_dg = note.impact_dg;
  r.crash_kmh = note.crash_kmh;
  r.rollover = note.rollover;
  r.next_report_min = note.next_report_min;
  uint32_t fix_ms = this->parent_->last_fix_ms();
  if (fix_ms != 0 && now_ms() - fix_ms < 10000)
    this->set_location_(r, this->parent_->last_fix());
  this->enqueue_(r);
  this->sampler_.recorded(time);
  this->flush_requested_ = true;
}

void TrackerUplink::enqueue_(const Record &record) {
  this->promise_.clear();  // anything queued after a stop's promise says more than it did
  switch (this->backlog_.add(record, this->in_flight_)) {
    case ::trackcodec::Added::OK:
      break;
    case ::trackcodec::Added::DROPPED_OLDEST:
      ESP_LOGW(TAG, "Queue full: dropped the oldest unsent record");
      break;
    case ::trackcodec::Added::DROPPED:
      ESP_LOGW(TAG, "Queue full: record dropped");
      break;
  }
  ESP_LOGV(TAG, "Queued a record for %s (%u waiting%s)", this->transport_->server(), (unsigned) this->backlog_.size(),
           this->backlog_.stored() ? ", on file" : "");
}

void TrackerUplink::send_() {
  this->last_send_ = now_ms();
  this->flush_requested_ = false;
  this->transport_->set_vehicle_text(this->parent_->vin(), this->parent_->fault_codes(),
                                     this->parent_->pending_fault_codes(), this->parent_->permanent_fault_codes(),
                                     this->parent_->make_fault_codes());
  size_t n = this->transport_->send(this->backlog_.memory(), this->batch_max_);
  if (n > 0)
    this->in_flight_ = n;
}

void TrackerUplink::report_on_wifi_join_(uint32_t now) {
#ifdef USE_WIFI
  // Wi-Fi coming and going at the edge of its range reports once in a while, not at each connection
  static constexpr uint32_t WIFI_REPORT_GAP_MS = 10 * 60 * 1000;
  if (wifi::global_wifi_component == nullptr || !wifi::global_wifi_component->is_connected()) {
    this->wifi_reported_ = false;
    return;
  }
  if (this->wifi_reported_)
    return;
  if (this->last_wifi_report_ != 0 && now - this->last_wifi_report_ < WIFI_REPORT_GAP_MS) {
    this->wifi_reported_ = true;
    return;
  }
  if (!this->report_now_(now))
    return;
  this->wifi_reported_ = true;
  this->last_wifi_report_ = now | 1;
  ESP_LOGD(TAG, "On Wi-Fi: reporting to %s", this->transport_->server());
#endif
}

// One record now (a heartbeat, or a position during a trip): false until the
// clock is set, or during a trip until there's a fresh fix.
bool TrackerUplink::report_now_(uint32_t now) {
  uint32_t unix;
  if (!this->parent_->now(&unix))
    return false;
  // During a trip (arriving home), a position on the way: a heartbeat says parked, which would end the trip
  bool moving = this->parent_->is_moving();
  uint32_t fix_ms = this->parent_->last_fix_ms();
  bool fresh = fix_ms != 0 && now - fix_ms < 10000;
  if (moving && !fresh)
    return false;
  Record r = this->base_record_(unix, moving ? Decision::RECORD : Decision::HEARTBEAT);
  if (fresh)
    this->set_location_(r, this->parent_->last_fix());
  this->enqueue_(r);
  this->sampler_.recorded(unix);
  this->flush_requested_ = true;
  return true;
}

void TrackerUplink::loop() {
  uint32_t now = now_ms();
  if (this->report_on_wifi_)
    this->report_on_wifi_join_(now);
  if (!this->wanted_reported_ && this->transport_->report_wanted() && this->report_now_(now)) {
    this->wanted_reported_ = true;
    ESP_LOGD(TAG, "A new firmware image: reporting to %s", this->transport_->server());
  }

  // Heartbeats while parked without a fix (the sampler ignores this while fixes flow).
  if (now - this->last_tick_ >= 1000) {
    this->last_tick_ = now;
    uint32_t unix;
    if (this->parent_->now(&unix) && this->sampler_.on_tick(unix, this->parent_->is_moving()) == Decision::HEARTBEAT) {
      this->enqueue_(this->base_record_(unix, Decision::HEARTBEAT));
      this->flush_requested_ = true;
    }
  }

  if (this->in_flight_ > 0) {
    switch (this->transport_->poll(now)) {
      case SendResult::PENDING:
        return;
      case SendResult::ACKED: {
        size_t n = std::min({this->in_flight_, this->transport_->acked(), this->backlog_.memory().size()});
        this->backlog_.acknowledged(n);
        this->records_sent_ += n;
        this->last_ack_at_ = now | 1;  // never 0
        ESP_LOGI(TAG, "%s took %u records%s", this->transport_->server(), (unsigned) n, this->transport_->ack_note());
        break;
      }
      case SendResult::RETRY:
        this->flush_requested_ = true;
        break;
      case SendResult::FAILED:
        break;  // again at the next send interval (or sooner, on a stop)
    }
    this->in_flight_ = 0;
  }

  // Between batches: the transport's own work (an upload), never in the way
  // of a batch that's due.
  bool batch_due = !this->backlog_.memory().empty() &&
                   (this->flush_requested_ || this->backlog_.memory().size() >= this->batch_max_ ||
                    now - this->last_send_ >= this->send_interval_);
  this->transport_->background(now, !batch_due || !network::is_connected());
  uint8_t requests = this->transport_->take_requests();
  if (requests & REQUEST_KEEP_AWAKE)
    this->keep_awake_trigger_.trigger();
  if (requests & REQUEST_RESTART) {
    // A moment for the log line and the card's writers; safe_reboot syncs the queues
    ESP_LOGW(TAG, "Restarting: the server asked");
    this->set_timeout(RESTART_TIMEOUT_ID, 2000, []() { App.safe_reboot(); });
  }
  bool uploading = this->transport_->uploading(now);
  if (uploading != this->uploading_) {
    this->uploading_ = uploading;
    this->log_upload_trigger_.trigger(uploading);
  }

  // Records kept on the card come back into memory as the card's writer
  // reads them (it never makes the loop wait).
  if (now - this->last_refill_ >= 1000) {
    this->last_refill_ = now;
    this->backlog_.refill();
  }
  if (!network::is_connected())
    return;
  this->transport_->receive();
  if (this->backlog_.memory().empty())
    return;
  bool due = this->flush_requested_ || this->backlog_.memory().size() >= this->batch_max_ ||
             now - this->last_send_ >= this->send_interval_;
  if (due && this->transport_->ready())
    this->send_();
}

}  // namespace esphome::tracker_uplink
