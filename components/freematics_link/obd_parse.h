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
  static constexpr uint8_t MAX = 4;
  static constexpr uint8_t SIZE = 48;
  uint8_t count;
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

/// Makes whose own fault-code request the dongle knows, from the VIN's first
/// three characters (the World Manufacturer Identifier).
enum class ObdMake : uint8_t { OBD_MAKE_OTHER, OBD_MAKE_VOLVO };

inline ObdMake obd_make(const char *vin) {
  if (vin == nullptr || std::strlen(vin) < 3)
    return ObdMake::OBD_MAKE_OTHER;
  // Volvo Cars: YV1 (Sweden), YV4 (SUVs), and its Chinese and US plants
  static constexpr const char *VOLVO[] = {"YV1", "YV4", "LVY", "7JR", "7JD"};
  for (const char *w : VOLVO) {
    if (std::strncmp(vin, w, 3) == 0)
      return ObdMake::OBD_MAKE_VOLVO;
  }
  return ObdMake::OBD_MAKE_OTHER;
}

/// One module's code from UDS ReadDTCInformation (19 02): the CAN ID that
/// answered, the code (its first two bytes, as obd_code_text writes them), the
/// failure type (third byte) and the status byte.
struct UdsCode {
  uint32_t can_id;
  uint16_t code;
  uint8_t failure_type;
  uint8_t status;
};

/// What the answers to a 19 02 request said, as the co-processor prints them
/// with headers on (ATH1): one line per CAN frame, "<CAN ID> <PCI> <bytes>",
/// a long answer as a first frame (PCI 1x) and consecutive frames (2x) put
/// back together per CAN ID. negative: modules that refused (7F 19 <reason>).
struct UdsCodes {
  static constexpr uint8_t MAX_CODES = 16;
  UdsCode codes[MAX_CODES];
  uint8_t count;
  uint8_t modules;       // modules that answered with codes (or none)
  uint8_t negative;      // modules that refused
  uint8_t last_refusal;  // the reason byte of the last refusal
};

namespace obd_detail {
struct IsoTpBuffer {
  static constexpr uint16_t SIZE = 100;
  uint32_t id;
  uint16_t expected;  // the first frame's length; 0: a single frame
  uint16_t len;
  uint8_t data[SIZE];
};

inline void uds_finish(const IsoTpBuffer &b, UdsCodes *out) {
  if (b.len >= 3 && b.data[0] == 0x7F && b.data[1] == 0x19) {
    out->negative++;
    out->last_refusal = b.data[2];
    return;
  }
  if (b.len < 3 || b.data[0] != 0x59 || b.data[1] != 0x02)
    return;
  out->modules++;
  // 59 02 <status availability mask>, then 4 bytes a code
  for (uint16_t i = 3; i + 4 <= b.len && out->count < UdsCodes::MAX_CODES; i += 4) {
    out->codes[out->count++] = {b.id, static_cast<uint16_t>((b.data[i] << 8) | b.data[i + 1]), b.data[i + 2],
                                b.data[i + 3]};
  }
}
}  // namespace obd_detail

/// The fuel level steadied: the median of the last few readings (one a minute
/// while driving), as the tank's sender swings several points as fuel moves.
/// The first reading of a trip, taken standing, goes out as it is.
class FuelSmoother {
 public:
  static constexpr uint8_t SIZE = 5;
  uint8_t add(uint8_t raw) {
    this->values_[this->next_] = raw;
    this->next_ = static_cast<uint8_t>((this->next_ + 1) % SIZE);
    if (this->count_ < SIZE)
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
    return sorted[(this->count_ - 1) / 2];
  }
  void clear() { this->count_ = this->next_ = 0; }

 protected:
  uint8_t values_[SIZE]{};  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  uint8_t count_{0};
  uint8_t next_{0};
};

/// The UDS addresses of the modules that answered a request with headers on:
/// the last byte of each 29-bit answer ID 18DAF1xx, each once, in the order
/// they answered. Returns how many (at most max).
inline uint8_t uds_module_addresses(const char *reply, uint8_t *out, uint8_t max) {
  uint8_t count = 0;
  for (const char *p = reply; *p != '\0' && count < max; p++) {
    if (std::strncmp(p, "18DAF1", 6) != 0 || (p != reply && p[-1] != ' ' && p[-1] != '\r' && p[-1] != '\n'))
      continue;
    int hi = obd_detail::hex_digit(p[6]);
    int lo = obd_detail::hex_digit(p[7]);
    if (hi < 0 || lo < 0 || (p[8] != ' ' && p[8] != '\0' && p[8] != '\r' && p[8] != '\n'))
      continue;
    uint8_t address = static_cast<uint8_t>(hi << 4 | lo);
    bool seen = false;
    for (uint8_t i = 0; i < count; i++)
      seen = seen || out[i] == address;
    if (!seen)
      out[count++] = address;
  }
  return count;
}

inline void parse_uds_codes(const char *reply, UdsCodes *out) {
  using obd_detail::IsoTpBuffer;
  *out = UdsCodes{};
  static constexpr uint8_t MODULES = 3;
  IsoTpBuffer bufs[MODULES];
  uint8_t used = 0;
  const char *p = reply;
  while (*p != '\0') {
    const char *end = p;
    while (*end != '\0' && *end != '\r' && *end != '\n')
      end++;
    // Tokens: the CAN ID, then hex bytes
    uint8_t bytes[16];
    uint8_t n = 0;
    uint32_t id = 0;
    bool have_id = false;
    bool bad = false;
    const char *t = p;
    while (t < end && !bad) {
      while (t < end && *t == ' ')
        t++;
      const char *w = t;
      while (t < end && *t != ' ')
        t++;
      if (w == t)
        break;
      uint32_t v = 0;
      for (const char *c = w; c < t; c++) {
        int d = obd_detail::hex_digit(*c);
        if (d < 0) {
          bad = true;
          break;
        }
        v = (v << 4) | static_cast<uint32_t>(d);
      }
      if (bad)
        break;
      if (!have_id) {
        if (t - w != 8 && t - w != 3) {
          bad = true;
          break;
        }
        id = v;
        have_id = true;
      } else if (t - w == 2 && n < sizeof(bytes)) {
        bytes[n++] = static_cast<uint8_t>(v);
      } else {
        bad = true;
      }
    }
    p = *end != '\0' ? end + 1 : end;
    if (bad || !have_id || n == 0)
      continue;
    IsoTpBuffer *b = nullptr;
    for (uint8_t i = 0; i < used; i++) {
      if (bufs[i].id == id)
        b = &bufs[i];
    }
    uint8_t pci = bytes[0] >> 4;
    if (pci == 0 || pci == 1) {
      if (b == nullptr) {
        if (used == MODULES)
          continue;
        b = &bufs[used++];
      }
      b->id = id;
      b->len = 0;
      uint8_t start;
      if (pci == 0) {
        b->expected = bytes[0] & 0x0F;
        start = 1;
      } else {
        if (n < 2)
          continue;
        b->expected = static_cast<uint16_t>(((bytes[0] & 0x0F) << 8) | bytes[1]);
        start = 2;
      }
      for (uint8_t i = start; i < n && b->len < b->expected && b->len < IsoTpBuffer::SIZE; i++)
        b->data[b->len++] = bytes[i];
    } else if (pci == 2 && b != nullptr) {
      for (uint8_t i = 1; i < n && b->len < b->expected && b->len < IsoTpBuffer::SIZE; i++)
        b->data[b->len++] = bytes[i];
    }
  }
  for (uint8_t i = 0; i < used; i++)
    obd_detail::uds_finish(bufs[i], out);
}

}  // namespace freematics
