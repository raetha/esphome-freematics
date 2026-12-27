#pragma once
// Parsing the co-processor's answers to standard OBD-II requests, as an
// ELM327-style interface prints them with headers off (ATH0): one line per
// single-frame answer ("41 2F 7B"), or a byte count and numbered lines for an
// answer in several frames ("014", "0: 49 02 01 57 50 30", "1: ..."). Several
// modules may answer one request: each answer is a message of its own. No
// ESPHome dependencies: tests/cpp builds this on the host.

#include <cstdint>
#include <cstring>

namespace freematics {

struct ObdMessages {
  static constexpr uint8_t MAX = 10;
  static constexpr uint8_t SIZE = 48;
  uint8_t count;
  uint32_t id[MAX];  // the module that answered (parse_obd_modules only)
  uint8_t len[MAX];
  uint8_t data[MAX][SIZE];
};

enum class ObdReply : uint8_t { OBD_REPLY_DATA, OBD_REPLY_NO_DATA, OBD_REPLY_ERROR };

namespace obd_detail {

inline int hex_digit(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

// The hex digits of [begin, end), spaces skipped; false if anything else is there.
inline bool hex_only(const char *begin, const char *end, int *digits) {
  int n = 0;
  for (const char *p = begin; p < end; p++) {
    if (*p == ' ')
      continue;
    if (hex_digit(*p) < 0)
      return false;
    n++;
  }
  *digits = n;
  return true;
}

inline bool contains(const char *begin, const char *end, const char *word) {
  size_t n = std::strlen(word);
  for (const char *p = begin; p + n <= end; p++) {
    if (std::memcmp(p, word, n) == 0)
      return true;
  }
  return false;
}

inline void append_hex(const char *begin, const char *end, ObdMessages *out, uint8_t msg) {
  int high = -1;
  for (const char *p = begin; p < end; p++) {
    int d = hex_digit(*p);
    if (d < 0)
      continue;
    if (high < 0) {
      high = d;
      continue;
    }
    if (out->len[msg] < ObdMessages::SIZE)
      out->data[msg][out->len[msg]++] = static_cast<uint8_t>(high << 4 | d);
    high = -1;
  }
}

}  // namespace obd_detail

/// Split an answer (the text before its "\r>" prompt) into messages.
namespace obd_detail {

// Where the next numbered part of a long answer ("1:" after a space) starts in
// [begin, end), or end: the co-processor may put them on one line.
inline const char *next_part(const char *begin, const char *end) {
  for (const char *p = begin + 1; p + 1 < end; p++) {
    if (p[-1] == ' ' && hex_digit(p[0]) >= 0 && p[1] == ':')
      return p;
  }
  return end;
}

// One line, or one numbered part of a line: adds to *out; true for an error.
inline bool parse_part(const char *begin, const char *end, ObdMessages *out) {
  while (begin < end && *begin == ' ')
    begin++;
  if (begin == end || *begin == '>')
    return false;
  if (contains(begin, end, "ERROR") || contains(begin, end, "UNABLE") || contains(begin, end, "STOPPED") ||
      contains(begin, end, "BUS INIT") || (end - begin == 1 && *begin == '?'))
    return true;
  int digits;
  // A numbered part of a long answer: "0:" starts it, "1:" and on go on with it
  if (end - begin >= 2 && hex_digit(begin[0]) >= 0 && begin[1] == ':') {
    if (!hex_only(begin + 2, end, &digits))
      return false;
    if (hex_digit(begin[0]) == 0) {
      if (out->count == ObdMessages::MAX)
        return false;
      out->len[out->count++] = 0;
    } else if (out->count == 0) {
      return false;
    }
    append_hex(begin + 2, end, out, out->count - 1);
    return false;
  }
  // "NO DATA", "SEARCHING...", an echo with text: no message. An odd count of
  // digits is a long answer's byte count ("014"), not data.
  if (!hex_only(begin, end, &digits) || digits % 2 != 0 || digits == 0 || out->count == ObdMessages::MAX)
    return false;
  out->len[out->count] = 0;
  append_hex(begin, end, out, out->count);
  out->count++;
  return false;
}

}  // namespace obd_detail

inline ObdReply parse_obd_reply(const char *reply, ObdMessages *out) {
  using namespace obd_detail;
  out->count = 0;
  bool error = false;
  const char *p = reply;
  while (*p != '\0') {
    const char *end = p;
    while (*end != '\0' && *end != '\r' && *end != '\n')
      end++;
    const char *begin = p;
    p = *end == '\0' ? end : end + 1;
    for (const char *part = begin; part < end;) {
      const char *next = next_part(part, end);
      error |= parse_part(part, next, out);
      part = next;
    }
  }
  if (out->count > 0)
    return ObdReply::OBD_REPLY_DATA;
  return error ? ObdReply::OBD_REPLY_ERROR : ObdReply::OBD_REPLY_NO_DATA;
}

/// The same with headers on (ATH1): each line a frame, its CAN ID first
/// ("18DAF1CB 04 43 01 C1 00", "7E8 04 43 01 24 04"), then ISO 15765-2's own byte:
/// a whole answer, the first of a long one ("10 08 ..."), or its next ("21 ...").
/// False when no module answered.
inline bool parse_obd_modules(const char *reply, ObdMessages *out) {
  using namespace obd_detail;
  out->count = 0;
  uint16_t want[ObdMessages::MAX]{};
  for (const char *p = reply; *p != '\0';) {
    const char *begin = p;
    while (*p != '\0' && *p != '\r' && *p != '\n')
      p++;
    const char *end = p;
    if (*p != '\0')
      p++;
    while (begin < end && *begin == ' ')
      begin++;
    uint32_t id = 0;
    const char *at = begin;
    for (; at < end && hex_digit(*at) >= 0; at++)
      id = id << 4 | static_cast<uint32_t>(hex_digit(*at));
    int digits;
    if ((at - begin != 3 && at - begin != 8) || !hex_only(at, end, &digits) || digits < 4 || digits > 16)
      continue;
    uint8_t bytes[8];
    uint8_t n = 0;
    int high = -1;
    for (const char *c = at; c < end; c++) {
      const int d = hex_digit(*c);
      if (d < 0)
        continue;
      if (high >= 0)
        bytes[n++] = static_cast<uint8_t>(high << 4 | d);
      high = high < 0 ? d : -1;
    }
    uint8_t msg = 0;
    uint8_t from;
    if (bytes[0] >> 4 == 2) {
      while (msg < out->count && out->id[msg] != id)
        msg++;
      if (msg == out->count)
        continue;
      from = 1;
    } else {
      if (bytes[0] >> 4 > 1 || out->count == ObdMessages::MAX)
        continue;
      msg = out->count++;
      out->id[msg] = id;
      out->len[msg] = 0;
      from = bytes[0] >> 4 == 1 ? 2 : 1;
      want[msg] = from == 2 ? static_cast<uint16_t>((bytes[0] & 0xF) << 8 | bytes[1]) : bytes[0];
    }
    for (uint8_t i = from; i < n && out->len[msg] < want[msg] && out->len[msg] < ObdMessages::SIZE; i++)
      out->data[msg][out->len[msg]++] = bytes[i];
  }
  return out->count != 0;
}

/// The data bytes after "4x pid" in the first message that answers a service
/// 01 request (service 0x41), or nullptr.
inline const uint8_t *obd_pid_data(const ObdMessages &msgs, uint8_t pid, uint8_t *len) {
  for (uint8_t i = 0; i < msgs.count; i++) {
    if (msgs.len[i] >= 3 && msgs.data[i][0] == 0x41 && msgs.data[i][1] == pid) {
      *len = static_cast<uint8_t>(msgs.len[i] - 2);
      return &msgs.data[i][2];
    }
  }
  return nullptr;
}

/// A supported-PID list (0100, 0120...): every answering module's bits ORed.
/// Bit 31 is PID base + 1, bit 0 is base + 0x20 (which says whether the next list exists).
inline bool obd_supported(const ObdMessages &msgs, uint8_t base, uint32_t *bits) {
  bool any = false;
  *bits = 0;
  for (uint8_t i = 0; i < msgs.count; i++) {
    if (msgs.len[i] >= 6 && msgs.data[i][0] == 0x41 && msgs.data[i][1] == base) {
      const uint8_t *d = &msgs.data[i][2];
      *bits |= static_cast<uint32_t>(d[0]) << 24 | static_cast<uint32_t>(d[1]) << 16 |
               static_cast<uint32_t>(d[2]) << 8 | d[3];
      any = true;
    }
  }
  return any;
}

/// Whether a PID is in the supported lists (lists[0] answers 0100, lists[1] 0120...).
inline bool obd_pid_supported(const uint32_t *lists, uint8_t list_count, uint8_t pid) {
  if (pid == 0)
    return true;
  uint8_t group = static_cast<uint8_t>((pid - 1) / 0x20);
  if (group >= list_count)
    return false;
  return (lists[group] >> (31 - (pid - 1) % 0x20) & 1) != 0;
}

/// 0101: the check engine light (any module's) and the stored fault count (all modules' together).
inline bool obd_status(const ObdMessages &msgs, bool *mil, uint8_t *count) {
  bool any = false;
  *mil = false;
  *count = 0;
  for (uint8_t i = 0; i < msgs.count; i++) {
    if (msgs.len[i] >= 3 && msgs.data[i][0] == 0x41 && msgs.data[i][1] == 0x01) {
      uint8_t a = msgs.data[i][2];
      *mil = *mil || (a & 0x80) != 0;
      *count = static_cast<uint8_t>(*count + (a & 0x7F));
      any = true;
    }
  }
  return any;
}

/// Fault codes from service 03 (stored) or 07 (pending) answers on CAN: after
/// the service byte (0x43 or 0x47), a count, then two bytes per code. Codes
/// several modules report come once. Returns how many went into codes.
inline uint8_t obd_fault_codes(const ObdMessages &msgs, uint8_t service, uint16_t *codes, uint8_t max) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < msgs.count; i++) {
    if (msgs.len[i] < 2 || msgs.data[i][0] != static_cast<uint8_t>(service + 0x40))
      continue;
    uint8_t listed = msgs.data[i][1];
    for (uint8_t c = 0; c < listed && 3 + 2 * c < msgs.len[i]; c++) {
      uint16_t code = static_cast<uint16_t>(msgs.data[i][2 + 2 * c] << 8 | msgs.data[i][3 + 2 * c]);
      if (code == 0)
        continue;
      bool seen = false;
      for (uint8_t k = 0; k < n; k++)
        seen = seen || codes[k] == code;
      if (!seen && n < max)
        codes[n++] = code;
    }
  }
  return n;
}

