#define protected public
#define private public
#include "esphome/components/modem/modem_component.h"
#undef protected
#undef private
#include "esp_event.h"
#include "esphome/core/application.h"
using namespace esphome; using namespace esphome::modem; using esp_modem::module; using esp_modem::modem_mode;
namespace esp_modem { Module module; 
static void ip(bool up) { sim::ip_h(sim::harg, IP_EVENT, up ? IP_EVENT_PPP_GOT_IP : IP_EVENT_PPP_LOST_IP, [] { static ip_event_got_ip_t e; return &e; }()); }
bool DCE::set_mode(modem_mode m) {
  if (m == modem_mode::AUTODETECT) { if (module.silent()) { sim::advance(500, false); return false; } mode = module.real; return true; }
  if (m == modem_mode::UNDEF) { mode = m; return true; }
  if (m == modem_mode::RESUME_COMMAND_MODE) { mode = modem_mode::COMMAND_MODE; return true; }
  if (m == modem_mode::CMUX_MODE) { module.dials++; sim::advance(1500, false);
    if (module.refuse_ppp || module.silent()) { module.refusals++; return false; }
    mode = module.real = m; if (!module.no_ip) sim::events.emplace(sim::now + 2000, [] { if (module.real == modem_mode::CMUX_MODE) ip(true); }); return true; }
  sim::advance(200, false); if (module.silent()) return false; mode = module.real = modem_mode::COMMAND_MODE; return true; }
}
namespace sim { uint32_t now = 1; bool notified = false; std::multimap<uint32_t, std::function<void()>> events; std::vector<std::string> log; bool verbose = false; handler_t ip_h, ppp_h; void *harg; }
esp_event_base_t IP_EVENT = "ip", NETIF_PPP_STATUS = "ppp"; namespace esphome { AppT App; Prefs prefs; Prefs *global_preferences = &prefs; }
// The key: held 0.9 s switches the module on, 1.2 s switches one that is on off
void esphome::InternalGPIOPin::digital_write(bool b) { static uint32_t since; if (b && !s) since = sim::now; if (!b && s) { uint32_t held = sim::now - since; presses++; if (module.on && held >= 1200) module.on = false; else if (!module.on && held >= 900) { module.on = true; module.cfun = 1; module.real = modem_mode::COMMAND_MODE; module.restart_until = sim::now + 3000; module.registered_at = sim::now + 11000; module.refuse_ppp = false; } } s = b; }
static ModemComponent *C; static uint32_t END; static bool in_main;
void sim::logf(char l, const char *f, ...) { char b[600]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); char h[32]; snprintf(h, sizeof h, "%7.1f [%c] ", now / 1000.0, l); log.push_back(std::string(h) + b); if (verbose) puts(log.back().c_str()); }
static void main_loop() { if (in_main) return; in_main = true;
  if (App.scheduler.at && sim::now >= *App.scheduler.at) { App.scheduler.at.reset(); App.scheduler.f(); }
  for (int i = 0; i < 4 && C->loop_on; i++) C->loop(); in_main = false; }
void sim::advance(uint32_t ms, bool wake) { uint64_t until = uint64_t(now) + ms; main_loop();
  while (true) { if (wake && notified) return; if (now >= END) throw SimEnd{}; if (now >= until) return;
    now += 10; if (now > until) now = until;
    while (!events.empty() && events.begin()->first <= now) { auto f = events.begin()->second; events.erase(events.begin()); in_main = true; f(); in_main = false; }
    main_loop(); } }
static int sync_n, conn_n, disc_n; static int bad;
static bool has(const char *s) { for (auto &l : sim::log) if (l.find(s) != std::string::npos) return true; return false; }
#define CHECK(x) do { if (!(x)) { bad++; printf("   FAILED %s (line %d)\n", #x, __LINE__); } } while (0)
static void lose() { sim::events.emplace(sim::now, [] { sim::ppp_h(sim::harg, NETIF_PPP_STATUS, 9, nullptr); }); }
static void run(const char *name, uint32_t end, std::function<void()> prep, bool enable = true) {
  module = {}; sim::now = 1; sim::events.clear(); sim::log.clear(); sim::notified = false; App = {}; sync_n = conn_n = disc_n = 0; END = end;
  static InternalGPIOPin p; C = new ModemComponent(&p, &p, "SIM7070", [](const esp_modem::dce_config *, std::shared_ptr<esp_modem::DTE>, esp_netif_t *) { return std::make_unique<esp_modem::DCE>(); }, "apn");
  static const char *const INIT[] = {"ATI"}; C->set_init_at_commands(INIT, 1);
  C->add_on_state_callback([](ModemState s) { if (s == ModemState::MODEM_STATE_SYNCED) sync_n++; if (s == ModemState::MODEM_STATE_CONNECTED) conn_n++; if (s == ModemState::MODEM_STATE_DISCONNECTING) disc_n++; });
  
#ifdef USE_MODEM_POWER_KEY
  static InternalGPIOPin dk; dk = {}; C->set_power_key(&dk, 1000, 2000, 5000);
#endif
  C->set_reboot_timeout(600000); prep(); C->setup(); if (enable) C->enable(); int b = bad; try { C->task_.fn(C->task_.a); } catch (SimEnd &) {}
  printf("%-52s conn %d disc %d sync %d dials %d refused %d restarts %d radio-off %d\n", name, conn_n, disc_n, sync_n, module.dials, module.refusals, module.restarts, module.radio_off); (void) b; }
static void at(uint32_t t, std::function<void()> f) { sim::events.emplace(t, f); }
int main(int argc, char **argv) { sim::verbose = argc > 1;
#include "cases.inc"
  puts(bad ? "FAILED" : "ALL OK"); return bad != 0; }
