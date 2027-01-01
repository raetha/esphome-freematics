// Host harness for components/tracker_uplink: encodes packets and runs the
// tracker from commands on stdin, printing results for tests/test_tracker_uplink.py.
//
//   packet <packet_id> <location_packet_id> <device_id> <n> then n lines:
//     <time> <has_location> <lat> <lon> <speed> <course> <sats> <battery_mv> <motion>
//   -> hex of the packet, in the codec last set (GH3000 until then)
//   codec <7|8|142>  -> nothing; packets after it use this codec (8: codec 8, 8E when needed; 142: 8E)
//   compact <capacity> <sequence> <base_time> <n> then n lines:
//     <kind> <time> <has_location> <lat> <lon> <speed> <course> <sats> <hdop> <battery_mv> [<altitude> if has == 2]
//   -> records added, then the hex of the batch
//   identity <model> <firmware> [<mac hex>]  -> nothing; the next compact batch carries them ("-": none)
//   extras <has_temperature> <temperature_c> <signal_dbm> <impact_dg> <next_report_min>
//   crash <crash_kmh> <rollover>   (with the next records, like extras)
//     -> nothing; every record after it (packet, compact) carries these
//   tripsum <distance_m> <max_kmh>  -> nothing; every record after it carries these trip totals
//   vehicle <fuel_pct> <ev_pct> <fault_count> <check_engine> <odometer_m>  -> nothing; every record
//     after it carries these (255, 255, 255, -1, 0: none)
//   vehicletext <vin> <codes> <pending> -> nothing; the next compact batch carries the VIN with the
//     identity and the codes on its trip stops ("-": none; "_" stands for a space; pending "~": not read)
//   base64 <hex>  -> the base64 text of those bytes
//   stream <head hex> <fill hex> <piece> -> the same text sent in pieces of <piece> bytes, as the webhook does
//   requests <answer>  -> the request bits in Home Assistant's answer ("-": empty; "|" stands for a line break)
//   offer <answer>  -> the firmware offer on its second line: "<md5>|<size>|<url>", or "none" ("|": a line break)
//   image <id>  -> nothing; the next compact batch carries the image ID with the identity
//   cellular <bytes>  -> nothing; the next compact batch carries the cellular data total
//   permanent <codes>  -> nothing; the next compact batch's stops carry the permanent codes ("-": none)
//   makecodes <codes>  -> the same, for the make's own fault codes
//   logheader <file> <offset> <size>  -> a log chunk's header, as hex
//   logfresh  -> the file byte of a fresh chunk of file 1, as hex
//   logplace <answer>  -> where a 409's answer says to go on ("none")
//   ack <hex> <location_packet_id>  -> accepted count or -1
//   ackwin <n>, then sent/ack lines (AckWindow) -> per ack, records taken or -1
//   unix <ddmmyy> <hhmmsscc>        -> Unix seconds
//   track <moving_speed> <stop_delay> <moving_interval> <turn_angle> <min_turn> <heartbeat> <n>
//     then n lines: fix <time> <speed> <course> | at <time> <speed> <course> <lat> <lon> | tick <time>
//       | weak <time> <speed> <course> (a fix from too few satellites)
//       | car <time> <0|1> (whether a trip may start; prints NONE)
//       | felt <time> <0|1> (whether the car is felt moving: creeping goes on; prints NONE)
//       | still <time> <0|1> (whether the car says it stands still, OBD; prints NONE)
//       | note <time> (something else recorded then, an impact; prints NONE)
//       | last <time> (prints the last stop's time, and "parked" when a parked record went with it)
//       | resume <time> (a trip was under way before a restart; prints NONE)
//       | resfrom <time> <last_fast> (the same, its last fast fix known; prints NONE)
//   -> one decision per line: NONE RECORD START STOP HEARTBEAT
//   wenton <now> <last_fast> <stop_delay_s>  -> 1 if a trip went on through a restart
//   startat <first_fast> <motion_start> <max_back_s>  -> when the trip began (trip_start_time)
//   totals <n> then n lines: start|fix|resume <lat> <lon> <speed> [<distance> <max> for resume]
//   -> the trip's distance (m, rounded) and top speed (km/h)
//   queue <capacity> <n> then n ops: push <time> | pop <count> | erase <index>
//   -> after each op: the record times in order, or "-" when empty, and "full" when full
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "send_timer.h"
#include "compact.h"
#include "record_queue.h"
#include "teltonika.h"
#include "tracker.h"

