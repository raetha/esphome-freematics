#pragma once
// Bench tests of the co-processor and the car's OBD bus, run by obd_bench
// inside the normal firmware: a listener, and one that listens and asks in
// turns. No ESPHome dependencies: tests/cpp builds it on the host.

#include <algorithm>
#include <cctype>
#include <cinttypes>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace obdbench {

/// What a test needs of the firmware around it.
class Host {
 public:
  virtual void write(const char *command) = 0;
  /// Hold the co-processor in reset, or let it start.
  virtual void hold_reset(bool held) = 0;
  virtual void log(const char *text) = 0;

 protected:
  ~Host() = default;
};

/// Calls frame(id, data, length) for each CAN frame in a line the co-processor
/// prints while it listens: "$MON,18,DA,F1,10,08,03,41,...", the ID's bytes, the
/// data length, the data. On a busy bus several frames come joined in one line,
/// each ID right after the last frame's data. False when the line, or its end, isn't
/// frames.
template<typename F> bool parse_mon_line(const char *line, size_t len, uint8_t id_bytes, F &&frame) {
  if (len < 5 || strncmp(line, "$MON", 4) != 0)
    return false;
  size_t at = 4;
  while (at < len) {
    uint8_t b[16];
    size_t count = 0;
    size_t want = id_bytes + 1u;
    while (count < want && at + 2 < len && line[at] == ',' && isxdigit(static_cast<uint8_t>(line[at + 1])) != 0 &&
           isxdigit(static_cast<uint8_t>(line[at + 2])) != 0) {
      const char hex[3] = {line[at + 1], line[at + 2], '\0'};
      b[count++] = static_cast<uint8_t>(strtoul(hex, nullptr, 16));
      at += 3;
      if (count == id_bytes + 1u) {
        if (b[id_bytes] > 8)
          return false;
        want += b[id_bytes];
      }
    }
    if (count != want)
      return false;
    uint32_t id = 0;
    for (uint8_t i = 0; i < id_bytes; i++)
      id = id << 8 | b[i];
    frame(id, static_cast<const uint8_t *>(b + id_bytes + 1), b[id_bytes]);
  }
  return true;
}

/// A diagnostic frame: a request or an answer (18DAxxxx, 18DBxxxx, or 7xx on 11-bit IDs).
inline bool diagnostic(uint32_t id) { return id >> 16 == 0x18DA || id >> 16 == 0x18DB || id >> 8 == 0x7; }

class Bench {
 public:
  Bench(Host *host, bool ids_29bit) : host_(host), ids_29bit_(ids_29bit) {}
  virtual ~Bench() = default;
  virtual void begin(uint32_t now) = 0;
  virtual void tick(uint32_t now) = 0;
  virtual bool done() const = 0;
  /// The car's own broadcast says it's moving (the Volvo's speed, 1FFF0120).
  bool car_moving() const { return this->car_moving_; }

  /// A byte from the co-processor.
  void feed(uint8_t c, uint32_t now) {
    if (c != '\r' && c != '\n' && c != '>') {
      if (c != '\0' && this->len_ < sizeof(this->line_) - 1)
        this->line_[this->len_++] = static_cast<char>(c);
      return;
    }
    this->line_[this->len_] = '\0';
    const size_t len = this->len_;
    this->len_ = 0;
    if (len == 0)
      return;
    if (strncmp(this->line_, "$MON", 4) != 0) {
      this->on_text(this->line_, now);
      return;
    }
    const bool intact = parse_mon_line(this->line_, len, this->ids_29bit_ ? 4 : 2,
                                       [this, now](uint32_t id, const uint8_t *data, uint8_t length) {
                                         if (id == 0x1FFF0120 && length == 8)
                                           this->car_moving_ = data[4] > 0 && data[4] < 200;
                                         this->on_frame(id, data, length, now);
                                       });
    if (!intact)
      this->on_damaged(this->line_, now);
  }

