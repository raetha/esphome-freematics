#pragma once
// The compact batch the Home Assistant integration (raetha/ha-compact-gps-tracker)
// takes through a webhook: each record carries only what changed since the
// one before (time in seconds, position in millionths of a degree, altitude in
// metres), so a record while driving is about 11 bytes against GH3000's 19.
//
//   batch:  version (1), sequence (uint16 LE), base time (uint32 LE, Unix s), records...
//   record: flags, then varint seconds since the previous record (the first:
//           since the base time), then
//           with POSITION: zigzag varint latitude and longitude change (1e-6 deg;
//             the first: from 0), speed (km/h), course / 2, satellites, HDOP x 10
//             (each a byte), and with ALTITUDE a zigzag varint altitude change (m)
//           with BATTERY: battery voltage (0.1 V, a byte)
//           with EXTRAS: a count, then that many extras, each a tag byte and
//             its value: the tag's low 6 bits say what it is, its top 2 bits
//             the value's size (0: 1 byte, 1: 2 bytes LE, 2: 4 bytes LE, 3: a
//             length byte, then that many bytes), so a reader skips the ones it
//             doesn't know. Extras so far: 1 temperature (int8, deg C),
//             2 cellular signal (int8, dBm), 3 a crash's peak acceleration
//             (uint8, 0.1 g), 19 its change of speed (uint8, km/h), 20 a
//             rollover (uint8, 1),
//             4 next report within (uint16, minutes: the dongle goes to sleep),
//             5 model and 6 firmware version (text: on the first record of a
//             batch until one with them has been acknowledged, once per boot),
//             7 the trip's distance (uint32, metres) and 8 its top speed
//             (uint8, km/h), on a trip's stop, counted from every GPS fix;
//             9 the device's MAC address (6 bytes, in a text-sized extra), with
//             the model and firmware version, so Home Assistant can link the
//             integration's device with the ESPHome device; the vehicle's
//             values on a trip's stop: 10 fuel level and 11 hybrid or EV
//             battery (uint8, %), 12 odometer (uint32, metres), 13 check
//             engine light (uint8, 0 or 1), 14 stored fault codes (uint8, a
//             count) and 16 the codes themselves (text, space-separated, with
//             a count above 0), 17 the pending and 22 the permanent ones (text,
//             empty for none), 24 outside temperature (int8, deg C); 15 the VIN
//             (text, with the model and firmware version, again whenever it
//             changes), 18 the running firmware image's ID (text, with them),
//             21 cellular data since power-on (uint32, bytes: a batch's first
//             record)
//   flags:  bits 0-1 the kind (fix, trip start, trip stop, heartbeat),
//           0x04 POSITION, 0x08 ALTITUDE, 0x10 BATTERY, 0x20 EXTRAS; the rest 0
//
// On the wire the batch is base64 text: Home Assistant Link relays a webhook's
// body as a UTF-8 string, which binary doesn't survive (a third more bytes,
// small beside the HTTPS overhead of each post).
//
// The integration answers a batch it took with 202 (200 before its 0.3.0, which
// Home Assistant also says for a webhook it doesn't know: TakenCheck) and a body that's empty
// unless requests wait for the device, a letter each (the integration's
// const.py, REQUEST_*): A stay awake a while, L upload the log (sent with
// every answer until Home Assistant has it), U and W install the firmware
// update waiting there, over any network or Wi-Fi only, C clear the log, R
// restart.
// Other letters are skipped.
//
// The log goes to the same webhook, in chunks, over Wi-Fi only:
//   chunk:  kind (2), file (0 the current one, 1 the one before), offset
//           (uint32 LE), the file's size (uint32 LE, when the upload began),
//           then the bytes from offset (none for a file of size 0)
// the previous file first, then the current one, each from offset 0; Home
// Assistant answers 200 with the requests waiting (L until the last chunk of
// the current file), or 409 when a chunk isn't the one it expects. An upload
// begins with the previous file at offset 0: if Home Assistant has that
// upload under way (the device slept or restarted in it), its 409 says where
// to go on, "@<file>,<offset>"; otherwise it begins again. 0x80 in the file
// byte (fresh) begins again in any case (the device's part of a file moved);
// a 409 without a place: begin again, fresh.
//
// The sequence number goes up with each post, from a random start at each
// boot. Records arrive in time order, so the integration drops records no newer
// than the last it took: a batch sent again because its answer was lost. No
// ESPHome dependencies: tests/cpp builds this on the host.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

