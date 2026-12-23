#pragma once
// The record every uplink keeps until its server has it (in memory and in a
// file_queue on the card), whatever its format on the wire: teltonika_uplink
// and compact_gps_uplink encode it. No ESPHome dependencies: tests/cpp builds
// this on the host.

#include <cstdint>

namespace trackcodec {

/// A vehicle value (a byte) not read.
static constexpr uint8_t VEHICLE_NONE = 0xFF;
/// An outside temperature not read (deg C).
static constexpr int8_t OUTSIDE_NONE = -128;

struct Record {
  // Largest first, so the compiler adds no padding: max_queue of these are kept
  // in memory for each uplink.
  uint32_t time;  // Unix seconds, UTC
  float latitude;
  float longitude;
  float speed_kmh;
  float course_deg;
  uint32_t trip_distance_m;  // with has_trip_totals: the trip's distance, on its stop record
  uint32_t odometer_m{0};    // the vehicle's odometer (OBD), on a trip's stop record; 0: not read
  uint16_t battery_mv;       // 0: not sent (GH3000 IO 67)
  int16_t altitude_m;
  uint16_t next_report_min;  // the next report comes within this many minutes (going to sleep); 0: not said
  // Flags, one bit each:
  bool has_location : 1;     // false: a time-only record; Traccar keeps the last position
  bool has_altitude : 1;     // with a location: send altitude_m (2 bytes)
  bool has_temperature : 1;  // temperature_c is known
  bool has_trip_totals : 1;  // a trip's totals (trip_distance_m, trip_max_kmh), on its stop record
  bool rollover : 1;         // the vehicle rolled over (crash_detection)
  // Three values each, in one byte together:
  int8_t motion : 2;             // -1: not sent; 0 or 1 (GH3000 IO 240)
  int8_t check_engine : 2 {-1};  // the vehicle's check engine light (OBD), on a trip's stop; -1: not read; 0 off, 1 on
  uint8_t satellites;
  uint8_t hdop;  // HDOP x 10, as the co-processor reports it (compact batches only)
  uint8_t kind;  // why it was recorded: the tracker's Decision (compact batches only)
  // Extras that ride along with trip starts, stops and heartbeats (and crashes):
  int8_t temperature_c;  // the dongle's (its motion sensor's) temperature (GH3000 IO 72)
  int8_t signal_dbm;     // cellular signal; 0: unknown (GH3000 IO 205, as -dBm)
  uint8_t impact_dg;     // a crash's peak acceleration in tenths of g; 0: none (GH3000 IO 247)
  uint8_t trip_max_kmh;
  // The vehicle's latest values (OBD), on a trip's stop record:
  uint8_t fuel_pct{VEHICLE_NONE};        // fuel level, %
  uint8_t ev_battery_pct{VEHICLE_NONE};  // hybrid or EV battery, %
  uint8_t fault_count{VEHICLE_NONE};     // stored fault codes
  int8_t outside_c{OUTSIDE_NONE};        // outside temperature, deg C
  uint8_t crash_kmh;                     // a crash's change of speed, km/h; 0: none
};
// Each uplink keeps hundreds of these: a field added is weighed against this.
static_assert(sizeof(Record) <= 48, "trackcodec::Record grew past 48 bytes");

/// Whether a record carries any of the vehicle's values.
inline bool has_vehicle(const Record &r) {
  return r.fuel_pct != VEHICLE_NONE || r.ev_battery_pct != VEHICLE_NONE || r.fault_count != VEHICLE_NONE ||
         r.check_engine >= 0 || r.odometer_m != 0 || r.outside_c != OUTSIDE_NONE;
}

}  // namespace trackcodec
