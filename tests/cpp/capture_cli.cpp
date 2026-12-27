// Drives components/obd_bench/capture.h for tests/test_car_capture.py: one drive
// away from home and back, against a made-up co-processor and car.
//
//   capture_cli <29|11|quiet> <seconds> [restless]
//
// The car stands still from 200 s to 420 s (restless: it drives off again after
// 90 s, each time), 10 km from home, then drives home at about 60 km/h from 900 s.
// It broadcasts its VIN in the Volvo's way, and its speed.
// Log lines are printed as "<ms> <text>", the requests as "<ms> >>> <request>".

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>

#include "capture.h"

namespace {

constexpr float HOME_LAT = 10.0f, HOME_LON = 20.0f;
constexpr char VIN[] = "WXA4H6BR5P1789352";

class FakeCar final : public obdbench::Host {
 public:
  bool wide{true};  // 29-bit IDs
  bool quiet{false};
  bool restless{false};
  uint32_t now{0};
  std::deque<char> out;

  float km() const { return this->now < 900000 ? 10.0f : 10.0f - (this->now - 900000) / 60000.0f; }
  float speed() const {
    if (this->now >= 200000 && this->now < 420000)
      return this->restless && this->now % 100000 > 90000 ? 40.0f : 0.0f;
    return 60.0f + 30.0f * std::sin(this->now / 40000.0f);
  }

  void hold_reset(bool held) override {
    this->held_ = held;
    this->monitoring_ = this->headers_ = false;
    this->bus_ = 0;
    this->out.clear();
  }
  void log(const char *text) override { printf("%u %s\n", static_cast<unsigned>(this->now), text); }
  void write(const char *command) override {
    if (this->held_)
      return;
    const std::string c(command, strcspn(command, "\r"));
    if (c == "ATM1" || c == "ATM0") {
      this->monitoring_ = c == "ATM1";
    } else if (c == "ATH1" || c == "ATH0") {
      this->headers_ = c == "ATH1";
    } else if (c.rfind("ATSP", 0) == 0) {
      this->bus_ = c[4] - '0';
    } else if (c == "ATGPS") {
      char line[120];
      snprintf(line, sizeof(line), "$GNIFO,271226,12000000,%d,%d,1000,%d,0,9,90\r\n>",
               static_cast<int>((HOME_LAT + this->km() / 111.2f) * 1e6f), static_cast<int>(HOME_LON * 1e6f),
               static_cast<int>(this->speed() / 1.852f * 100));
      this->put_(line);
      return;
    } else if (c.rfind("AT", 0) != 0) {
      this->answer_(c);
      return;
    }
    this->put_("OK\r\n>");
  }
  void run() {
    if (!this->monitoring_ || this->quiet || this->bus_ != (this->wide ? 7 : 6) || this->now % 100 != 0)
      return;
    const uint32_t part = this->now / 100 % 3;
    char data[8] = {static_cast<char>(part + 1)};
    memcpy(data + 1, VIN + 7 * part, part == 2 ? 3 : 7);
    this->frame_(this->wide ? 0x1FFF0300 : 0x300, data);
    const uint32_t speed = static_cast<uint32_t>(this->speed() * 100);
    const char values[8] = {static_cast<char>(speed >> 8), static_cast<char>(speed), 0, 0, 0, 0, 0, 1};
    this->frame_(this->wide ? 0x1FFF0120 : 0x120, values);
  }

 private:
  void put_(const char *text) { this->out.insert(this->out.end(), text, text + strlen(text)); }
  void frame_(uint32_t id, const char *data) {
    char line[64];
    int n = this->wide ? snprintf(line, sizeof(line), "$MON,%02X,%02X,%02X,%02X,08", id >> 24, id >> 16 & 0xFF,
                                  id >> 8 & 0xFF, id & 0xFF)
                       : snprintf(line, sizeof(line), "$MON,%02X,%02X,08", id >> 8, id & 0xFF);
    for (int i = 0; i < 8; i++)
      n += snprintf(line + n, sizeof(line) - n, ",%02X", static_cast<uint8_t>(data[i]));
    snprintf(line + n, sizeof(line) - n, "\r\n");
    this->put_(line);
  }
  void answer_(const std::string &c) {
    printf("%u >>> %s\n", static_cast<unsigned>(this->now), c.c_str());
    if (this->bus_ != (this->wide ? 7 : 6)) {
      this->put_("NO DATA\r\n>");
      return;
    }
    if (this->headers_) {
      const char *a = this->wide ? "18DAF110" : "7E8", *b = this->wide ? "18DAF1CB" : "7E9";
      char text[120];
      if (c == "0100") {
        snprintf(text, sizeof(text), "%s 06 41 00 80 18 00 01\r%s 06 41 00 80 00 00 01\r\n>", a, b);
      } else {
        snprintf(text, sizeof(text), "%s 02 43 00\r%s 04 43 01 C1 00\r\n>", a, b);
      }
      this->put_(text);
    } else if (c == "0902") {
      this->put_("014\r0: 49 02 01 57 58 41\r1: 34 48 36 42 52 35 50\r2: 31 37 38 39 33 35 32\r\n>");
    } else if (c == "0120") {
      this->put_("41 20 00 02 00 00\r\n>");  // 012F
    } else if (c == "010C") {
      this->put_("41 0C 1A F8\r41 0C 1A F0\r\n>");
    } else {
      this->put_(("41 " + c.substr(2) + " 50\r\n>").c_str());
    }
  }
  int bus_{0};
  bool held_{false};
  bool monitoring_{false};
  bool headers_{false};
};

}  // namespace

int main(int argc, char **argv) {
  if (argc < 3)
    return 2;
  FakeCar car;
  car.wide = strcmp(argv[1], "11") != 0;
  car.quiet = strcmp(argv[1], "quiet") == 0;
  car.restless = argc > 3 && strcmp(argv[3], "restless") == 0;
  obdbench::Capture capture(&car, 5000);
  ::freematics::Fix fix{};
  fix.latitude = HOME_LAT + car.km() / 111.2f;
  fix.longitude = HOME_LON;
  fix.speed_kmh = 60;
  capture.set_home(HOME_LAT, HOME_LON, fix, 0);
  capture.begin(0);
  const uint32_t until = static_cast<uint32_t>(atoi(argv[2])) * 1000;
  uint32_t moving_since = 0;
  for (; car.now < until && !capture.done() && !capture.near_home(); car.now += 20) {
    car.run();
    for (; !car.out.empty(); car.out.pop_front())
      capture.feed(static_cast<uint8_t>(car.out.front()), car.now);
    if (car.speed() == 0)
      moving_since = car.now;
    capture.set_driving(car.now - moving_since > 5000);
    capture.tick(car.now);
  }
  printf("end %u %s %s\n", static_cast<unsigned>(car.now), capture.complete() ? "complete" : "incomplete",
         capture.near_home() ? "near_home" : "away");
  return 0;
}