#include "../tracker_uplink/record.h"

namespace trackcodec {

static constexpr uint8_t COMPACT_VERSION = 1;
static constexpr size_t COMPACT_HEADER_SIZE = 7;
static constexpr uint8_t COMPACT_POSITION = 0x04;
static constexpr uint8_t COMPACT_ALTITUDE = 0x08;
static constexpr uint8_t COMPACT_BATTERY = 0x10;
static constexpr uint8_t COMPACT_EXTRAS = 0x20;
// Extra tags: the id, with the value's size in the top two bits.
static constexpr uint8_t EXTRA_TEMPERATURE = 0x01;      // 1 byte
static constexpr uint8_t EXTRA_SIGNAL = 0x02;           // 1 byte
static constexpr uint8_t EXTRA_IMPACT = 0x03;           // 1 byte
static constexpr uint8_t EXTRA_NEXT_REPORT = 0x44;      // 2 bytes (id 4)
static constexpr uint8_t EXTRA_MODEL = 0xC5;            // text (id 5)
static constexpr uint8_t EXTRA_FIRMWARE = 0xC6;         // text (id 6)
static constexpr uint8_t EXTRA_MAC = 0xC9;              // 6 bytes in a text-sized extra (id 9)
static constexpr uint8_t EXTRA_TRIP_DISTANCE = 0x87;    // 4 bytes (id 7)
static constexpr uint8_t EXTRA_TRIP_MAX_SPEED = 0x08;   // 1 byte
static constexpr uint8_t EXTRA_FUEL_LEVEL = 0x0A;       // 1 byte (id 10)
static constexpr uint8_t EXTRA_EV_BATTERY = 0x0B;       // 1 byte (id 11)
static constexpr uint8_t EXTRA_ODOMETER = 0x8C;         // 4 bytes (id 12)
static constexpr uint8_t EXTRA_CHECK_ENGINE = 0x0D;     // 1 byte (id 13)
static constexpr uint8_t EXTRA_FAULT_COUNT = 0x0E;      // 1 byte (id 14)
static constexpr uint8_t EXTRA_VIN = 0xCF;              // text (id 15)
static constexpr uint8_t EXTRA_FAULT_CODES = 0xD0;      // text (id 16)
static constexpr uint8_t EXTRA_PENDING_CODES = 0xD1;    // text (id 17); empty: none pending
static constexpr uint8_t EXTRA_PERMANENT_CODES = 0xD6;  // text (id 22); empty: none permanent
static constexpr uint8_t EXTRA_IMAGE = 0xD2;            // text (id 18): the running image's ID
static constexpr uint8_t EXTRA_CRASH_SPEED = 0x13;      // 1 byte (id 19)
static constexpr uint8_t EXTRA_ROLLOVER = 0x14;         // 1 byte (id 20)
static constexpr uint8_t EXTRA_OUTSIDE = 0x18;          // 1 byte (id 24; 23 is set aside for a maker's own fault codes)
static constexpr uint8_t EXTRA_CELLULAR_DATA = 0x95;    // 4 bytes (id 21): cellular bytes since power-on, once a batch
static constexpr size_t EXTRA_TEXT_MAX = 32;            // longer text is cut
static constexpr size_t EXTRA_CODES_MAX = 48;           // of fault codes: 8 of them, as many as are read

// Record kinds (Record::kind holds the tracker's Decision; these are the wire values).
enum CompactKind : uint8_t { COMPACT_FIX = 0, COMPACT_START = 1, COMPACT_STOP = 2, COMPACT_HEARTBEAT = 3 };

namespace detail {
inline size_t put_varint(uint8_t *p, uint32_t v) {
  size_t n = 0;
  while (v >= 0x80) {
    p[n++] = static_cast<uint8_t>(v | 0x80);
    v >>= 7;
  }
  p[n++] = static_cast<uint8_t>(v);
  return n;
}
inline uint32_t zigzag(int32_t v) { return (static_cast<uint32_t>(v) << 1) ^ static_cast<uint32_t>(v >> 31); }
inline int32_t micro_degrees(float deg) { return static_cast<int32_t>(std::lround(static_cast<double>(deg) * 1e6)); }
inline uint8_t clamp_byte(float v) {
  if (std::isnan(v))
    return 0;
  return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
}
}  // namespace detail

/// The base64 length of n bytes.
inline constexpr size_t base64_size(size_t n) { return (n + 2) / 3 * 4; }

/// Bytes [pos, pos + n) of a body made of head[0..head_len) followed by what
/// fill(pos_in_fill, out, len) gives (exactly len bytes, or false), into out:
/// a body sent in pieces, so it never needs to be in memory whole. Pieces of a
/// multiple of 3 bytes encode to base64 that joins up exactly.
template<typename Fill>
inline bool gather_body(const uint8_t *head, size_t head_len, size_t pos, size_t n, uint8_t *out, Fill &&fill) {
  size_t k = 0;
  if (pos < head_len) {
    k = std::min(n, head_len - pos);
    std::memcpy(out, head + pos, k);
  }
  return k == n || fill(pos + k - head_len, out + k, n - k);
}

/// Base64 (RFC 4648, with padding) of in[0..n) into out, which must hold
/// base64_size(n) characters; returns that size.
inline size_t base64_encode(const uint8_t *in, size_t n, char *out) {
  static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t o = 0;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = static_cast<uint32_t>(in[i]) << 16;
    if (i + 1 < n)
      v |= static_cast<uint32_t>(in[i + 1]) << 8;
    if (i + 2 < n)
      v |= in[i + 2];
    out[o++] = ALPHABET[(v >> 18) & 0x3F];
    out[o++] = ALPHABET[(v >> 12) & 0x3F];
    out[o++] = i + 1 < n ? ALPHABET[(v >> 6) & 0x3F] : '=';
    out[o++] = i + 2 < n ? ALPHABET[v & 0x3F] : '=';
  }
  return o;
}