 protected:
  virtual void on_text(const char *line, uint32_t now) = 0;
  virtual void on_frame(uint32_t id, const uint8_t *data, uint8_t length, uint32_t now) = 0;
  virtual void on_damaged(const char *line, uint32_t now) = 0;

  __attribute__((format(printf, 2, 3))) void log_(const char *format, ...) {
    char text[280];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    this->host_->log(text);
  }
  void log_frame_(uint32_t id, const uint8_t *data, uint8_t length, uint32_t now, bool is_new) {
    // Not in a log that's uploaded: the Volvo's VIN and position
    if (id == 0x1FFF0300 || id == 0x1FFF0154) {
      if (is_new)
        this->log_("%" PRIu32 " %" PRIX32 ": (the VIN or the position, not logged)", now, id);
      return;
    }
    char hex[3 * 8 + 1] = {};
    for (uint8_t i = 0; i < length && i < 8; i++)
      snprintf(hex + 3 * i, 4, "%02X ", data[i]);
    this->log_("%" PRIu32 " %" PRIX32 ": %s%s", now, id, hex, is_new ? " (new ID)" : "");
  }
  const char *bus_() const { return this->ids_29bit_ ? "ATSP7\r" : "ATSP6\r"; }

  Host *host_;
  bool ids_29bit_;

 private:
  bool car_moving_{false};
  char line_[512]{};
  size_t len_{0};
};

/// Listens for as long as it runs: every diagnostic frame, each broadcast when
/// its data changes (at most once an interval), and a summary every 30 s.
class Listener final : public Bench {
 public:
  Listener(Host *host, bool ids_29bit, uint32_t interval_ms) : Bench(host, ids_29bit), interval_ms_(interval_ms) {}

  void begin(uint32_t now) override {
    this->step_ = 0;
    this->heard_n_ = 0;
    this->damaged_ = 0;
    this->host_->hold_reset(true);
    this->next_ = now + 1000;
    this->log_("Listening on %s IDs: no request is sent to the car", this->ids_29bit_ ? "29-bit" : "11-bit");
  }
  bool done() const override { return false; }
  void tick(uint32_t now) override {
    if (this->listening_()) {
      if (now - this->summary_at_ >= 30000) {
        this->summary_at_ = now;
        this->summary_();
      }
      return;
    }
    if (static_cast<int32_t>(now - this->next_) < 0)
      return;
    if (this->step_ == 0) {
      this->host_->hold_reset(false);
      this->next_ = now + 3000;
    } else {
      // Without ATCF and ATCM it hands over nothing (docs/vehicle-data.md)
      const char *const commands[] = {"ATE0\r", "ATH1\r", this->bus_(), "ATCF 0\r", "ATCM 0\r", "ATM1\r"};
      this->host_->write(commands[this->step_ - 1]);
      this->next_ = now + 300;
      this->summary_at_ = now;
    }
    this->step_++;
  }

 protected:
  struct Heard {
    uint32_t id;
    uint32_t count;  // since the last summary
    uint32_t logged_at;
    uint8_t data[8];
    uint8_t length;
  };
  static constexpr uint8_t LISTENING = 7;
  static constexpr size_t MAX_IDS = 64;

