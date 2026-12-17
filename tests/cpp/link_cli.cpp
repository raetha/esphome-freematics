// Host harness for components/freematics_link/link_parse.h, driven by
// tests/test_freematics_link.py: one command per line, one result per line.
//   gnifo <reply>    -> "none" or date time epoch lat lon alt kmh course sats hdop
//   number <reply>   -> the first number, or "nan"
//   version <reply>  -> the version (14 for 1.4), 0 if unknown
//   end <reply>      -> length before "\r>", or -1
//   devid <mac>      -> the Freematics device ID for a MAC address (aa:bb:cc:dd:ee:ff)
//   obd <reply>      -> "data", "no data" or "error", then each message in hex after a "|"
//   pid <hex> <reply>      -> the PID's data bytes in hex, or "none"
//   supported <hex> <reply> -> the list's bits in hex, or "none"
//   status <reply>   -> "<mil 0/1> <count>", or "none"
//   codes <svc> <reply>    -> the fault codes, space-separated
//   vin <reply>      -> the VIN, or "none"
//   make <vin>       -> "volvo" or "other"
//   uds <reply>      -> "<modules> <refused> <last refusal hex>", then "|<CAN ID> <code>-<failure type> <status>" each
// In <reply>, "\r" and "\n" are written as the two characters backslash-r / backslash-n.
#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>

#include "link_parse.h"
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
    } else if (cmd == "number") {
      float v = parse_number(arg.c_str());
      if (std::isnan(v)) {
        std::printf("nan\n");
      } else {
        std::printf("%.2f\n", v);
      }
    } else if (cmd == "version") {
      std::printf("%d\n", parse_version(arg.c_str()));
    } else if (cmd == "make") {
      std::printf("%s\n", obd_make(arg.c_str()) == ObdMake::OBD_MAKE_VOLVO ? "volvo" : "other");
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
    } else if (cmd == "modules") {
      uint8_t out[3];
      uint8_t n = uds_module_addresses(arg.c_str(), out, 3);
      for (uint8_t k = 0; k < n; k++)
        std::printf("%s%02X", k == 0 ? "" : " ", out[k]);
      std::printf("\n");
    } else if (cmd == "uds") {
      UdsCodes u;
      parse_uds_codes(arg.c_str(), &u);
      std::printf("%u %u %02X", u.modules, u.negative, u.last_refusal);
      for (uint8_t k = 0; k < u.count; k++) {
        char text[6];
        obd_code_text(u.codes[k].code, text);
        std::printf("|%X %s-%02X %02X", static_cast<unsigned>(u.codes[k].can_id), text, u.codes[k].failure_type,
                    u.codes[k].status);
      }
      std::printf("\n");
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