class CompactEncoder {
 public:
  /// Start a batch in out[0..capacity). Returns false when not even the header fits.
  bool begin(uint8_t *out, size_t capacity, uint16_t sequence, uint32_t base_time) {
    if (capacity < COMPACT_HEADER_SIZE)
      return false;
    this->out_ = out;
    this->end_ = out + capacity;
    out[0] = COMPACT_VERSION;
    out[1] = static_cast<uint8_t>(sequence);
    out[2] = static_cast<uint8_t>(sequence >> 8);
    for (int i = 0; i < 4; i++)
      out[3 + i] = static_cast<uint8_t>(base_time >> (8 * i));
    this->p_ = out + COMPACT_HEADER_SIZE;
    this->time_ = base_time;
    this->lat_ = this->lon_ = 0;
    this->alt_ = 0;
    return true;
  }

  /// Carry the device's model and firmware version (either may be empty), MAC
  /// address (6 bytes, or nullptr) and the vehicle's VIN (empty or nullptr:
  /// none) on the next record added.
  void set_identity(const char *model, const char *firmware, const uint8_t *mac = nullptr, const char *vin = nullptr) {
    this->model_ = model;
    this->firmware_ = firmware;
    this->mac_ = mac;
    this->vin_ = vin;
  }
  /// The vehicle's stored fault codes (space-separated), for the trip stops
  /// added that count some.
  void set_fault_codes(const char *codes) { this->fault_codes_ = codes; }
  /// The vehicle's pending fault codes (space-separated; empty: none; nullptr:
  /// not read), for the trip stops added.
  void set_pending_codes(const char *codes) { this->pending_codes_ = codes; }
  /// The vehicle's permanent fault codes (service 0A; as the pending ones), for the trip stops added.
  void set_permanent_codes(const char *codes) { this->permanent_codes_ = codes; }
  /// The running firmware image's ID (hex, the start of its ELF SHA-256), sent
  /// with the identity: Home Assistant matches it to an image it offers.
  void set_image(const char *image) { this->image_ = image; }
  /// The device's cellular data so far (bytes since power-on), on the batch's first record.
  void set_cellular_data(uint32_t bytes) {
    this->cellular_data_ = bytes;
    this->has_cellular_data_ = true;
  }
  /// Whether a record added so far carried them.
  bool identity_added() const { return this->identity_added_; }