/// A fault code as the car's manual writes it: 0x2404 -> "P2404", 0xC155 -> "U0155".
inline void obd_code_text(uint16_t code, char out[6]) {
  static constexpr char LETTERS[] = "PCBU";
  static constexpr char HEX[] = "0123456789ABCDEF";
  out[0] = LETTERS[code >> 14];
  out[1] = HEX[(code >> 12) & 0x3];
  out[2] = HEX[(code >> 8) & 0xF];
  out[3] = HEX[(code >> 4) & 0xF];
  out[4] = HEX[code & 0xF];
  out[5] = '\0';
}

/// 0902: the 17-character VIN from the first module that gives one.
inline bool obd_vin(const ObdMessages &msgs, char out[18]) {
  for (uint8_t i = 0; i < msgs.count; i++) {
    const uint8_t *d = msgs.data[i];
    if (msgs.len[i] < 3 + 17 || d[0] != 0x49 || d[1] != 0x02)
      continue;
    // Some modules pad the front with zeros: take the last 17 characters
    const uint8_t *vin = d + msgs.len[i] - 17;
    bool ok = true;
    for (int k = 0; k < 17; k++) {
      char c = static_cast<char>(vin[k]);
      ok = ok && ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'));
      out[k] = c;
    }
    out[17] = '\0';
    if (ok)
      return true;
  }
  return false;
}

