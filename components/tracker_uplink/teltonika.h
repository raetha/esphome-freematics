#pragma once
// Teltonika's AVL formats over UDP, as Traccar's Teltonika decoder reads them
// (traccar/src/main/java/org/traccar/protocol/TeltonikaProtocolDecoder.java:
// decodeUdp, parseData, decodeLocation, decodeParameter), and as Teltonika
// documents them for its trackers:
//
// - Codec 8 (and 8E, its extension to IO ids above 255 and values of any
//   length): what Teltonika's current trackers send, so nearly every tracking
//   platform reads it. 30 bytes a record before IO values. Values use the IO
//   ids of Teltonika's FMB trackers, which servers name (Traccar names the
//   FMB-only ones when the device's model is set to an FMB, such as FMB003).
// - GH3000 (codec 7): the densest record Traccar reads, 17 bytes for time,
//   position, course, speed and satellites (19 with altitude), with IO values
//   Traccar mostly keeps as numbered attributes. Older, so fewer platforms
//   read it.
//
// Servers read the codec from each packet (Traccar has one Teltonika port for
// all of them), so packets can mix: in CODEC_AUTO each packet is GH3000 unless
// a record carries what only codec 8 or 8E can. Every server acknowledges
// each UDP packet the same way, so the device knows what arrived. No ESPHome dependencies: tests/cpp builds this on the
// host.

#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstddef>

namespace trackcodec {

// Seconds between 1970-01-01 and 2007-01-01, the GH3000 epoch.
static constexpr uint32_t GH3000_EPOCH = 1167609600UL;

// A vehicle value (a byte) not read.
static constexpr uint8_t VEHICLE_NONE = 0xFF;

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
  uint8_t satellites;
  int8_t motion;  // -1: not sent; 0 or 1 (GH3000 IO 240)
  uint8_t hdop;   // HDOP x 10, as the co-processor reports it (compact batches only)
  uint8_t kind;   // why it was recorded: the tracker's Decision (compact batches only)
  // Extras that ride along with trip starts, stops and heartbeats (and impacts):
  int8_t temperature_c;  // the dongle's (its motion sensor's) temperature (GH3000 IO 72)
  int8_t signal_dbm;     // cellular signal; 0: unknown (GH3000 IO 205, as -dBm)
  uint8_t impact_dg;     // an impact's peak in tenths of g; 0: none (GH3000 IO 247)
  uint8_t trip_max_kmh;
  // The vehicle's latest values (OBD), on a trip's stop record:
  uint8_t fuel_pct{VEHICLE_NONE};        // fuel level, %
  uint8_t ev_battery_pct{VEHICLE_NONE};  // hybrid or EV battery, %
  uint8_t fault_count{VEHICLE_NONE};     // stored fault codes
  int8_t check_engine{-1};               // -1: not read; 0 off, 1 on
};
// Each uplink keeps hundreds of these: a field added is weighed against this.
static_assert(sizeof(Record) <= 48, "trackcodec::Record grew past 48 bytes");

/// Whether a record carries any of the vehicle's values.
inline bool has_vehicle(const Record &r) {
  return r.fuel_pct != VEHICLE_NONE || r.ev_battery_pct != VEHICLE_NONE || r.fault_count != VEHICLE_NONE ||
         r.check_engine >= 0 || r.odometer_m != 0;
}

// GH3000 IO elements Traccar keeps as io<id> attributes (its GH3000 decoder
// names only a few: 67 battery, 240 motion). Values are unsigned there.
static constexpr uint8_t IO_TEMPERATURE = 72;  // degrees C; above 127 is negative (subtract 256)
static constexpr uint8_t IO_SIGNAL = 205;      // cellular signal, -dBm (85: -85 dBm)
static constexpr uint8_t IO_IMPACT = 247;      // an impact's peak, tenths of g
static constexpr uint8_t IO_BATTERY = 67;      // millivolts (Traccar: battery)
static constexpr uint8_t IO_MOTION = 240;      // 0 or 1 (Traccar: motion)
static constexpr uint8_t IO_TRIP = 199;        // 4 bytes: the trip's distance, metres (Teltonika's trip odometer id)

