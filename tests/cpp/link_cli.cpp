// Host harness for components/freematics_link/link_parse.h, driven by
// tests/test_freematics_link.py: one command per line, one result per line.
//   gnifo <reply>    -> "none" or date time epoch lat lon alt kmh course sats hdop
//   take <reply>     -> "taken" or "refused": the fix, after the ones taken before
//   number <reply>   -> the first number, or "nan"
//   version <reply>  -> the version (14 for 1.4), 0 if unknown
//   end <reply>      -> length before "\r>", or -1
//   devid <mac>      -> the Freematics device ID for a MAC address (aa:bb:cc:dd:ee:ff)
//   obd <reply>      -> "data", "no data" or "error", then each message in hex after a "|"
//   modules <reply>  -> each module's answer with headers on, "<id>=<hex>", or "none"
//   heardvin         -> the VIN heard, or "none"
//   vinid <id>       -> nothing
//   pid <hex> <reply>      -> the PID's data bytes in hex, or "none"
//   supported <hex> <reply> -> the list's bits in hex, or "none"
//   status <reply>   -> "<mil 0/1> <count>", or "none"
//   codes <svc> <reply>    -> the fault codes, space-separated
//   vin <reply>      -> the VIN, or "none"
//   signal <speed|odometer|battery> <id> <mask> <multiply> <offset> <max_step> <byte> <length>  -> nothing
//   caron <id>       -> nothing; both set up what "heard" listens for
//   listen <ms> <0|1>  -> nothing; listening begins or ends
//   heard <ms> [<id> <byte>...]  -> after the frame, if any: unknown, on or off, then speed, odometer and battery
// In <reply>, "\r" and "\n" are written as the two characters backslash-r / backslash-n.
#include <cmath>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>

#include "link_parse.h"
#include "listen.h"
#include "obd_parse.h"

using namespace freematics;

static std::string unescape(const std::string &in) {
  std::string out;
  for (size_t i = 0; i < in.size(); i++) {
    if (in[i] == '\\' && i + 1 < in.size() && (in[i + 1] == 'r' || in[i + 1] == 'n')) {
      out += in[i + 1] == 'r' ? '\r' : '\n';
      i++;
    } else {
      out += in[i];
    }
  }
  return out;
}