  /// Add a record of the given kind. Returns false, writing nothing, when it doesn't fit.
  bool add(const Record &r, CompactKind kind) {
    // Every text extra at its longest
    uint8_t tmp[96 + 3 * (2 + EXTRA_CODES_MAX) + 4 * (2 + EXTRA_TEXT_MAX)];
    size_t n = 1;
    uint8_t flags = kind & 0x03;
    // Records are in time order; a clock that stepped back counts as no time.
    n += detail::put_varint(tmp + n, r.time > this->time_ ? r.time - this->time_ : 0);
    int32_t lat = 0, lon = 0;
    if (r.has_location) {
      flags |= COMPACT_POSITION;
      lat = detail::micro_degrees(r.latitude);
      lon = detail::micro_degrees(r.longitude);
      n += detail::put_varint(tmp + n, detail::zigzag(lat - this->lat_));
      n += detail::put_varint(tmp + n, detail::zigzag(lon - this->lon_));
      tmp[n++] = detail::clamp_byte(r.speed_kmh);
      float course = std::isnan(r.course_deg) ? 0.0f : std::fmod(std::fmod(r.course_deg, 360.0f) + 360.0f, 360.0f);
      tmp[n++] = static_cast<uint8_t>(static_cast<int>(course) / 2);
      tmp[n++] = r.satellites;
      tmp[n++] = r.hdop;
      if (r.has_altitude) {
        flags |= COMPACT_ALTITUDE;
        n += detail::put_varint(tmp + n, detail::zigzag(r.altitude_m - this->alt_));
      }
    }
    if (r.battery_mv > 0) {
      flags |= COMPACT_BATTERY;
      tmp[n++] = static_cast<uint8_t>(std::min<uint32_t>(255, (r.battery_mv + 50) / 100));
    }
    size_t count_at = n;
    uint8_t extras = 0;
    n++;  // the count, filled in below
    if (r.has_temperature) {
      tmp[n++] = EXTRA_TEMPERATURE;
      tmp[n++] = static_cast<uint8_t>(r.temperature_c);
      extras++;
    }
    if (r.signal_dbm < 0) {
      tmp[n++] = EXTRA_SIGNAL;
      tmp[n++] = static_cast<uint8_t>(r.signal_dbm);
      extras++;
    }
    if (r.impact_dg > 0) {
      tmp[n++] = EXTRA_IMPACT;
      tmp[n++] = r.impact_dg;
      extras++;
    }
    if (r.crash_kmh > 0) {
      tmp[n++] = EXTRA_CRASH_SPEED;
      tmp[n++] = r.crash_kmh;
      extras++;
    }
    if (r.rollover) {
      tmp[n++] = EXTRA_ROLLOVER;
      tmp[n++] = 1;
      extras++;
    }
    if (r.next_report_min > 0) {
      tmp[n++] = EXTRA_NEXT_REPORT;
      tmp[n++] = static_cast<uint8_t>(r.next_report_min);
      tmp[n++] = static_cast<uint8_t>(r.next_report_min >> 8);
      extras++;
    }
    if (r.has_trip_totals) {
      tmp[n++] = EXTRA_TRIP_DISTANCE;
      for (int i = 0; i < 4; i++)
        tmp[n++] = static_cast<uint8_t>(r.trip_distance_m >> (8 * i));
      tmp[n++] = EXTRA_TRIP_MAX_SPEED;
      tmp[n++] = r.trip_max_kmh;
      extras += 2;
    }
    for (auto [tag, value] : {std::pair{EXTRA_FUEL_LEVEL, r.fuel_pct}, std::pair{EXTRA_EV_BATTERY, r.ev_battery_pct},
                              std::pair{EXTRA_FAULT_COUNT, r.fault_count}}) {
      if (value == VEHICLE_NONE)
        continue;
      tmp[n++] = tag;
      tmp[n++] = value;
      extras++;
    }
    if (r.check_engine >= 0) {
      tmp[n++] = EXTRA_CHECK_ENGINE;
      tmp[n++] = r.check_engine ? 1 : 0;
      extras++;
    }
    if (r.outside_c != OUTSIDE_NONE) {
      tmp[n++] = EXTRA_OUTSIDE;
      tmp[n++] = static_cast<uint8_t>(r.outside_c);
      extras++;
    }
    if (r.odometer_m != 0) {
      tmp[n++] = EXTRA_ODOMETER;
      for (int i = 0; i < 4; i++)
        tmp[n++] = static_cast<uint8_t>(r.odometer_m >> (8 * i));
      extras++;
    }
    auto add_text = [&](uint8_t tag, const char *text, bool empty_too = false, size_t max = EXTRA_TEXT_MAX) {
      if (text == nullptr || (text[0] == '\0' && !empty_too))
        return false;
      size_t len = std::min(std::strlen(text), max);
      tmp[n++] = tag;
      tmp[n++] = static_cast<uint8_t>(len);
      std::copy_n(reinterpret_cast<const uint8_t *>(text), len, tmp + n);  // no terminator: the length goes first
      n += len;
      extras++;
      return true;
    };
    if (kind == COMPACT_STOP) {
      if (r.fault_count != VEHICLE_NONE && r.fault_count > 0)
        add_text(EXTRA_FAULT_CODES, this->fault_codes_, false, EXTRA_CODES_MAX);
      // Empty says there are none any more
      add_text(EXTRA_PENDING_CODES, this->pending_codes_, true, EXTRA_CODES_MAX);
      add_text(EXTRA_PERMANENT_CODES, this->permanent_codes_, true, EXTRA_CODES_MAX);
    }
    bool identity = false;
    for (auto [tag, text] : {std::pair{EXTRA_MODEL, this->model_}, std::pair{EXTRA_FIRMWARE, this->firmware_},
                             std::pair{EXTRA_VIN, this->vin_}, std::pair{EXTRA_IMAGE, this->image_}}) {
      identity |= add_text(tag, text);
    }
    if (this->has_cellular_data_) {
      tmp[n++] = EXTRA_CELLULAR_DATA;
      for (int i = 0; i < 4; i++)
        tmp[n++] = static_cast<uint8_t>(this->cellular_data_ >> (8 * i));
      extras++;
    }
    if (this->mac_ != nullptr) {
      tmp[n++] = EXTRA_MAC;
      tmp[n++] = 6;
      std::memcpy(tmp + n, this->mac_, 6);
      n += 6;
      extras++;
      identity = true;
    }
    if (extras > 0) {
      flags |= COMPACT_EXTRAS;
      tmp[count_at] = extras;
    } else {
      n--;  // no extras: no count
    }
    tmp[0] = flags;
    if (static_cast<size_t>(this->end_ - this->p_) < n)
      return false;
    std::memcpy(this->p_, tmp, n);
    this->p_ += n;
    this->has_cellular_data_ = false;
    if (identity) {
      this->model_ = this->firmware_ = this->vin_ = this->image_ = nullptr;
      this->mac_ = nullptr;
      this->identity_added_ = true;
    }
    if (r.time > this->time_)
      this->time_ = r.time;
    if (r.has_location) {
      this->lat_ = lat;
      this->lon_ = lon;
      if (r.has_altitude)
        this->alt_ = r.altitude_m;
    }
    return true;
  }