// The 1-byte IO elements a record carries, in ids[] and values[]; returns how many.
inline size_t io_bytes(const Record &r, uint8_t *ids, uint8_t *values) {
  size_t n = 0;
  if (r.motion >= 0) {
    ids[n] = IO_MOTION;
    values[n++] = r.motion ? 1 : 0;
  }
  if (r.has_temperature) {
    ids[n] = IO_TEMPERATURE;
    values[n++] = static_cast<uint8_t>(r.temperature_c);
  }
  if (r.signal_dbm < 0) {
    ids[n] = IO_SIGNAL;
    values[n++] = static_cast<uint8_t>(-r.signal_dbm);
  }
  if (r.impact_dg > 0) {
    ids[n] = IO_IMPACT;
    values[n++] = r.impact_dg;
  }
  return n;
}

// Bytes a record takes in a packet; repeat: a record without a position
// repeats the last one sent (no altitude).
inline size_t record_size(const Record &r, bool repeat = false) {
  size_t n = 4 + 1;  // time, global mask
  if (r.has_location || repeat)
    n +=
        1 + 8 + 1 + 1 + 1 + (r.has_location && r.has_altitude ? 2 : 0);  // mask, lat/lon, altitude, course, speed, sats
  uint8_t ids[4], values[4];
  size_t bytes = io_bytes(r, ids, values);
  if (bytes > 0)
    n += 1 + 2 * bytes;  // count, then an id and a 1-byte value each
  if (r.battery_mv > 0)
    n += 1 + 1 + 2;  // count, id, 2-byte value
  if (r.has_trip_totals)
    n += 1 + 1 + 4;  // count, id, 4-byte value
  return n;
}

inline size_t header_size(size_t id_len) { return 2 + 2 + 1 + 1 + 2 + id_len + 1 + 1; }

enum Codec : uint8_t {
  CODEC_AUTO = 0x00,  // GH3000, or codec 8 (8E) for a packet with a record that needs it
  CODEC_GH3000 = 0x07,
  CODEC_8 = 0x08,  // 8E for a packet with a record that needs it
  CODEC_8E = 0x8E,
};

// Codec 8 IO elements, by the ids of Teltonika's FMB trackers.
static constexpr uint16_t FMB_SIGNAL = 21;       // 1 byte: GSM signal, 0 to 5 bars (Traccar: rssi)
static constexpr uint16_t FMB_POWER = 66;        // 2 bytes: external voltage, mV (Traccar: power)
static constexpr uint16_t FMB_TEMPERATURE = 72;  // 4 bytes: temperature 1, 0.1 deg C (Traccar, FMB model: temp1)
static constexpr uint16_t FMB_TRIP = 199;        // 4 bytes: trip odometer, m (Traccar: tripOdometer)
static constexpr uint16_t FMB_SLEEP = 200;       // 1 byte: sleep mode, 2 deep sleep (Traccar, FMB model: sleepMode)
static constexpr uint16_t FMB_MOVEMENT = 240;    // 1 byte: 0 or 1 (Traccar: motion)
static constexpr uint16_t FMB_CRASH = 247;       // 1 byte: crash detected (Traccar, FMB model: an accident alarm)
// The vehicle's values (OBD), as FMB trackers send them (Traccar names them for an FMB model):
static constexpr uint16_t FMB_FAULT_COUNT = 30;     // 1 byte: stored fault codes (Traccar: faultCount)
static constexpr uint16_t FMB_HYBRID_BATTERY = 57;  // 1 byte: %, (Traccar: hybridBatteryLevel)
static constexpr uint16_t FMB_OBD_ODOMETER = 87;    // 4 bytes: m (Traccar: obdOdometer)
static constexpr uint16_t FMB_FUEL_LEVEL = 89;      // 1 byte: % (Traccar: fuel level)

