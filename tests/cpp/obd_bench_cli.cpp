// Drives components/obd_bench/bench.h for tests/test_obd_bench.py.
//
//   obd_bench_cli parse <id bytes>      lines on stdin: each frame as "<id> <data>", then "ok" or "damaged"
//   obd_bench_cli ask [silent] [moving] [driving]
//                                       a whole listen_and_ask run against a made-up co-processor;
//                                       silent: it stops answering at "03" until its reset;
//                                       moving: the car broadcasts a speed;
//                                       driving: only the parts for a drive
//   obd_bench_cli listen <seconds>      a listener against the same co-processor
//
// Log lines are printed as "<ms> <text>".

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>

#include "bench.h"

namespace {

class FakeCoprocessor final : public obdbench::Host {
 public:
  void write(const char *command) override {
    if (this->held_ || this->silent_)
      return;
    std::string c(command, strcspn(command, "\r"));
    if (c == "ATM1") {
      this->monitoring_ = this->filtered_;  // hands over nothing until a filter is set
    } else if (c == "ATM0") {
      this->monitoring_ = false;
    } else if (c.rfind("ATCM", 0) == 0) {
      this->filtered_ = true;
    } else if (c == "03" && this->goes_silent) {
      this->silent_ = true;
      return;
    }
    this->put_(c == "ATGPS" ? "$GNIFO,1,2,3\r\n>" : c == "ATRV" ? "13.5V\r\n>" : "OK\r\n>");
  }
  void hold_reset(bool held) override {
    this->held_ = held;
    this->silent_ = this->monitoring_ = this->filtered_ = false;
    this->out.clear();
  }
  void log(const char *text) override { printf("%u %s\n", static_cast<unsigned>(this->now), text); }
  void run() {
    if (this->monitoring_ && this->now % 100 == 0) {
      this->put_(this->moving ? "$MON,1F,FF,01,20,08,E1,8E,CA,02,1E,C8,00,00"
                              : "$MON,1F,FF,01,20,08,E1,8E,CA,02,00,C0,00,00");
      this->put_(",1F,FF,03,00,08,01,41,42,43,44,45,46,47\r\n");
    }
  }

  std::deque<char> out;
  uint32_t now{0};
  bool goes_silent{false};
  bool moving{false};

 private:
  void put_(const char *text) { this->out.insert(this->out.end(), text, text + strlen(text)); }
  bool held_{false};
  bool silent_{false};
  bool monitoring_{false};
  bool filtered_{false};
};

void drive(FakeCoprocessor &co, obdbench::Bench &bench, uint32_t until) {
  bench.begin(0);
  for (; co.now < until && !bench.done() && !bench.car_moving(); co.now += 20) {
    co.run();
    for (; !co.out.empty(); co.out.pop_front())
      bench.feed(static_cast<uint8_t>(co.out.front()), co.now);
    bench.tick(co.now);
  }
  printf("end %u %s\n", static_cast<unsigned>(co.now),
         bench.done()         ? "done"
         : bench.car_moving() ? "moving"
                              : "running");
}

}  // namespace

int main(int argc, char **argv) {
  if (argc >= 3 && strcmp(argv[1], "parse") == 0) {
    char line[1024];
    while (fgets(line, sizeof(line), stdin) != nullptr) {
      line[strcspn(line, "\n")] = '\0';
      bool ok = obdbench::parse_mon_line(line, strlen(line), static_cast<uint8_t>(atoi(argv[2])),
                                         [](uint32_t id, const uint8_t *data, uint8_t length) {
                                           printf("%X", static_cast<unsigned>(id));
                                           for (uint8_t i = 0; i < length; i++)
                                             printf(" %02X", data[i]);
                                           printf("\n");
                                         });
      printf(ok ? "ok\n" : "damaged\n");
    }
    return 0;
  }
  FakeCoprocessor co;
  if (argc >= 2 && strcmp(argv[1], "ask") == 0) {
    uint8_t last_part = obdbench::ListenAndAsk::LAST_PART;
    for (int i = 2; i < argc; i++) {
      if (strcmp(argv[i], "driving") == 0)
        last_part = obdbench::ListenAndAsk::LAST_PART_DRIVING;
      co.goes_silent |= strcmp(argv[i], "silent") == 0;
      co.moving |= strcmp(argv[i], "moving") == 0;
    }
    obdbench::ListenAndAsk bench(&co, true, last_part);
    drive(co, bench, 600000);
    return 0;
  }
  if (argc >= 3 && strcmp(argv[1], "listen") == 0) {
    obdbench::Listener bench(&co, true, 5000);
    drive(co, bench, static_cast<uint32_t>(atoi(argv[2])) * 1000);
    return 0;
  }
  return 2;
}
