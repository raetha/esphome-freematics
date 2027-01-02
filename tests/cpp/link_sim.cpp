// Runs freematics_link itself against a co-processor and a car that behave as
// the logs of December 2026 showed (docs/vehicle-data.md): it needs a moment
// after a reset, sends "0100" by itself every 1.5 s from the first request until
// its reset, and passes on every module's answer only to the first request
// after a reset, with the filter set beforehand. Driven by tests/test_link_sim.py:
//   link_sim <volvo|subaru> <seconds> [stubborn] [restarted] [opening] [from20|from40|slow] [slows] [off] [quiet]
// opening: each start's first request goes out on its own, and the bus stays quiet after it;
// from20, from40: and only at that many km/h (the car does 29), slow: only from 5 to 20;
// slows: it stands still from 320 s to 340 s, then does 15 km/h until 360 s; off: switched off from 310 s to 330 s;
// restarted: the car is off from 150 s to 180 s;
// stubborn: that first request brings nothing; quiet: no log, the summary only.
#include <algorithm>
#include <deque>
#include <string>
#include <vector>

#include "esphome/components/freematics_link/freematics_link.h"

uint32_t g_now = 0;
bool g_log = true;
namespace esphome {
Application App;
static ESPPreferences preferences;
ESPPreferences *global_preferences = &preferences;
}  // namespace esphome
using namespace esphome;

class Coprocessor final : public uart::UARTComponent, public GPIOPin {
 public:
  bool volvo;
  bool stubborn{false};
  bool car_on{true};
  const char *speed{"C8,0F"};  // 29 km/h
  uint32_t requests{0}, own_requests{0}, resets{0}, asked_while_listening{0};
  std::vector<std::string> asked;

  explicit Coprocessor(bool volvo) : volvo(volvo) {}
  void setup() override {}
  void digital_write(bool high) override {
    if (!high && this->up_) {
      this->resets++;
      this->out_.clear();
      this->echo_ = true;
      this->headers_ = this->listening_ = this->listened_ = this->filter_set_ = this->own_ = false;
      this->requests_since_reset_ = 0;
      this->first_ati_ = true;
    }
    if (high && !this->up_)
      this->ready_at_ = g_now + 900;
    this->up_ = high;
  }
  size_t available() override {
    return std::count_if(this->out_.begin(), this->out_.end(), [](const Byte &b) { return b.at <= g_now; });
  }
  bool read_byte(uint8_t *data) override {
    if (this->out_.empty() || this->out_.front().at > g_now)
      return false;
    *data = static_cast<uint8_t>(this->out_.front().c);
    this->out_.pop_front();
    return true;
  }
  void write_str(const char *text) override {
    std::string cmd(text);
    cmd.pop_back();
    if (!this->up_ || g_now < this->ready_at_)
      return;
    if (this->echo_)
      this->say_(cmd + "\r", 1);
    if (cmd == "ATI") {
      if (this->first_ati_) {
        this->first_ati_ = false;
        this->out_.clear();
        this->say_(std::string("\0\xFE", 2), 2);
        return;
      }
      this->say_("OBD2USART V1.4\r\r>", 3);
    } else if (cmd == "ATRV") {
      this->say_("13.41V\r\r>", 3);
    } else if (cmd == "ATGPS") {
      this->say_("$GNIFO,251226,18300500,40712776,-74005974,1234,0,0,9,90\r\r>", 14);
    } else if (cmd[0] == 'A') {
      if (cmd == "ATE0")
        this->echo_ = false;
      if (cmd == "ATH1" || cmd == "ATH0" || cmd == "ATZ")
        this->headers_ = cmd == "ATH1";
      if (cmd == "ATM1")
        this->listening_ = this->listened_ = true;
      if (cmd == "ATM0")
        this->listening_ = false;
      if (cmd == (this->volvo ? "ATCF 18DAF100" : "ATCF 7E8"))
        this->filter_set_ = this->listened_ && this->requests_since_reset_ == 0;
      this->say_(cmd == "ATZ" ? "ELM327 v1.5\r\r>" : "OK\r\r>", 5);
    } else {
      this->request_(cmd);
    }
  }
  void tick() {
    if (!this->up_ || g_now < this->ready_at_)
      return;
    if (this->own_ && g_now - this->own_at_ >= 1500) {
      this->own_at_ = g_now;
      this->own_requests++;
    }
    if (this->listening_ && this->volvo && this->car_on && g_now % 70 == 0) {
      this->say_(std::string("$MON,1F,FF,01,20,08,E1,8E,E2,02,12,") + this->speed +
                     ",00,1F,FF,01,48,08,00,00,00,00,00,07,91,00\r\n",
                 0);
      static const char *const VIN[] = {"01,59,56,34,54,45,53,54", "02,30,30,30,30,30,31,32",
                                        "03,33,34,35,00,00,00,00"};
      this->say_(std::string("$MON,1F,FF,03,00,08,") + VIN[g_now / 70 % 3] + "\r\n", 0);
    }
  }

