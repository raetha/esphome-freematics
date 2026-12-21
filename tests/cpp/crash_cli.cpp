// Host harness for components/crash_detection/crash.h: reads
//   <delta_v_kmh> <rollover_deg> then one sample a line:
//   "ax ay az" (g), or "ax ay az gx gy gz" (and degrees a second), each
//   optionally followed by "c" (clipped),
// and prints a line per sample: "crash <km/h> <g>[ clipped]", "rollover <deg>", both, or "-".
#include <cstdio>
#include <cstring>

#include "crash.h"

int main() {
  float delta_v, rollover;
  if (std::scanf("%f %f ", &delta_v, &rollover) != 2)
    return 2;
  crash_logic::Detector d;
  d.configure(delta_v, rollover);
  char line[256];
  while (std::fgets(line, sizeof(line), stdin) != nullptr) {
    crash_logic::Vec a{}, g{};
    char flag[8] = "";
    int n = std::sscanf(line, "%f %f %f %f %f %f %7s", &a.x, &a.y, &a.z, &g.x, &g.y, &g.z, flag);
    if (n < 3)
      continue;
    bool clipped = std::strchr(line, 'c') != nullptr;
    crash_logic::Result r = d.add(a, n >= 6 ? &g : nullptr, clipped);
    if (!r.crash && !r.rollover) {
      std::printf("-\n");
      continue;
    }
    if (r.crash)
      std::printf("crash %.1f %.1f%s", r.delta_v_kmh, r.peak_g, r.clipped ? " clipped" : "");
    if (r.rollover)
      std::printf("%srollover %.0f", r.crash ? " " : "", r.tilt_deg);
    std::printf("\n");
  }
  return 0;
}