using namespace trackcodec;

static const char *identity_model = "";
static const char *identity_firmware = "";
static uint8_t identity_mac[6];
static bool has_identity_mac = false;
static long long g_cellular = -1;
static char g_permanent[64];
static bool g_permanent_read = false;
static Record g_extras{};
static char g_vin[32] = "";
static const char *g_image = nullptr;  // the next compact batch's image ID
static char g_codes[64] = "";
static char g_pending[64] = "";
static bool g_pending_read = false;
static Codec g_codec = CODEC_GH3000;
static LastPosition g_last;  // across packets, as the transport keeps it

static void with_extras(Record &r) {
  r.has_temperature = g_extras.has_temperature;
  r.temperature_c = g_extras.temperature_c;
  r.signal_dbm = g_extras.signal_dbm;
  r.impact_dg = g_extras.impact_dg;
  r.crash_kmh = g_extras.crash_kmh;
  r.rollover = g_extras.rollover;
  r.next_report_min = g_extras.next_report_min;
  r.has_trip_totals = g_extras.has_trip_totals;
  r.trip_distance_m = g_extras.trip_distance_m;
  r.trip_max_kmh = g_extras.trip_max_kmh;
  r.fuel_pct = g_extras.fuel_pct;
  r.ev_battery_pct = g_extras.ev_battery_pct;
  r.fault_count = g_extras.fault_count;
  r.check_engine = g_extras.check_engine;
  r.odometer_m = g_extras.odometer_m;
  r.outside_c = g_extras.outside_c;
}