 protected:
  struct Byte {
    uint32_t at;
    char c;
  };
  void say_(const std::string &text, uint32_t after) {
    const uint32_t at = std::max(g_now + after, this->out_.empty() ? 0 : this->out_.back().at);
    for (char c : text)
      this->out_.push_back({at, c});
  }
  void request_(const std::string &cmd) {
    this->requests++;
    this->asked.push_back(cmd);
    if (this->listening_)
      this->asked_while_listening++;
    const bool all = this->filter_set_ && this->requests_since_reset_++ == 0 && !this->stubborn;
    const bool nothing = this->filter_set_ && !all;
    this->requests_since_reset_++;
    this->own_ = true;
    this->own_at_ = g_now;
    std::string out;
    if (!nothing && (cmd.size() == 2 || cmd == "0101")) {
      const std::string service(1, static_cast<char>(cmd[0] + 4));
      const std::vector<std::string> ids =
          this->volvo ? (all ? std::vector<std::string>{"11", "14", "30", "CB", "10", "18", "CA", "2A"}
                             : std::vector<std::string>{"11", "10"})
                      : std::vector<std::string>{"7E8", "7E9"};
      for (const auto &id : ids) {
        const bool fault = this->volvo ? id == "CB" && cmd == "03" : id == "7E8";
        std::string data = service + cmd.substr(1) + (fault ? (this->volvo ? " 01 C1 00 " : " 01 24 04 ") : " 00 ");
        if (cmd == "0101")
          data = fault ? "41 01 81 07 E5 00 " : "41 01 00 07 E5 00 ";
        const char length = static_cast<char>('0' + data.size() / 3);
        out += (this->headers_ ? (this->volvo ? "18DAF1" : "") + id + " 0" + length + " " : "") + data + "\r";
      }
    } else if (!nothing && cmd == "0100") {
      out = "41 00 BE 3F AC 13 \r";
    } else if (!nothing && cmd.size() == 4 && cmd[3] == '0') {
      out = "41 " + cmd.substr(2) + " FF FF FF FF \r";
    } else if (!nothing && cmd == "0142") {
      out = "41 42 34 BC \r";
    } else if (!nothing && cmd == "012F") {
      out = "41 2F 54 \r";
    } else if (!nothing && cmd == "0146") {
      out = "41 46 35 \r";
    } else if (!nothing && cmd == "01A6") {
      out = "41 A6 00 05 DB 6F \r";
    } else if (!nothing && cmd == "0902") {
      out = "014\r0: 49 02 01 59 56 34 \r1: 54 45 53 54 30 30 30 \r2: 30 30 31 32 33 34 35 \r";
    }
    this->say_((out.empty() ? "NO DATA\r" : out) + "\r>", 80);
  }

  std::deque<Byte> out_;
  uint32_t ready_at_{0}, own_at_{0}, requests_since_reset_{0};
  bool up_{true}, echo_{true}, headers_{false}, listening_{false}, listened_{false}, filter_set_{false}, own_{false};
  bool first_ati_{true};
};