  bool listening_() const { return this->step_ >= LISTENING; }
  void on_text(const char *line, uint32_t now) override { this->log_("<<< %s", line); }
  void on_damaged(const char *line, uint32_t now) override { this->damaged_++; }
  void on_frame(uint32_t id, const uint8_t *data, uint8_t length, uint32_t now) override {
    size_t i = 0;
    while (i < this->heard_n_ && this->heard_[i].id != id)
      i++;
    const bool is_new = i == this->heard_n_;
    if (is_new) {
      if (this->heard_n_ == MAX_IDS)
        return;
      this->heard_[this->heard_n_++] = Heard{id, 0, 0, {}, 0};
    }
    Heard &h = this->heard_[i];
    h.count++;
    const bool changed = h.length != length || memcmp(h.data, data, length) != 0;
    if (!is_new && !diagnostic(id) && (!changed || now - h.logged_at < this->interval_ms_))
      return;
    h.logged_at = now;
    h.length = length;
    memcpy(h.data, data, length);
    this->log_frame_(id, data, length, now, is_new);
  }
  void summary_() {
    this->log_("%u IDs so far, %" PRIu32 " damaged lines; frames in the last 30 s:",
               static_cast<unsigned>(this->heard_n_), this->damaged_);
    char text[200];
    size_t pos = 0;
    for (size_t i = 0; i < this->heard_n_; i++) {
      pos += static_cast<size_t>(snprintf(text + pos, sizeof(text) - pos, "%s%" PRIX32 " x%" PRIu32,
                                          pos == 0 ? "" : ", ", this->heard_[i].id, this->heard_[i].count));
      this->heard_[i].count = 0;
      if (pos > sizeof(text) - 32 || i == this->heard_n_ - 1) {
        this->log_("  %s", text);
        pos = 0;
      }
    }
  }

  uint32_t interval_ms_;
  uint32_t next_{0};
  uint32_t summary_at_{0};
  uint32_t damaged_{0};
  size_t heard_n_{0};
  Heard heard_[MAX_IDS]{};
  uint8_t step_{0};
};

/// Can the co-processor listen and do its other work, and what ends the "0100"
/// it repeats by itself after a request? docs/bench-tests.md says what each part
/// is for. Each part starts with a reset; one in which it stops answering is
/// left for the next.
class ListenAndAsk final : public Bench {
 public:
  /// Parts after last_part are left out: LAST_PART_DRIVING keeps to resets and
  /// the requests a normal drive with obd-read.yaml sends too.
  static constexpr uint8_t LAST_PART = 6;
  static constexpr uint8_t LAST_PART_DRIVING = 3;
  ListenAndAsk(Host *host, bool ids_29bit, uint8_t last_part = LAST_PART)
      : Bench(host, ids_29bit), last_part_(last_part) {}

  void begin(uint32_t now) override {
    this->step_ = 0;
    this->next_ = now;
    this->done_ = false;
    this->answered_ = true;
    this->resetting_ = false;
    this->frames_ = 0;
    this->ids_n_ = 0;
  }
  bool done() const override { return this->done_; }

  void tick(uint32_t now) override {
    if (this->resetting_ && now - this->sent_at_ >= 1000) {
      this->host_->hold_reset(false);
      this->resetting_ = false;
    }
    if (this->done_ || static_cast<int32_t>(now - this->next_) < 0)
      return;
    if (this->step_ > 0) {
      const Step &last = STEPS[this->step_ - 1];
      if (this->frames_ > 0) {
        this->log_("    %" PRIu32 " frames, %u IDs, the last %" PRIu32 " ms after the command", this->frames_,
                   static_cast<unsigned>(this->ids_n_), this->last_frame_ - this->sent_at_);
      }
      if (!this->answered_) {
        this->log_("    no answer: on to the next part");
        while (this->step_ < STEP_COUNT && STEPS[this->step_].part == last.part)
          this->step_++;
      }
    }
    if (this->step_ >= STEP_COUNT || STEPS[this->step_].part > this->last_part_) {
      this->log_("Done: the normal firmware takes over again");
      this->done_ = true;
      return;
    }
    const Step &s = STEPS[this->step_++];
    this->frames_ = 0;
    this->ids_n_ = 0;
    this->answered_ = true;
    if (s.title != nullptr)
      this->log_("== %s", s.title);
    if (s.action == Action::RESET) {
      this->log_("Resetting the co-processor");
      this->host_->hold_reset(true);
      this->resetting_ = true;
    } else if (s.action != Action::WAIT) {
      const char *command = this->command_(s);
      this->log_(">>> %.*s", static_cast<int>(strcspn(command, "\r")), command);
      this->answered_ = false;
      this->host_->write(command);
    }
    this->sent_at_ = now;
    this->next_ = now + s.wait_ms;
  }