  size_t size() const { return static_cast<size_t>(this->p_ - this->out_); }

 protected:
  uint8_t *out_{nullptr};
  uint8_t *end_{nullptr};
  uint8_t *p_{nullptr};
  uint32_t time_{0};
  int32_t lat_{0};
  int32_t lon_{0};
  int32_t alt_{0};
  const char *model_{nullptr};
  const char *firmware_{nullptr};
  const uint8_t *mac_{nullptr};
  const char *vin_{nullptr};
  const char *image_{nullptr};
  const char *fault_codes_{nullptr};
  const char *pending_codes_{nullptr};
  const char *permanent_codes_{nullptr};
  bool identity_added_{false};
  bool has_cellular_data_{false};
  uint32_t cellular_data_{0};
};

/// Whether the integration took a batch, from the answer's HTTP status. It says
/// 202; a 200 is also Home Assistant's own answer for a webhook it doesn't know,
/// such as this one while it starts, before the integration has loaded. Versions
/// before 0.3.0 said 200 themselves, so a 200 counts until the first 202. Each
/// way there (Home Assistant Link or the configured URL, and the local address)
/// has its own first 202: should something on one way change the status, the
/// other's 202s don't make every batch on that one look refused.
class TakenCheck {
 public:
  static constexpr int TAKEN = 202;
  bool taken(int status, bool local) {
    uint8_t way = local ? LOCAL : REMOTE;
    if (status == TAKEN)
      this->seen_ |= way;
    return status == TAKEN || (status >= 200 && status < 300 && !(this->seen_ & way));
  }
  /// The ways a 202 has come, to keep through restarts.
  uint8_t seen() const { return this->seen_; }
  void restore(uint8_t seen) { this->seen_ = seen; }

