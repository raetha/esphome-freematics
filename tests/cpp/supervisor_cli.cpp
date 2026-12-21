// Host harness for components/modem_supervisor/supervisor.h: reads one command
// per line and prints one line per command.
//   config <restart_after_ms> <restart_after_syncs> <first_registration_ms> <restart_on_boot>
//   start <now> <power_on|wake|restart|restart_off> <new_sim_saved>  -> "waiting <0|1> new_sim <0|1>"
//   sync <now>                                         -> "first <0|1> restart <0|1> stuck <0|1> tries <n>"
//   connect                                            -> "saved <0|1>"
//   disconnect <now>                                   -> "-"
//   check <now> <enabled> <connected>                  -> "restart <0|1> kept <0|1> over <0|1> waiting <0|1>"
#include <cstdio>
#include <cstring>

#include "supervisor.h"

int main() {
  modemsup::Supervisor s;
  char cmd[16];
  while (std::scanf("%15s", cmd) == 1) {
    if (std::strcmp(cmd, "config") == 0) {
      modemsup::Config c;
      unsigned syncs, boot;
      if (std::scanf("%u %u %u %u", &c.restart_after_ms, &syncs, &c.first_registration_ms, &boot) != 4)
        return 2;
      c.restart_after_syncs = static_cast<uint8_t>(syncs);
      c.restart_on_boot = boot != 0;
      s = modemsup::Supervisor(c);
      std::printf("-\n");
    } else if (std::strcmp(cmd, "start") == 0) {
      unsigned now, saved;
      char how[16];
      if (std::scanf("%u %15s %u", &now, how, &saved) != 3)
        return 2;
      modemsup::Start start = std::strcmp(how, "power_on") == 0      ? modemsup::Start::POWER_ON
                              : std::strcmp(how, "wake") == 0        ? modemsup::Start::WAKE
                              : std::strcmp(how, "restart_off") == 0 ? modemsup::Start::RESTART_OFF
                                                                     : modemsup::Start::RESTART;
      bool waiting = s.start(now, start, saved != 0);
      std::printf("waiting %d new_sim %d\n", waiting, s.new_sim());
    } else if (std::strcmp(cmd, "sync") == 0) {
      unsigned now;
      if (std::scanf("%u", &now) != 1)
        return 2;
      modemsup::SyncPlan p = s.on_sync(now);
      std::printf("first %d restart %d stuck %d tries %u\n", p.first_answer, p.restart, p.stuck, (unsigned) p.tries);
    } else if (std::strcmp(cmd, "connect") == 0) {
      unsigned now;
      if (std::scanf("%u", &now) != 1)
        return 2;
      std::printf("saved %d\n", s.on_connect(now));
    } else if (std::strcmp(cmd, "disconnect") == 0) {
      unsigned now;
      if (std::scanf("%u", &now) != 1)
        return 2;
      s.on_disconnect(now);
      std::printf("-\n");
    } else if (std::strcmp(cmd, "check") == 0) {
      unsigned now, enabled, connected;
      if (std::scanf("%u %u %u", &now, &enabled, &connected) != 3)
        return 2;
      modemsup::CheckResult r = s.check(now, enabled != 0, connected != 0);
      std::printf("restart %d kept %d over %d waiting %d\n", r.restart, r.kept_waiting, r.wait_over, s.waiting());
    } else {
      return 2;
    }
  }
  return 0;
}