 protected:
  enum class Action : uint8_t { SEND, WAIT, RESET, BUS, ASK_ID, ASK_MASK };
  struct Step {
    const char *command;
    const char *title;
    uint16_t wait_ms;  // before the next one
    uint8_t part;
    Action action;
  };

  const char *command_(const Step &s) const {
    switch (s.action) {
      case Action::BUS:
        return this->bus_();
      case Action::ASK_ID:  // the filter for answers only
        return this->ids_29bit_ ? "ATCF 18DAF100\r" : "ATCF 7E8\r";
      case Action::ASK_MASK:
        return this->ids_29bit_ ? "ATCM 1FFFFF00\r" : "ATCM 7F8\r";
      default:
        return s.command;
    }
  }

  void on_text(const char *line, uint32_t now) override {
    this->answered_ = true;
    if (strstr(line, "GNIFO") != nullptr) {  // holds the position
      this->log_("<<< a GNSS answer, %u characters, %" PRIu32 " ms after the command",
                 static_cast<unsigned>(strlen(line)), now - this->sent_at_);
    } else {
      this->log_("<<< %.200s  (%" PRIu32 " ms)", line, now - this->sent_at_);
    }
  }
  void on_damaged(const char *line, uint32_t now) override {
    this->answered_ = true;  // an answer in the middle of the frames
    this->log_("<<< not only frames: %u characters%s", static_cast<unsigned>(strlen(line)),
               strstr(line, "GNIFO") != nullptr ? ", a GNSS answer among them" : "");
  }
  void on_frame(uint32_t id, const uint8_t *data, uint8_t length, uint32_t now) override {
    this->frames_++;
    this->last_frame_ = now;
    if (std::find(this->ids_, this->ids_ + this->ids_n_, id) == this->ids_ + this->ids_n_ && this->ids_n_ < MAX_IDS)
      this->ids_[this->ids_n_++] = id;
    if (diagnostic(id))
      this->log_frame_(id, data, length, now, false);
  }