int main() {
  char cmd[32];
  while (std::scanf("%31s", cmd) == 1) {
    if (!std::strcmp(cmd, "codec")) {
      unsigned c;
      std::scanf("%u", &c);
      g_codec = static_cast<Codec>(c);
      continue;
    }
    if (!std::strcmp(cmd, "promise")) {
      // promise <from> <minutes> <time> <next_report_min>: covered or not
      unsigned from, minutes, time, next;
      std::scanf("%u %u %u %u", &from, &minutes, &time, &next);
      trackcodec::ReportPromise p;
      if (minutes != 0)
        p.promise(from, static_cast<uint16_t>(minutes));
      std::printf("%s\n", p.covers(time, static_cast<uint16_t>(next)) ? "covered" : "sent");
      std::fflush(stdout);
      continue;
    }
    if (!std::strcmp(cmd, "tripsum")) {
      unsigned distance, max;
      std::scanf("%u %u", &distance, &max);
      g_extras.has_trip_totals = true;
      g_extras.trip_distance_m = distance;
      g_extras.trip_max_kmh = static_cast<uint8_t>(max);
      continue;
    }
    if (!std::strcmp(cmd, "vehicle")) {
      unsigned fuel, ev, faults, odometer;
      int mil;
      std::scanf("%u %u %u %d %u", &fuel, &ev, &faults, &mil, &odometer);
      g_extras.fuel_pct = static_cast<uint8_t>(fuel);
      g_extras.ev_battery_pct = static_cast<uint8_t>(ev);
      g_extras.fault_count = static_cast<uint8_t>(faults);
      g_extras.check_engine = static_cast<int8_t>(mil);
      g_extras.odometer_m = odometer;
      continue;
    }
    if (!std::strcmp(cmd, "outside")) {
      int celsius;
      std::scanf("%d", &celsius);
      g_extras.outside_c = static_cast<int8_t>(celsius);
      continue;
    }
    if (!std::strcmp(cmd, "vehicletext")) {
      std::scanf("%31s %63s %63s", g_vin, g_codes, g_pending);
      g_pending_read = std::strcmp(g_pending, "~") != 0;
      if (!std::strcmp(g_pending, "-"))
        g_pending[0] = '\0';
      for (char *c = g_pending; *c != '\0'; c++) {
        if (*c == '_')
          *c = ' ';
      }
      if (!std::strcmp(g_vin, "-"))
        g_vin[0] = '\0';
      if (!std::strcmp(g_codes, "-"))
        g_codes[0] = '\0';
      for (char *c = g_codes; *c != '\0'; c++) {
        if (*c == '_')
          *c = ' ';
      }
      continue;
    }
    if (!std::strcmp(cmd, "totals")) {
      int n;
      std::scanf("%d", &n);
      TripTotals totals;
      for (int i = 0; i < n; i++) {
        char what[16];
        float lat, lon, speed;
        std::scanf("%15s %f %f %f", what, &lat, &lon, &speed);
        if (!std::strcmp(what, "start")) {
          totals.start(lat, lon, speed);
        } else if (!std::strcmp(what, "resume")) {
          float distance, max;
          std::scanf("%f %f", &distance, &max);
          totals.resume(distance, max, lat, lon);
        } else {
          totals.add(lat, lon, speed);
        }
      }
      std::printf("%.0f %.0f\n", totals.distance_m(), totals.max_speed_kmh());
      continue;
    }
    if (!std::strcmp(cmd, "extras")) {
      int has, temp, signal, impact, next;
      std::scanf("%d %d %d %d %d", &has, &temp, &signal, &impact, &next);
      g_extras.has_temperature = has != 0;
      g_extras.temperature_c = static_cast<int8_t>(temp);
      g_extras.signal_dbm = static_cast<int8_t>(signal);
      g_extras.impact_dg = static_cast<uint8_t>(impact);
      g_extras.next_report_min = static_cast<uint16_t>(next);
    } else if (!std::strcmp(cmd, "crash")) {
      int kmh, rollover;
      std::scanf("%d %d", &kmh, &rollover);
      g_extras.crash_kmh = static_cast<uint8_t>(kmh);
      g_extras.rollover = rollover != 0;
    } else if (!std::strcmp(cmd, "packet")) {
      unsigned pid, lpid, n;
      char id[80];
      std::scanf("%u %u %79s %u", &pid, &lpid, id, &n);
      std::vector<Record> rs(n);
      for (auto &r : rs) {
        unsigned t, has, sats, mv;
        int motion;
        std::scanf("%u %u %f %f %f %f %u %u %d", &t, &has, &r.latitude, &r.longitude, &r.speed_kmh, &r.course_deg,
                   &sats, &mv, &motion);
        r.time = t;
        r.has_location = has != 0;
        r.satellites = sats;
        r.battery_mv = mv;
        r.motion = motion;
        with_extras(r);
        if (has == 2) {  // a location with altitude: one more field, metres
          int alt;
          std::scanf("%d", &alt);
          r.has_altitude = true;
          r.altitude_m = static_cast<int16_t>(alt);
        }
      }
      uint8_t buf[2048];
      size_t len = encode_packet(buf, sizeof(buf), pid, lpid, id, rs.data(), rs.size(), g_codec, &g_last);
      for (size_t i = 0; i < len; i++)
        std::printf("%02x", buf[i]);
      std::printf("\n");
    } else if (!std::strcmp(cmd, "requests") || !std::strcmp(cmd, "offer")) {
      char answer[256] = "";
      if (std::scanf("%255s", answer) != 1)
        answer[0] = '\0';
      for (char *c = answer; *c != '\0'; c++) {
        if (*c == '|')
          *c = '\n';
        else if (*c == '~')
          *c = ' ';
      }
      const char *text = std::strcmp(answer, "-") ? answer : "";
      if (!std::strcmp(cmd, "requests")) {
        std::printf("%u\n", (unsigned) compact_requests(text));
      } else {
        char md5[33];
        uint32_t size = 0;
        const char *url = nullptr;
        size_t url_len = 0;
        if (compact_update_offer(text, md5, &size, &url, &url_len)) {
          std::printf("%s|%u|%.*s\n", md5, (unsigned) size, static_cast<int>(url_len), url);
        } else {
          std::printf("none\n");
        }
      }
    } else if (!std::strcmp(cmd, "taken")) {
      // taken <status> <remote|local>: the check's own state lasts through the run
      static TakenCheck check;
      int status = 0;
      char way[8] = "";
      std::scanf("%d %7s", &status, way);
      std::printf("%d\n", check.taken(status, !std::strcmp(way, "local")));
      // As after a restart
      uint8_t seen = check.seen();
      check = TakenCheck();
      check.restore(seen);
    } else if (!std::strcmp(cmd, "timer")) {
      // timer <op>: a 270 s interval and full batches of 40
      static SendTimer timer;
      char op[16] = "";
      unsigned now = 0, waiting = 0;
      std::scanf("%15s", op);
      if (!std::strcmp(op, "due")) {
        std::scanf("%u %u", &now, &waiting);
        std::printf("%d\n", timer.due(now, waiting, 40, 270));
      } else if (!std::strcmp(op, "sent")) {
        std::scanf("%u", &now);
        timer.sent(now);
      } else if (!std::strcmp(op, "flush")) {
        timer.flush();
      } else if (!std::strcmp(op, "offline")) {
        timer.disconnected();
      } else {
        timer.answered(!std::strcmp(op, "took"));
      }
    } else if (!std::strcmp(cmd, "image")) {
      static char image[32];
      std::scanf("%31s", image);
      g_image = image;
    } else if (!std::strcmp(cmd, "logplace")) {
      char answer[32] = "";
      if (std::scanf("%31s", answer) != 1)
        answer[0] = '\0';
      uint8_t file = 0;
      uint32_t offset = 0;
      if (compact_log_position(answer, &file, &offset))
        std::printf("%u %" PRIu32 "\n", (unsigned) file, offset);
      else
        std::printf("none\n");
    } else if (!std::strcmp(cmd, "locallink")) {
      char local[200] = "";
      char offered[200] = "";
      char out[64];
      std::scanf("%199s %199s", local, offered);
      std::printf("%s\n", compact_local_link(local, offered, out, sizeof(out)) ? out : "none");
    } else if (!std::strcmp(cmd, "logfresh")) {
      uint8_t out[COMPACT_LOG_HEADER];
      compact_log_header(out, 1, 0, 8, true);
      std::printf("%02x\n", out[1]);
    } else if (!std::strcmp(cmd, "logheader")) {
      unsigned file = 0;
      uint32_t offset = 0;
      uint32_t size = 0;
      std::scanf("%u %" SCNu32 " %" SCNu32, &file, &offset, &size);
      uint8_t out[COMPACT_LOG_HEADER];
      size_t n = compact_log_header(out, static_cast<uint8_t>(file), offset, size);
      for (size_t i = 0; i < n; i++)
        std::printf("%02x", out[i]);
      std::printf("\n");
    } else if (!std::strcmp(cmd, "base64")) {
      char hex[2100];
      std::scanf("%2099s", hex);
      uint8_t in[1050];
      size_t n = std::strlen(hex) / 2;
      for (size_t i = 0; i < n; i++)
        std::sscanf(hex + 2 * i, "%2hhx", &in[i]);
      char out[1400];
      size_t len = base64_encode(in, n, out);
      std::printf("%.*s\n", static_cast<int>(len), out);
    } else if (!std::strcmp(cmd, "stream")) {
      char head_hex[200], fill_hex[2100];
      size_t piece = 0;
      std::scanf("%199s %2099s %zu", head_hex, fill_hex, &piece);
      uint8_t head[100], fill[1050];
      size_t head_len = std::strcmp(head_hex, "-") ? std::strlen(head_hex) / 2 : 0;
      size_t fill_len = std::strcmp(fill_hex, "-") ? std::strlen(fill_hex) / 2 : 0;
      for (size_t i = 0; i < head_len; i++)
        std::sscanf(head_hex + 2 * i, "%2hhx", &head[i]);
      for (size_t i = 0; i < fill_len; i++)
        std::sscanf(fill_hex + 2 * i, "%2hhx", &fill[i]);
      size_t total = head_len + fill_len;
      uint8_t raw[300];
      char text[400];
      for (size_t pos = 0; pos < total; pos += piece) {
        size_t n = std::min(piece, total - pos);
        bool ok = gather_body(head, head_len, pos, n, raw, [&](size_t at, uint8_t *out, size_t len) {
          if (at + len > fill_len)
            return false;
          std::memcpy(out, fill + at, len);
          return true;
        });
        if (!ok) {
          std::printf("fill failed");
          break;
        }
        std::printf("%.*s", static_cast<int>(base64_encode(raw, n, text)), text);
      }
      std::printf("\n");
    } else if (!std::strcmp(cmd, "permanent")) {
      std::scanf("%63s", g_permanent);
      g_permanent_read = true;
      if (!std::strcmp(g_permanent, "-"))
        g_permanent[0] = '\0';
      for (char *c = g_permanent; *c != '\0'; c++) {
        if (*c == '_')
          *c = ' ';
      }
    } else if (!std::strcmp(cmd, "cellular")) {
      std::scanf("%lld", &g_cellular);
    } else if (!std::strcmp(cmd, "identity")) {
      static char model[64], firmware[64];
      std::scanf("%63s %63s", model, firmware);
      identity_model = std::strcmp(model, "-") ? model : "";
      identity_firmware = std::strcmp(firmware, "-") ? firmware : "";
      // An optional MAC address on the same line, as 12 hex digits.
      int c;
      while ((c = std::getchar()) == ' ')
        ;
      if (c != '\n' && c != EOF) {
        std::ungetc(c, stdin);
        char hex[16];
        std::scanf("%15s", hex);
        for (int i = 0; i < 6; i++)
          std::sscanf(hex + 2 * i, "%2hhx", &identity_mac[i]);
        has_identity_mac = true;
      }
    } else if (!std::strcmp(cmd, "compact")) {
      unsigned cap, seq, base, n;
      std::scanf("%u %u %u %u", &cap, &seq, &base, &n);
      uint8_t buf[2048];
      CompactEncoder enc;
      enc.begin(buf, cap < sizeof(buf) ? cap : sizeof(buf), static_cast<uint16_t>(seq), base);
      enc.set_identity(identity_model, identity_firmware, has_identity_mac ? identity_mac : nullptr, g_vin);
      enc.set_image(g_image);
      g_image = nullptr;
      if (g_cellular >= 0)
        enc.set_cellular_data(static_cast<uint32_t>(g_cellular));
      g_cellular = -1;
      enc.set_fault_codes(g_codes);
      enc.set_pending_codes(g_pending_read ? g_pending : nullptr);
      enc.set_permanent_codes(g_permanent_read ? g_permanent : nullptr);
      identity_model = identity_firmware = "";
      has_identity_mac = false;
      unsigned added = 0;
      bool full = false;
      for (unsigned i = 0; i < n; i++) {
        Record r{};
        unsigned kind, t, has, sats, hdop, mv;
        std::scanf("%u %u %u %f %f %f %f %u %u %u", &kind, &t, &has, &r.latitude, &r.longitude, &r.speed_kmh,
                   &r.course_deg, &sats, &hdop, &mv);
        r.time = t;
        r.has_location = has != 0;
        r.satellites = sats;
        r.hdop = hdop;
        r.battery_mv = mv;
        with_extras(r);
        if (has == 2) {
          int alt;
          std::scanf("%d", &alt);
          r.has_altitude = true;
          r.altitude_m = static_cast<int16_t>(alt);
        }
        if (!full && enc.add(r, static_cast<CompactKind>(kind)))
          added++;
        else
          full = true;
      }
      g_vin[0] = '\0';  // with the identity: once
      std::printf("%u\n", added);
      for (size_t i = 0; i < enc.size(); i++)
        std::printf("%02x", buf[i]);
      std::printf("\n");
    } else if (!std::strcmp(cmd, "ack")) {
      char hex[64];
      unsigned lpid;
      std::scanf("%63s %u", hex, &lpid);
      uint8_t b[32];
      size_t n = std::strlen(hex) / 2;
      for (size_t i = 0; i < n; i++)
        std::sscanf(hex + 2 * i, "%2hhx", &b[i]);
      std::printf("%d\n", parse_ack(b, n, lpid));
    } else if (!std::strcmp(cmd, "ackwin")) {
      // ackwin <n>, then n lines: sent <location_packet_id> <count> | ack <id> <accepted>
      unsigned n;
      std::scanf("%u", &n);
      AckWindow w;
      for (unsigned i = 0; i < n; i++) {
        char op[8];
        unsigned id, count;
        std::scanf("%7s %u %u", op, &id, &count);
        if (!std::strcmp(op, "sent")) {
          w.sent(static_cast<uint8_t>(id), static_cast<uint8_t>(count));
          std::printf("-\n");
        } else {
          uint8_t b[7] = {0x00, 0x05, 0x00, 0x00, 0x01, static_cast<uint8_t>(id), static_cast<uint8_t>(count)};
          std::printf("%d\n", w.accept(b, sizeof(b)));
        }
      }
    } else if (!std::strcmp(cmd, "track")) {
      TrackerConfig c;
      unsigned stop, interval, min_turn, hb, start_fixes, n;
      std::scanf("%f %u %u %f %u %u %u %f %u", &c.moving_speed_kmh, &stop, &interval, &c.turn_angle_deg, &min_turn, &hb,
                 &start_fixes, &c.start_distance_m, &n);
      c.start_fixes = static_cast<uint8_t>(start_fixes);
      c.stop_delay_s = stop;
      c.moving_interval_s = interval;
      c.min_turn_interval_s = min_turn;
      c.heartbeat_s = hb;
      Tracker tr(c);
      static const char *names[] = {"NONE", "RECORD", "START", "STOP", "HEARTBEAT"};
      for (unsigned i = 0; i < n; i++) {
        char kind[8];
        unsigned t;
        std::scanf("%7s %u", kind, &t);
        Decision d;
        if (!std::strcmp(kind, "fix") || !std::strcmp(kind, "weak")) {
          float speed, course;
          std::scanf("%f %f", &speed, &course);
          d = tr.on_fix(t, speed, course, NAN, NAN, std::strcmp(kind, "weak") != 0);
        } else if (!std::strcmp(kind, "at")) {  // a fix with a position
          float speed, course, lat, lon;
          std::scanf("%f %f %f %f", &speed, &course, &lat, &lon);
          d = tr.on_fix(t, speed, course, lat, lon);
        } else if (!std::strcmp(kind, "resfrom")) {  // resfrom <time> <last fast fix>
          unsigned last;
          std::scanf("%u", &last);
          tr.resume(last);
          d = Decision::NONE;
        } else if (!std::strcmp(kind, "last")) {  // the last stop's time, and whether a parked record went with it
          std::printf("%u%s\n", static_cast<unsigned>(tr.stop_time()), tr.confirmed() ? " parked" : "");
          continue;
        } else if (!std::strcmp(kind, "note")) {
          tr.recorded(t);
          d = Decision::NONE;
        } else if (!std::strcmp(kind, "felt")) {
          unsigned on;
          std::scanf("%u", &on);
          tr.set_creeping(on != 0);
          d = Decision::NONE;
        } else if (!std::strcmp(kind, "still")) {
          unsigned on;
          std::scanf("%u", &on);
          tr.set_vehicle_still(on != 0);
          d = Decision::NONE;
        } else if (!std::strcmp(kind, "car")) {
          unsigned on;
          std::scanf("%u", &on);
          tr.set_can_start(on != 0);
          d = Decision::NONE;
        } else {
          d = tr.on_tick(t);
        }
        std::printf("%s\n", names[static_cast<int>(d)]);
      }
    } else if (!std::strcmp(cmd, "wenton")) {
      unsigned now, last, delay;
      std::scanf("%u %u %u", &now, &last, &delay);
      std::printf("%d\n", trackcodec::trip_went_on(now, last, delay) ? 1 : 0);
    } else if (!std::strcmp(cmd, "startat")) {
      unsigned first, motion, back;
      std::scanf("%u %u %u", &first, &motion, &back);
      std::printf("%u\n", (unsigned) trackcodec::trip_start_time(first, motion, back));
    } else if (!std::strcmp(cmd, "queue")) {
      unsigned cap, n;
      std::scanf("%u %u", &cap, &n);
      RecordQueue q;
      q.init(cap);
      for (unsigned i = 0; i < n; i++) {
        char op[8];
        unsigned arg;
        std::scanf("%7s %u", op, &arg);
        if (!std::strcmp(op, "push")) {
          Record r{};
          r.time = arg;
          if (!q.push_back(r))
            std::printf("rejected ");
        } else if (!std::strcmp(op, "pop")) {
          q.pop_front(arg);
        } else {
          q.erase(arg);
        }
        if (q.empty())
          std::printf("-");
        for (size_t j = 0; j < q.size(); j++)
          std::printf("%s%u", j ? "," : "", q.at(j).time);
        std::printf("%s\n", q.full() ? " full" : "");
      }
    }
  }
  return 0;
}