int main() {
  CarListener listener;
  std::optional<Fix> last, jumped;
  std::string line;
  while (std::getline(std::cin, line)) {
    size_t sp = line.find(' ');
    std::string cmd = line.substr(0, sp);
    std::string arg = sp == std::string::npos ? "" : unescape(line.substr(sp + 1));
    if (cmd == "gnifo") {
      Fix f{};
      if (parse_gnifo(arg.c_str(), &f)) {
        std::printf("%u %u %u %.6f %.6f %.2f %.2f %.2f %u %u\n", f.date, f.time, f.epoch, f.latitude, f.longitude,
                    f.altitude_m, f.speed_kmh, f.course_deg, f.satellites, f.hdop);
      } else {
        std::printf("none\n");
      }
    } else if (cmd == "take") {
      Fix f{};
      const bool taken = parse_gnifo(arg.c_str(), &f) && (!last.has_value() || accept_fix(*last, &jumped, f));
      if (taken)
        last = f;
      std::printf("%s\n", taken ? "taken" : "refused");
    } else if (cmd == "signal") {
      std::istringstream in(arg);
      std::string what;
      ListenSignal s{};
      unsigned byte, length;
      in >> what >> s.id >> s.mask >> s.multiply >> s.offset >> s.max_step >> byte >> length;
      s.byte = static_cast<uint8_t>(byte);
      s.length = static_cast<uint8_t>(length);
      listener.set_signal(what == "speed"      ? ListenValue::LISTEN_VALUE_SPEED
                          : what == "odometer" ? ListenValue::LISTEN_VALUE_ODOMETER
                          : what == "engine"   ? ListenValue::LISTEN_VALUE_ENGINE
                                               : ListenValue::LISTEN_VALUE_BATTERY,
                          s);
    } else if (cmd == "engine") {
      std::printf("%.0f\n", listener.value(ListenValue::LISTEN_VALUE_ENGINE));
    } else if (cmd == "vinid") {
      listener.set_vin_id(static_cast<uint32_t>(std::stoul(arg)));
    } else if (cmd == "heardvin") {
      std::printf("%s\n", listener.vin() != nullptr ? listener.vin() : "none");
    } else if (cmd == "modules") {
      ObdMessages msgs{};
      if (!parse_obd_modules(arg.c_str(), &msgs))
        std::printf("none");
      for (uint8_t i = 0; i < msgs.count; i++) {
        std::printf("%s%X=", i == 0 ? "" : " ", static_cast<unsigned>(msgs.id[i]));
        for (uint8_t k = 0; k < msgs.len[i]; k++)
          std::printf("%02X", msgs.data[i][k]);
      }
      uint16_t codes[8];
      const uint8_t n = obd_fault_codes(msgs, 0x03, codes, 8);
      for (uint8_t k = 0; k < n; k++) {
        char text[6];
        obd_code_text(codes[k], text);
        std::printf(" %s", text);
      }
      std::printf("\n");
    } else if (cmd == "caron") {
      listener.set_car_on_id(static_cast<uint32_t>(std::stoul(arg)));
    } else if (cmd == "listen") {
      unsigned ms, on;
      std::istringstream(arg) >> ms >> on;
      on != 0 ? listener.start(ms) : listener.stop();
    } else if (cmd == "heard") {
      std::istringstream in(arg);
      uint32_t ms, id = 0;
      in >> ms >> std::hex >> id;
      uint8_t data[8]{}, length = 0;
      for (unsigned b; length < 8 && in >> b;)
        data[length++] = static_cast<uint8_t>(b);
      if (length != 0)
        listener.on_frame(id, data, length, ms);
      static const char *const STATES[] = {"unknown", "on", "off"};
      std::printf("%s %.1f %.1f %.1f\n", STATES[static_cast<int>(listener.state(ms))], listener.speed_kmh(ms),
                  listener.value(ListenValue::LISTEN_VALUE_ODOMETER),
                  listener.value(ListenValue::LISTEN_VALUE_BATTERY));
    } else if (cmd == "number") {
      float v = parse_number(arg.c_str());
      if (std::isnan(v)) {
        std::printf("nan\n");
      } else {
        std::printf("%.2f\n", v);
      }
    } else if (cmd == "version") {
      std::printf("%d\n", parse_version(arg.c_str()));
    } else if (cmd == "fuel") {
      FuelSmoother f;
      std::string rest = arg;
      std::string out;
      size_t pos = 0;
      while (pos < rest.size()) {
        size_t end = rest.find(' ', pos);
        if (end == std::string::npos)
          end = rest.size();
        out += (out.empty() ? "" : " ") +
               std::to_string(f.add(static_cast<uint8_t>(std::stoi(rest.substr(pos, end - pos)))));
        pos = end + 1;
      }
      std::printf("%s\n", out.c_str());
    } else if (cmd == "obd" || cmd == "pid" || cmd == "supported" || cmd == "status" || cmd == "codes" ||
               cmd == "vin") {
      unsigned num = 0;
      if (cmd == "pid" || cmd == "supported" || cmd == "codes") {
        size_t sp2 = arg.find(' ');
        num = static_cast<unsigned>(std::stoul(arg.substr(0, sp2), nullptr, 16));
        arg = sp2 == std::string::npos ? "" : arg.substr(sp2 + 1);
      }
      ObdMessages msgs{};
      ObdReply kind = parse_obd_reply(arg.c_str(), &msgs);
      if (cmd == "obd") {
        std::printf("%s", kind == ObdReply::OBD_REPLY_DATA      ? "data"
                          : kind == ObdReply::OBD_REPLY_NO_DATA ? "no data"
                                                                : "error");
        for (int m = 0; m < msgs.count; m++) {
          std::printf(" |");
          for (int b = 0; b < msgs.len[m]; b++)
            std::printf(" %02X", msgs.data[m][b]);
        }
        std::printf("\n");
      } else if (cmd == "pid") {
        uint8_t len = 0;
        const uint8_t *d = obd_pid_data(msgs, static_cast<uint8_t>(num), &len);
        if (d == nullptr) {
          std::printf("none\n");
        } else {
          for (int b = 0; b < len; b++)
            std::printf(b == 0 ? "%02X" : " %02X", d[b]);
          std::printf("\n");
        }
      } else if (cmd == "supported") {
        uint32_t bits = 0;
        if (obd_supported(msgs, static_cast<uint8_t>(num), &bits)) {
          std::printf("%08X\n", bits);
        } else {
          std::printf("none\n");
        }
      } else if (cmd == "status") {
        bool mil = false;
        uint8_t count = 0;
        if (obd_status(msgs, &mil, &count)) {
          std::printf("%d %u\n", mil ? 1 : 0, count);
        } else {
          std::printf("none\n");
        }
      } else if (cmd == "codes") {
        uint16_t codes[8];
        uint8_t n = obd_fault_codes(msgs, static_cast<uint8_t>(num), codes, 8);
        for (int k = 0; k < n; k++) {
          char text[6];
          obd_code_text(codes[k], text);
          std::printf(k == 0 ? "%s" : " %s", text);
        }
        std::printf("\n");
      } else {
        char vin[18];
        std::printf("%s\n", obd_vin(msgs, vin) ? vin : "none");
      }
    } else if (cmd == "devid") {
      uint8_t mac[6];
      for (int i = 0; i < 6; i++)
        mac[i] = static_cast<uint8_t>(std::stoul(arg.substr(3 * i, 2), nullptr, 16));
      char id[9];
      freematics_device_id(mac, id);
      std::printf("%s\n", id);
    } else if (cmd == "end") {
      std::printf("%d\n", reply_end(arg.c_str(), arg.size()));
    }
  }
  return 0;
}