/// For logs: the bus a protocol number (ATSP<n>) stands for.
inline const char *obd_protocol_name(uint8_t protocol) {
  switch (protocol) {
    case 7:
      return "29-bit IDs, 500 kbit/s";
    case 8:
      return "29-bit IDs, 250 kbit/s";
    case 9:
      return "11-bit IDs, 250 kbit/s";
    default:
      return "11-bit IDs, 500 kbit/s";
  }
}

/// The fuel level steadied: the median of the last few readings (one a minute
/// while driving), as the tank's sender swings several points as fuel moves.
/// The first reading of a trip, taken standing, goes out as it is.
class FuelSmoother {
 public:
  static constexpr uint8_t SIZE = 5;
  static constexpr uint8_t REFUELLED = 38;  // 15 %: more than fuel ever moves the sender up
  /// window: how many readings to take the median of. Fewer when they're far
  /// apart, or the level lags a long drive's use.
  explicit FuelSmoother(uint8_t window = SIZE) : window_(window) {}
  uint8_t add(uint8_t raw) {
    if (this->count_ != 0 && raw >= this->level_ + REFUELLED)
      this->clear();
    this->values_[this->next_] = raw;
    this->next_ = static_cast<uint8_t>((this->next_ + 1) % this->window_);
    if (this->count_ < this->window_)
      this->count_++;
    uint8_t sorted[SIZE];
    for (uint8_t i = 0; i < this->count_; i++) {
      uint8_t v = this->values_[i];
      uint8_t j = i;
      for (; j > 0 && sorted[j - 1] > v; j--)
        sorted[j] = sorted[j - 1];
      sorted[j] = v;
    }
    // With an even count, the lower middle: between two, the reading at rest
    // isn't always the lower, but a level that rises while driving is rarer
    this->level_ = sorted[(this->count_ - 1) / 2];
    return this->level_;
  }
  void clear() { this->count_ = this->next_ = 0; }

 protected:
  uint8_t values_[SIZE]{};  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  uint8_t count_{0};
  uint8_t next_{0};
  uint8_t level_{0};
  uint8_t window_;
};

}  // namespace freematics