/// The last position a packet carried: a record without one repeats it with no
/// satellites (invalid), as Teltonika's trackers do without a fix.
struct LastPosition {
  bool known{false};
  float latitude{0};
  float longitude{0};
  int16_t altitude_m{0};
};

struct Io {
  uint16_t id;
  uint8_t size;  // 1, 2, 4 or 8 bytes
  uint32_t value;
};

/// Signal in dBm as the 0 to 5 bars FMB trackers report.
inline uint8_t signal_bars(int8_t dbm) {
  if (dbm >= 0)
    return 0;  // unknown
  static constexpr int8_t STEPS[] = {-113, -103, -93, -83, -73};
  uint8_t bars = 0;
  for (int8_t step : STEPS) {
    if (dbm >= step)
      bars++;
  }
  return bars;
}

/// A record's codec 8 IO elements, by size (1, 2, 4 bytes) in that order; returns how many.
inline size_t codec8_ios(const Record &r, Io *out) {
  size_t n = 0;
  if (r.motion >= 0)
    out[n++] = {FMB_MOVEMENT, 1, static_cast<uint32_t>(r.motion ? 1 : 0)};
  if (r.signal_dbm < 0)
    out[n++] = {FMB_SIGNAL, 1, signal_bars(r.signal_dbm)};
  if (r.impact_dg > 0)
    out[n++] = {FMB_CRASH, 1, 1};
  if (r.next_report_min > 0)
    out[n++] = {FMB_SLEEP, 1, 2};
  if (r.battery_mv > 0)
    out[n++] = {FMB_POWER, 2, r.battery_mv};
  if (r.has_temperature)
    out[n++] = {FMB_TEMPERATURE, 4, static_cast<uint32_t>(static_cast<int32_t>(r.temperature_c) * 10)};
  if (r.has_trip_totals)
    out[n++] = {FMB_TRIP, 4, r.trip_distance_m};
  if (r.fault_count != VEHICLE_NONE)
    out[n++] = {FMB_FAULT_COUNT, 1, r.fault_count};
  if (r.ev_battery_pct != VEHICLE_NONE)
    out[n++] = {FMB_HYBRID_BATTERY, 1, r.ev_battery_pct};
  if (r.fuel_pct != VEHICLE_NONE)
    out[n++] = {FMB_FUEL_LEVEL, 1, r.fuel_pct};
  if (r.odometer_m != 0)
    out[n++] = {FMB_OBD_ODOMETER, 4, r.odometer_m};
  return n;
}
static constexpr size_t CODEC8_MAX_IOS = 11;

/// Whether a record goes in codec 8 even in CODEC_AUTO: the vehicle's values,
/// which servers name only by codec 8's ids (GH3000 has no ids for them; one
/// record a trip, so the larger record costs little).
inline bool needs_codec8(const Record &r) { return has_vehicle(r); }

/// Whether a record needs codec 8E (an IO id above 255).
inline bool needs_codec8e(const Record &r) {
  Io ios[CODEC8_MAX_IOS];
  size_t n = codec8_ios(r, ios);
  for (size_t i = 0; i < n; i++) {
    if (ios[i].id > 255)
      return true;
  }
  return false;
}

/// Bytes a record takes in a codec 8 (or 8E) packet.
inline size_t codec8_record_size(const Record &r, bool extended) {
  Io ios[CODEC8_MAX_IOS];
  size_t n = codec8_ios(r, ios);
  size_t w = extended ? 2 : 1;               // event id, counts and ids
  size_t size = 8 + 1 + 15 + w + w + 4 * w;  // time, priority, GPS, event, total, N1 N2 N4 N8 counts
  if (extended)
    size += 2;  // NX count
  for (size_t i = 0; i < n; i++)
    size += w + ios[i].size;
  return size;
}