int main(int argc, char **argv) {
  const std::vector<std::string> args(argv + 1, argv + argc);
  const auto has = [&args](const char *word) { return std::find(args.begin(), args.end(), word) != args.end(); };
  const bool volvo = args.at(0) == "volvo";
  const uint32_t end = std::stoul(args.at(1)) * 1000;
  g_log = !has("quiet");

  Coprocessor coprocessor(volvo);
  coprocessor.stubborn = has("stubborn");
  freematics_link::FreematicsLink link;
  link.set_uart_parent(&coprocessor);
  link.set_reset_pin(&coprocessor);
  sensor::Sensor volts, fuel, outside, battery, odometer, faults;
  binary_sensor::BinarySensor light;
  text_sensor::TextSensor vin, stored, pending, permanent;
  link.set_obd_voltage(&volts, 9.0f, 13.2f);
  link.set_corrected_voltage(&volts);
  link.set_fuel_level_sensor(&fuel);
  link.set_outside_temperature_sensor(&outside);
  link.set_hybrid_ev_battery_sensor(&battery);
  link.set_odometer_sensor(&odometer);
  link.set_fault_count_sensor(&faults);
  link.set_check_engine_binary_sensor(&light);
  link.set_vin_text_sensor(&vin);
  link.set_fault_codes_text_sensor(&stored);
  link.set_pending_fault_codes_text_sensor(&pending);
  link.set_permanent_fault_codes_text_sensor(&permanent);
#ifdef USE_FREEMATICS_LISTEN
  // As packages/cars/volvo-xc60-recharge-2023.yaml has it
  using ::freematics::ListenValue;
  link.set_car_on_id(0x1FFF0120);
  link.set_vin_id(0x1FFF0300);
  link.set_listen_signal(ListenValue::LISTEN_VALUE_SPEED, {0x1FFF0120, 0xFFFFFFFF, 0.0140625f, -691.2f, 10, 5, 2});
  link.set_listen_signal(ListenValue::LISTEN_VALUE_ODOMETER, {0x1FFF0120, 0x0FFFFF, 1, 0, 1, 0, 3});
  link.set_listen_signal(ListenValue::LISTEN_VALUE_BATTERY, {0x1FFF0148, 0x03FF, 0.1f, 0, 1, 5, 2});
#endif
  link.set_obd_opening(has("opening"));
  link.set_obd_opening_speed(has("from20") ? 20 : has("from40") ? 40 : has("slow") ? 5 : 0, has("slow") ? 20 : 0);
  link.setup();
  volts.publish_state(13.5f);
  link.listen(true);

  // A reading 200 s after the car came on, and one more 100 s later
  for (; g_now < end; g_now += 10) {
    coprocessor.car_on =
        !(has("restarted") && g_now >= 150000 && g_now < 180000) && !(has("off") && g_now >= 310000 && g_now < 330000);
    coprocessor.speed = !has("slows") || g_now < 320000 || g_now >= 360000 ? "C8,0F"
                        : g_now < 340000                                   ? "C0,00"
                                                                           : "C4,2B";
    coprocessor.tick();
    if (g_now == 200000 || g_now == 300000 || (g_now == 400000 && has("opening")))
      std::printf("read %d\n", link.obd_read(g_now == 200000));
    if (has("opening") && g_now == 240000)  // too soon after the opening request
      std::printf("early %d\n", link.obd_read() || link.obd_check());
    if (g_now == 299990) {
      std::printf("before");
      for (const auto &cmd : coprocessor.asked)
        std::printf(" %s", cmd.c_str());
      std::printf("\nown_before %u\nresets_before %u\n", coprocessor.own_requests, coprocessor.resets);
    }
    link.loop();
  }
  std::printf("asked");
  for (const auto &cmd : coprocessor.asked)
    std::printf(" %s", cmd.c_str());
  std::printf("\nown %u\nresets %u\nwhile listening %u\n", coprocessor.own_requests, coprocessor.resets,
              coprocessor.asked_while_listening);
  std::printf("vin %s\nodometer %.0f\nbattery %.0f\nfuel %.0f\noutside %.0f\n", vin.state.c_str(), odometer.state,
              battery.state, fuel.state, outside.state);
  std::printf("stored %s\npending %s\npermanent %s\nfaults %.0f\nlight %d\n", stored.state.c_str(),
              pending.state.c_str(), permanent.state.c_str(), faults.state, light.state);
  std::printf("speed %.0f\non %d\n", link.car_speed_kmh(), link.car_on());
  return 0;
}