  static constexpr size_t MAX_IDS = 64;
  // clang-format off
  static constexpr Step STEPS[] = {
      {"", "1: listening", 4000, 1, Action::RESET},
      {"ATE0\r", nullptr, 300, 1, Action::SEND}, {"ATH1\r", nullptr, 300, 1, Action::SEND},
      {"", nullptr, 300, 1, Action::BUS}, {"ATGPSON\r", nullptr, 5000, 1, Action::SEND},
      {"ATGPS\r", nullptr, 500, 1, Action::SEND}, {"ATRV\r", nullptr, 500, 1, Action::SEND},
      {"ATCF 0\r", nullptr, 200, 1, Action::SEND}, {"ATCM 0\r", nullptr, 200, 1, Action::SEND},
      {"ATM1\r", nullptr, 5000, 1, Action::SEND},
      {"ATGPS\r", "1: GNSS while frames come in", 2000, 1, Action::SEND},
      {"ATRV\r", "1: voltage while frames come in", 2000, 1, Action::SEND},
      {"ATGPS\r", "1: GNSS again", 2000, 1, Action::SEND}, {"", "1: do frames still come?", 3000, 1, Action::WAIT},
      {"ATM0\r", "1: listening off", 500, 1, Action::SEND}, {"ATGPS\r", nullptr, 500, 1, Action::SEND},

      {"", "2: asking between listening", 4000, 2, Action::RESET},
      {"ATE0\r", nullptr, 300, 2, Action::SEND}, {"ATH1\r", nullptr, 300, 2, Action::SEND}, {"", nullptr, 300, 2, Action::BUS},
      {"ATCF 0\r", nullptr, 100, 2, Action::SEND}, {"ATCM 0\r", nullptr, 100, 2, Action::SEND},
      {"ATM1\r", "2: listening", 5000, 2, Action::SEND},
      {"ATM0\r", "2: 0101", 100, 2, Action::SEND}, {"", nullptr, 100, 2, Action::ASK_ID}, {"", nullptr, 100, 2, Action::ASK_MASK},
      {"0101\r", nullptr, 600, 2, Action::SEND},
      {"ATCF 0\r", nullptr, 100, 2, Action::SEND}, {"ATCM 0\r", nullptr, 100, 2, Action::SEND},
      {"ATM1\r", "2: listening", 10000, 2, Action::SEND},
      {"ATM0\r", "2: 03", 100, 2, Action::SEND}, {"", nullptr, 100, 2, Action::ASK_ID}, {"", nullptr, 100, 2, Action::ASK_MASK},
      {"03\r", nullptr, 600, 2, Action::SEND},
      {"ATCF 0\r", nullptr, 100, 2, Action::SEND}, {"ATCM 0\r", nullptr, 100, 2, Action::SEND},
      {"ATM1\r", "2: listening", 10000, 2, Action::SEND},
      {"ATM0\r", "2: 012F", 100, 2, Action::SEND}, {"", nullptr, 100, 2, Action::ASK_ID}, {"", nullptr, 100, 2, Action::ASK_MASK},
      {"012F\r", nullptr, 600, 2, Action::SEND},
      {"ATCF 0\r", nullptr, 100, 2, Action::SEND}, {"ATCM 0\r", nullptr, 100, 2, Action::SEND},
      {"ATM1\r", "2: listening", 10000, 2, Action::SEND}, {"ATM0\r", nullptr, 500, 2, Action::SEND},

      {"", "3: its own requests, then listening", 4000, 3, Action::RESET},
      {"ATE0\r", nullptr, 300, 3, Action::SEND}, {"", nullptr, 300, 3, Action::BUS},
      {"0100\r", "3: one 0100, then 8 s without a word from us", 8000, 3, Action::SEND},
      {"ATCF 0\r", nullptr, 100, 3, Action::SEND}, {"ATCM 0\r", nullptr, 100, 3, Action::SEND},
      {"ATM1\r", "3: listening: do they stop?", 10000, 3, Action::SEND},
      {"ATM0\r", nullptr, 100, 3, Action::SEND}, {"", nullptr, 100, 3, Action::ASK_ID},
      {"", "3: listening off: do they come back?", 8000, 3, Action::ASK_MASK},

      {"", "4: ATZ", 4000, 4, Action::RESET}, {"ATE0\r", nullptr, 300, 4, Action::SEND}, {"", nullptr, 300, 4, Action::BUS},
      {"0100\r", nullptr, 5000, 4, Action::SEND}, {"ATZ\r", "4: do they stop?", 8000, 4, Action::SEND},

      {"", "5: ATSP", 4000, 5, Action::RESET}, {"ATE0\r", nullptr, 300, 5, Action::SEND}, {"", nullptr, 300, 5, Action::BUS},
      {"0100\r", nullptr, 5000, 5, Action::SEND}, {"", "5: do they stop?", 8000, 5, Action::BUS},

      {"", "6: ATPC", 4000, 6, Action::RESET}, {"ATE0\r", nullptr, 300, 6, Action::SEND}, {"", nullptr, 300, 6, Action::BUS},
      {"0100\r", nullptr, 5000, 6, Action::SEND}, {"ATPC\r", "6: do they stop?", 8000, 6, Action::SEND},
  };
  // clang-format on
  static constexpr size_t STEP_COUNT = sizeof(STEPS) / sizeof(STEPS[0]);

  size_t step_{0};
  uint32_t next_{0};
  uint32_t sent_at_{0};
  uint32_t frames_{0};
  uint32_t last_frame_{0};
  size_t ids_n_{0};
  uint32_t ids_[MAX_IDS]{};
  bool done_{false};
  bool answered_{true};
  bool resetting_{false};
  uint8_t last_part_;
};

}  // namespace obdbench