// Size of a packet carrying records[0..count): header, records, trailing count.
inline size_t packet_size(size_t id_len, const Record *records, size_t count, Codec codec = CODEC_GH3000,
                          bool last_known = false) {
  size_t n = header_size(id_len) + 1;
  for (size_t i = 0; i < count; i++) {
    if (codec == CODEC_GH3000) {
      n += record_size(records[i], last_known);
      last_known |= records[i].has_location;
    } else {
      n += codec8_record_size(records[i], codec == CODEC_8E);
    }
  }
  return n;
}

/// The codec a packet of records[0..count) goes in when codec is asked for:
/// auto is GH3000 unless a record needs codec 8, and codec 8 becomes 8E when
/// a record needs it.
inline Codec packet_codec(Codec codec, const Record *records, size_t count) {
  if (codec == CODEC_AUTO) {
    codec = CODEC_GH3000;
    for (size_t i = 0; i < count; i++) {
      if (needs_codec8(records[i]))
        codec = CODEC_8;
    }
  }
  if (codec != CODEC_8)
    return codec;
  for (size_t i = 0; i < count; i++) {
    if (needs_codec8e(records[i]))
      return CODEC_8E;
  }
  return CODEC_8;
}

namespace detail {
inline void put8(uint8_t *&p, uint8_t v) { *p++ = v; }
inline void put16(uint8_t *&p, uint16_t v) {
  *p++ = v >> 8;
  *p++ = v & 0xff;
}
inline void put32(uint8_t *&p, uint32_t v) {
  *p++ = v >> 24;
  *p++ = (v >> 16) & 0xff;
  *p++ = (v >> 8) & 0xff;
  *p++ = v & 0xff;
}
inline void put_float(uint8_t *&p, float f) {
  uint32_t v;
  std::memcpy(&v, &f, sizeof(v));
  put32(p, v);
}
}  // namespace detail

namespace detail {
inline void put_ext(uint8_t *&p, uint16_t v, bool extended) {
  if (extended) {
    put16(p, v);
  } else {
    put8(p, static_cast<uint8_t>(v));
  }
}

inline void put_codec8_record(uint8_t *&p, const Record &r, bool extended, LastPosition &last) {
  uint64_t ms = static_cast<uint64_t>(r.time) * 1000;
  put32(p, static_cast<uint32_t>(ms >> 32));
  put32(p, static_cast<uint32_t>(ms));
  put8(p, r.impact_dg > 0 ? 2 : 0);  // priority: panic for an impact, otherwise low
  if (r.has_location) {
    int16_t altitude = r.has_altitude ? r.altitude_m : (last.known ? last.altitude_m : 0);
    last = {true, r.latitude, r.longitude, altitude};
    put32(p, static_cast<uint32_t>(static_cast<int32_t>(std::lround(static_cast<double>(r.longitude) * 1e7))));
    put32(p, static_cast<uint32_t>(static_cast<int32_t>(std::lround(static_cast<double>(r.latitude) * 1e7))));
    put16(p, static_cast<uint16_t>(altitude));
    float course = std::isnan(r.course_deg) ? 0.0f : std::fmod(std::fmod(r.course_deg, 360.0f) + 360.0f, 360.0f);
    put16(p, static_cast<uint16_t>(course));
    put8(p, r.satellites);
    float speed = std::isnan(r.speed_kmh) || r.speed_kmh < 0 ? 0 : std::min(r.speed_kmh, 65535.0f);
    put16(p, static_cast<uint16_t>(std::lround(speed)));
  } else {
    // No position: the last one sent, with no satellites, which servers read
    // as invalid (Teltonika's trackers do the same without a fix). None sent
    // since the start: 0, 0, also invalid.
    put32(p, static_cast<uint32_t>(static_cast<int32_t>(std::lround(static_cast<double>(last.longitude) * 1e7))));
    put32(p, static_cast<uint32_t>(static_cast<int32_t>(std::lround(static_cast<double>(last.latitude) * 1e7))));
    put16(p, static_cast<uint16_t>(last.altitude_m));
    put16(p, 0);
    put8(p, 0);
    put16(p, 0);
  }
  Io ios[CODEC8_MAX_IOS];
  size_t n = codec8_ios(r, ios);
  put_ext(p, r.impact_dg > 0 ? FMB_CRASH : 0, extended);  // the IO that caused the record
  put_ext(p, static_cast<uint16_t>(n), extended);
  for (uint8_t size : {1, 2, 4, 8}) {
    uint16_t count = 0;
    for (size_t i = 0; i < n; i++)
      count += ios[i].size == size;
    put_ext(p, count, extended);
    for (size_t i = 0; i < n; i++) {
      if (ios[i].size != size)
        continue;
      put_ext(p, ios[i].id, extended);
      if (size == 1) {
        put8(p, static_cast<uint8_t>(ios[i].value));
      } else if (size == 2) {
        put16(p, static_cast<uint16_t>(ios[i].value));
      } else if (size == 4) {
        put32(p, ios[i].value);
      } else {
        put32(p, 0);
        put32(p, ios[i].value);
      }
    }
  }
  if (extended)
    put16(p, 0);  // no values of other lengths
}
}  // namespace detail