 protected:
  static constexpr uint8_t REMOTE = 1 << 0;
  static constexpr uint8_t LOCAL = 1 << 1;
  uint8_t seen_{0};
};

/// Requests in Home Assistant's answer to a batch (bits).
inline constexpr uint8_t COMPACT_REQUEST_KEEP_AWAKE = 1 << 0;
inline constexpr uint8_t COMPACT_REQUEST_UPLOAD_LOG = 1 << 1;
/// Install the uploaded firmware image, over any network or over Wi-Fi only
/// (the device asks for its link when it can download: compact_update_offer).
inline constexpr uint8_t COMPACT_REQUEST_UPDATE = 1 << 2;
inline constexpr uint8_t COMPACT_REQUEST_UPDATE_WIFI = 1 << 3;
/// Clear the log on the card; restart.
inline constexpr uint8_t COMPACT_REQUEST_CLEAR_LOG = 1 << 4;
inline constexpr uint8_t COMPACT_REQUEST_RESTART = 1 << 5;

/// The requests in an answer's body (nul-terminated): letters up to the end
/// of its first line.
inline uint8_t compact_requests(const char *answer) {
  uint8_t requests = 0;
  for (const char *c = answer; *c != '\0' && *c != '\n'; c++) {
    switch (*c) {
      case 'A':
        requests |= COMPACT_REQUEST_KEEP_AWAKE;
        break;
      case 'L':
        requests |= COMPACT_REQUEST_UPLOAD_LOG;
        break;
      case 'U':
        requests |= COMPACT_REQUEST_UPDATE;
        break;
      case 'W':
        requests |= COMPACT_REQUEST_UPDATE_WIFI;
        break;
      case 'C':
        requests |= COMPACT_REQUEST_CLEAR_LOG;
        break;
      case 'R':
        requests |= COMPACT_REQUEST_RESTART;
        break;
      default:
        break;
    }
  }
  return requests;
}