// Encode one UDP packet into out (size cap bytes), in codec (codec 8 becomes
// 8E when a record needs it; last, when given, is the last position sent, and
// is updated). Returns its length, or 0 if it doesn't fit or count is 0 or
// over 255.
inline size_t encode_packet(uint8_t *out, size_t cap, uint16_t packet_id, uint8_t location_packet_id,
                            const char *device_id, const Record *records, size_t count, Codec codec = CODEC_GH3000,
                            LastPosition *last = nullptr) {
  using namespace detail;
  size_t id_len = std::strlen(device_id);
  if (count == 0 || count > 255 || id_len == 0 || id_len > 64)
    return 0;
  codec = packet_codec(codec, records, count);
  size_t total = packet_size(id_len, records, count, codec, last != nullptr && last->known);
  if (total > cap)
    return 0;
  uint8_t *p = out;
  put16(p, total - 2);  // length of what follows
  put16(p, packet_id);
  put8(p, 0x01);  // packet type: data, acknowledgement wanted
  put8(p, location_packet_id);
  put16(p, id_len);
  std::memcpy(p, device_id, id_len);  // NOLINT(bugprone-not-null-terminated-result): length-prefixed
  p += id_len;
  put8(p, codec);
  put8(p, count);
  if (codec != CODEC_GH3000) {
    LastPosition position = last != nullptr ? *last : LastPosition{};
    for (size_t i = 0; i < count; i++)
      put_codec8_record(p, records[i], codec == CODEC_8E, position);
    put8(p, count);
    if (last != nullptr)
      *last = position;
    return p - out;
  }
  // A record without a position repeats the last one with no satellites, as
  // in codec 8: Traccar dates a record by its position, so one without would
  // take the last position's time (a parked record then confirms no stop).
  LastPosition position = last != nullptr ? *last : LastPosition{};
  for (size_t i = 0; i < count; i++) {
    const Record &r = records[i];
    uint32_t t = r.time > GH3000_EPOCH ? r.time - GH3000_EPOCH : 0;
    put32(p, t & 0x3fffffff);
    uint8_t ids[4], values[4];
    size_t bytes = io_bytes(r, ids, values);
    bool repeat = !r.has_location && position.known;
    uint8_t global = r.has_location || repeat ? 0x01 : 0x00;
    if (bytes > 0)
      global |= 0x02;
    if (r.battery_mv > 0)
      global |= 0x04;
    if (r.has_trip_totals)
      global |= 0x08;
    put8(p, global);
    if (r.has_location) {
      put8(p, r.has_altitude ? 0x1F : 0x1D);  // latitude/longitude, (altitude,) course, speed, satellites
      put_float(p, r.latitude);
      put_float(p, r.longitude);
      if (r.has_altitude)  // Traccar reads it unsigned: below sea level reads as 0
        put16(p, static_cast<uint16_t>(r.altitude_m < 0 ? 0 : r.altitude_m));
      float course = r.course_deg;
      while (course < 0)
        course += 360;
      while (course >= 360)
        course -= 360;
      put8(p, static_cast<uint8_t>(course * 256.0f / 360.0f));
      float speed = r.speed_kmh < 0 ? 0 : (r.speed_kmh > 255 ? 255 : r.speed_kmh);
      put8(p, static_cast<uint8_t>(std::lround(speed)));
      put8(p, r.satellites);
      position = {true, r.latitude, r.longitude, r.has_altitude ? r.altitude_m : position.altitude_m};
    } else if (repeat) {
      put8(p, 0x1D);  // latitude/longitude, course, speed, satellites
      put_float(p, position.latitude);
      put_float(p, position.longitude);
      put8(p, 0);
      put8(p, 0);
      put8(p, 0);  // no satellites: invalid
    }
    if (bytes > 0) {
      put8(p, static_cast<uint8_t>(bytes));
      for (size_t j = 0; j < bytes; j++) {
        put8(p, ids[j]);
        put8(p, values[j]);
      }
    }
    if (r.battery_mv > 0) {
      put8(p, 1);
      put8(p, IO_BATTERY);
      put16(p, r.battery_mv);
    }
    if (r.has_trip_totals) {
      put8(p, 1);
      put8(p, IO_TRIP);
      put32(p, r.trip_distance_m);
    }
  }
  put8(p, count);
  if (last != nullptr)
    *last = position;
  return p - out;
}