/// The firmware image offered on an answer's second line: "<MD5 in 32 hex
/// digits> <size> <https URL>", the MD5 and size of the image as it's
/// installed, the URL's download raw-deflated (a 4 KB window: what ESPHome's
/// OTA inflater takes). md5 gets the digits (33 bytes, nul-terminated), size
/// the size, url and url_len the URL's place in the answer. False when there's
/// no such line.
inline bool compact_update_offer(const char *answer, char *md5, uint32_t *size, const char **url, size_t *url_len) {
  const char *line = std::strchr(answer, '\n');
  if (line == nullptr)
    return false;
  line++;
  for (int i = 0; i < 32; i++) {
    char c = line[i];
    bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!hex)
      return false;
    md5[i] = c;
  }
  md5[32] = '\0';
  if (line[32] != ' ')
    return false;
  const char *p = line + 33;
  uint32_t n = 0;
  int digits = 0;
  for (; *p >= '0' && *p <= '9' && digits < 9; p++, digits++)
    n = n * 10 + static_cast<uint32_t>(*p - '0');
  if (digits == 0 || n == 0 || *p != ' ' || std::strncmp(p + 1, "https://", 8) != 0)
    return false;
  *size = n;
  const char *start = p + 1;
  const char *end = start;
  while (*end > ' ')
    end++;
  *url = start;
  *url_len = static_cast<size_t>(end - start);
  return true;
}

/// The firmware image's link on Home Assistant's local address: the local
/// address's scheme and host (and port) with the offered link's path. False
/// when either can't be read or the result doesn't fit in size.
inline bool compact_local_link(const char *local, const char *offered, char *out, size_t size) {
  const char *local_host = std::strstr(local, "://");
  const char *offered_host = std::strstr(offered, "://");
  if (local_host == nullptr || offered_host == nullptr)
    return false;
  size_t origin = static_cast<size_t>(local_host + 3 - local) + std::strcspn(local_host + 3, "/");
  const char *path = std::strchr(offered_host + 3, '/');
  if (path == nullptr || origin == static_cast<size_t>(local_host + 3 - local) || origin + std::strlen(path) + 1 > size)
    return false;
  std::memcpy(out, local, origin);
  std::memcpy(out + origin, path, std::strlen(path) + 1);
  return true;
}

/// A log chunk's first byte (a batch's is its version, 1).
inline constexpr uint8_t COMPACT_LOG_CHUNK = 2;
/// In a chunk's file byte: an upload that begins again, not one that asks to go on.
inline constexpr uint8_t COMPACT_LOG_FRESH = 0x80;

/// The place to go on from in a 409's answer ("@<file>,<offset>"); false
/// when it has none.
inline bool compact_log_position(const char *answer, uint8_t *file, uint32_t *offset) {
  if (answer[0] != '@' || (answer[1] != '0' && answer[1] != '1') || answer[2] != ',' || answer[3] == '\0')
    return false;
  uint64_t value = 0;
  for (const char *c = answer + 3; *c != '\0'; c++) {
    if (*c < '0' || *c > '9')
      return false;
    value = value * 10 + static_cast<uint64_t>(*c - '0');
    if (value > UINT32_MAX)
      return false;
  }
  *file = static_cast<uint8_t>(answer[1] - '0');
  *offset = static_cast<uint32_t>(value);
  return true;
}
inline constexpr size_t COMPACT_LOG_HEADER = 10;

/// Write a log chunk's header to out (COMPACT_LOG_HEADER bytes); its data follows.
inline size_t compact_log_header(uint8_t *out, uint8_t file, uint32_t offset, uint32_t size, bool fresh = false) {
  out[0] = COMPACT_LOG_CHUNK;
  out[1] = static_cast<uint8_t>(file | (fresh ? COMPACT_LOG_FRESH : 0));
  for (int i = 0; i < 4; i++) {
    out[2 + i] = static_cast<uint8_t>(offset >> (8 * i));
    out[6 + i] = static_cast<uint8_t>(size >> (8 * i));
  }
  return COMPACT_LOG_HEADER;
}

}  // namespace trackcodec