// Traccar's answer to a packet: 00 05 00 00 01 <location packet id> <records accepted>.
// Returns the number of records accepted, or -1 if this isn't an answer to location_packet_id.
inline int parse_ack(const uint8_t *buf, size_t len, uint8_t location_packet_id) {
  if (len < 7)
    return -1;
  if (buf[0] != 0x00 || buf[1] != 0x05 || buf[4] != 0x01)
    return -1;
  if (buf[5] != location_packet_id)
    return -1;
  return buf[6];
}

/// The packets sent since the last acknowledgement. Each starts with the
/// records at the front of the queue, so an answer to any of them, however
/// late, says those records arrived: with spotty coverage an answer often
/// comes after the packet has gone again, and counting it saves sending the
/// records a third time.
class AckWindow {
 public:
  static constexpr size_t SIZE = 4;  // the oldest is forgotten beyond this

  void sent(uint8_t location_packet_id, uint8_t count) {
    if (this->n_ == SIZE) {
      for (size_t i = 1; i < SIZE; i++)
        this->packets_[i - 1] = this->packets_[i];
      this->n_--;
    }
    this->packets_[this->n_++] = {location_packet_id, count};
  }
  bool empty() const { return this->n_ == 0; }
  void clear() { this->n_ = 0; }

  /// The records an answer accepted from the front of the queue, or -1 if it
  /// answers none of these packets. The others' counts drop by as many, as
  /// their first records are no longer queued; a packet left with none goes.
  int accept(const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < this->n_; i++) {
      int acked = parse_ack(buf, len, this->packets_[i].id);
      if (acked < 0)
        continue;
      uint8_t taken = std::min<uint8_t>(static_cast<uint8_t>(acked), this->packets_[i].count);
      size_t kept = 0;
      for (size_t j = 0; j < this->n_; j++) {
        if (j != i && this->packets_[j].count > taken)
          this->packets_[kept++] = {this->packets_[j].id, static_cast<uint8_t>(this->packets_[j].count - taken)};
      }
      this->n_ = kept;
      return taken;
    }
    return -1;
  }

 protected:
  struct Packet {
    uint8_t id;
    uint8_t count;
  };
  Packet packets_[SIZE]{};  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  size_t n_{0};
};

}  // namespace trackcodec
