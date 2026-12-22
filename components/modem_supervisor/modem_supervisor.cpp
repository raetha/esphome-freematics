#include "modem_supervisor.h"

#include <cinttypes>

#include <esp_attr.h>
#include <esp_system.h>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_MODEM_TRAFFIC
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#endif

namespace esphome::modem_supervisor {

static const char *const TAG = "modem_supervisor";

ModemSupervisor *global_modem_supervisor = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef USE_MODEM_TRAFFIC
// Counted where lwIP hands packets to PPP and takes them from it, in lwIP's
// task: outbound by taking the PPP interface's output function, inbound by
// wrapping ip4_input (the linker's --wrap), which PPP calls directly.
static modemsup::TrafficCounter traffic_counter;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static struct netif *ppp_netif = nullptr;         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static netif_output_fn ppp_output = nullptr;      // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void count_packet(struct pbuf *p, bool out) {
  uint8_t head[modemsup::TrafficCounter::HEADER_BYTES];
  uint16_t avail = pbuf_copy_partial(p, head, sizeof(head), 0);
  if (out) {
    traffic_counter.outbound(head, avail, p->tot_len);
  } else {
    traffic_counter.inbound(head, avail, p->tot_len);
  }
}

static err_t counted_output(struct netif *netif, struct pbuf *p, const ip4_addr_t *addr) {
  count_packet(p, true);
  return ppp_output(netif, p, addr);
}

// Takes the PPP interface's output (the interface exists once the modem has connected)
static void hook_ppp() {
  if (ppp_netif != nullptr && ppp_netif->output == counted_output)
    return;
  esp_netif_t *handle = esp_netif_get_handle_from_ifkey("PPP_DEF");
  if (handle == nullptr)
    return;
  auto *netif = static_cast<struct netif *>(esp_netif_get_netif_impl(handle));
  if (netif == nullptr || netif->output == nullptr || netif->output == counted_output)
    return;
  ppp_output = netif->output;
  netif->output = counted_output;
  ppp_netif = netif;
}

// The total since power-on, kept in RTC memory through deep sleep and restarts: what earlier boots counted. A
// power-on leaves it random, which the check catches.
struct CarriedTotal {
  uint32_t magic;
  uint32_t bytes;
  uint32_t check;
};
static constexpr uint32_t CARRIED_MAGIC = 0x43454C4C;  // "CELL"
RTC_NOINIT_ATTR static CarriedTotal carried;           // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static uint32_t carried_at_boot = 0;                   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static uint32_t live_bytes() {
  modemsup::TrafficTotals t = traffic_counter.totals();
  return t.bytes_out + t.bytes_in;
}

static void save_carried() {
  uint32_t total = carried_at_boot + live_bytes();
  carried = CarriedTotal{CARRIED_MAGIC, total, total ^ ~CARRIED_MAGIC};
}

static const char *kb(uint32_t bytes, char *buf, size_t size) {
  snprintf(buf, size, "%" PRIu32 ".%" PRIu32 " KB", bytes / 1000, (bytes % 1000) / 100);
  return buf;
}
#endif

// Whether the module may be on, kept in RTC memory through a restart (a power-on leaves it random, which the check
// catches): set when it answers, cleared when it's powered down and at a start that leaves it off. A restart then
// restarts the module only if it may have stayed on: restarting it just after PWRKEY started it has left the SIM
// unreadable until the next restart.
struct CarriedPower {
  uint32_t magic;
  uint32_t on;
  uint32_t check;
};
static constexpr uint32_t POWER_MAGIC = 0x4D4F4E31;  // "MON1"
RTC_NOINIT_ATTR static CarriedPower carried_power;   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void carry_module_on(bool on) {
  uint32_t value = on ? 1 : 0;
  carried_power = CarriedPower{POWER_MAGIC, value, value ^ ~POWER_MAGIC};
}

static bool carried_module_off() {
  return carried_power.magic == POWER_MAGIC && carried_power.check == (carried_power.on ^ ~POWER_MAGIC) &&
         carried_power.on == 0;
}

// The modem component takes one AT command at a time: at least this long
// between two, and a dropped one is tried again this much later.
static constexpr uint32_t COMMAND_GAP_MS = 1000;

void ModemSupervisor::setup() {
#ifdef USE_MODEM_TRAFFIC
  if (esp_reset_reason() != ESP_RST_POWERON && carried.magic == CARRIED_MAGIC &&
      carried.check == (carried.bytes ^ ~CARRIED_MAGIC))
    carried_at_boot = carried.bytes;
  save_carried();
  // Kept current in RTC memory: a crash or a watchdog reset skips on_shutdown()
  this->set_interval(CARRIED_SAVE_ID, 10000, []() { save_carried(); });
#ifdef USE_SENSOR
  if (this->data_used_sensor_ != nullptr) {
    this->data_used_sensor_->publish_state(static_cast<float>(modemsup::cellular_data_total()) / 1000.0f);
    this->set_interval(DATA_SENSOR_ID, 60000, [this]() {
      this->data_used_sensor_->publish_state(static_cast<float>(modemsup::cellular_data_total()) / 1000.0f);
    });
  }
#endif
#endif
  this->new_sim_pref_ = global_preferences->make_preference<bool>(fnv1_hash("modem_supervisor_new_sim"));
  // Never connected since this firmware arrived counts as a new SIM too.
  bool new_sim = true;
  this->new_sim_pref_.load(&new_sim);

  esp_reset_reason_t reason = esp_reset_reason();
  modemsup::Start how = reason == ESP_RST_POWERON     ? modemsup::Start::POWER_ON
                        : reason == ESP_RST_DEEPSLEEP ? modemsup::Start::WAKE
                        : carried_module_off()        ? modemsup::Start::RESTART_OFF
                                                      : modemsup::Start::RESTART;
  if (how != modemsup::Start::RESTART)
    carry_module_on(false);
  uint32_t now = App.get_loop_component_start_time();
  if (this->logic_.start(now, how, new_sim)) {
    ESP_LOGI(TAG,
             "Not connected yet since the last power-on (a new SIM?): giving the first registration up to %" PRIu32
             " min",
             this->logic_.config().first_registration_ms / 60000);
  }
  if (this->logic_.new_sim() != new_sim)
    this->save_new_sim_();
  this->modem_->add_on_state_callback([this](modem::ModemState state) { this->on_state_(state); });
}

void ModemSupervisor::dump_config() {
  const modemsup::Config &c = this->logic_.config();
  ESP_LOGCONFIG(TAG,
                "Modem supervisor:\n"
                "  Restart command: %s\n"
                "  Restart on boot: %s\n"
                "  Restart after %u answers without a connection (0: never)\n"
                "  Restart after %" PRIu32 " s without a connection (0: never)\n"
                "  First registration wait: %" PRIu32 " s\n"
                "  First answer commands: %u, settings: %u",
                this->restart_command_, YESNO(c.restart_on_boot), (unsigned) c.restart_after_syncs,
                c.restart_after_ms / 1000, c.first_registration_ms / 1000,
                (unsigned) this->first_answer_commands_.size(), (unsigned) this->settings_.size());
#ifdef USE_MODEM_TRAFFIC
  modemsup::TrafficTotals t = traffic_counter.totals();
  char out[16], in[16];
  char total[16];
  ESP_LOGCONFIG(TAG,
                "  Cellular since boot: %s out, %s in, %" PRIu32 " TCP connections, %" PRIu32
                " segments sent again, %" PRIu32 " received twice; %s since power-on",
                kb(t.bytes_out, out, sizeof(out)), kb(t.bytes_in, in, sizeof(in)), t.connects, t.resent,
                t.received_twice, kb(modemsup::cellular_data_total(), total, sizeof(total)));
#endif
}

void ModemSupervisor::power_down() {
  if (!this->logic_.answered())
    return;
#ifdef USE_MODEM_POWER_OFF
  this->modem_->power_off();
  carry_module_on(false);
#else
  this->modem_->disable();
  this->set_timeout(POWER_DOWN_ID, 5000, [this]() {
    this->modem_->send_at(this->power_down_command_);
    carry_module_on(false);
  });
#endif
}

void ModemSupervisor::loop() {
  uint32_t now = App.get_loop_component_start_time();
  modemsup::CheckResult result = this->logic_.check(now, this->modem_->is_enabled(), this->modem_->is_connected());
  if (result.wait_over) {
    ESP_LOGW(TAG, "No first registration after %" PRIu32 " min; the usual restarts apply again until the next start",
             this->logic_.config().first_registration_ms / 60000);
  }
  if (result.kept_waiting)
    ESP_LOGI(TAG, "Still searching for the SIM's first registration; not restarting the module");
  if (result.restart) {
    ESP_LOGW(TAG, "No connection after %" PRIu32 " min; restarting the module",
             this->logic_.config().restart_after_ms / 60000);
    this->restart_("watchdog");
  }
  this->send_next_(now);
}

void ModemSupervisor::on_state_(modem::ModemState state) {
  uint32_t now = App.get_loop_component_start_time();
#ifdef USE_MODEM_TRAFFIC
  if (state != modem::ModemState::MODEM_STATE_CONNECTED)
    this->close_session_(now, "connection ended");
#endif
  switch (state) {
    case modem::ModemState::MODEM_STATE_SYNCED: {
      carry_module_on(true);
      modemsup::SyncPlan plan = this->logic_.on_sync(now);
      if (plan.first_answer) {
        for (const char *command : this->first_answer_commands_)
          this->enqueue_(command, now);
      }
      if (plan.stuck) {
        ESP_LOGW(TAG, "No connection after %u tries: restarting the module", (unsigned) plan.tries);
      }
      if (plan.restart) {
        this->restart_(plan.stuck ? "stuck" : "first answer since a restart it may have stayed on through");
      }
      // The settings once every start, whatever the module was last sent:
      // it keeps them, but something else may have changed them since (a
      // bench config, a replaced module). At the first answer its search has
      // barely begun; past a restart, once it answers again.
      if (!this->settings_.empty() && !this->settings_sent_ && !this->settings_queued_) {
        ESP_LOGI(TAG, "Sending the module's settings");
        uint32_t at = plan.restart ? now + this->settings_delay_ : now;
        for (const char *command : this->settings_)
          this->enqueue_(command, at);
        this->settings_queued_ = true;
      }
      break;
    }
    case modem::ModemState::MODEM_STATE_CONNECTED:
#ifdef USE_MODEM_TRAFFIC
      this->open_session_(now);
#endif
      if (this->logic_.on_connect(now)) {
        ESP_LOGI(TAG, "First connection since the last power-on; the usual restarts apply again");
        this->save_new_sim_();
      }
      break;
    case modem::ModemState::MODEM_STATE_DISCONNECTING:
      this->logic_.on_disconnect(now);
      break;
    default:
      break;
  }
}

void ModemSupervisor::restart_(const char *why) {
  ESP_LOGI(TAG, "Restarting the module (%s): %s", why, this->restart_command_);
  this->enqueue_(this->restart_command_, App.get_loop_component_start_time());
}

void ModemSupervisor::enqueue_(const char *command, uint32_t not_before) {
  if (this->queue_len_ == QUEUE) {
    ESP_LOGW(TAG, "Too many AT commands waiting; dropped %s", command);
    return;
  }
  this->queue_[(this->queue_head_ + this->queue_len_) % QUEUE] = Pending{command, not_before};
  this->queue_len_++;
}

void ModemSupervisor::send_next_(uint32_t now) {
  if (this->queue_len_ == 0)
    return;
  if (!this->modem_->is_enabled()) {
    this->queue_len_ = 0;  // switched off: nothing to say to it
    this->settings_queued_ = false;
    return;
  }
  Pending &next = this->queue_[this->queue_head_];
  if (static_cast<int32_t>(now - next.not_before) < 0 || now - this->last_send_ < COMMAND_GAP_MS)
    return;
  this->last_send_ = now;
  if (!this->modem_->send_at(next.command))
    return;  // the previous one isn't sent yet: again in a second
  this->queue_head_ = (this->queue_head_ + 1) % QUEUE;
  this->queue_len_--;
  if (this->queue_len_ == 0 && this->settings_queued_) {
    this->settings_queued_ = false;
    this->settings_sent_ = true;
  }
}

void ModemSupervisor::save_new_sim_() {
  bool new_sim = this->logic_.new_sim();
  this->new_sim_pref_.save(&new_sim);
  global_preferences->sync();
}

#ifdef USE_MODEM_TRAFFIC
void ModemSupervisor::open_session_(uint32_t now) {
  hook_ppp();
  if (this->session_open_)
    return;
  this->session_start_ = traffic_counter.totals();
  this->session_tick_ = traffic_counter.tick();
  this->session_began_ = now;
  this->session_open_ = true;
}

void ModemSupervisor::close_session_(uint32_t now, const char *why) {
  if (!this->session_open_)
    return;
  this->session_open_ = false;
  modemsup::TrafficTotals d = traffic_counter.totals().since(this->session_start_);
  char out[16], in[16], tcp_out[16], tcp_in[16], udp_out[16], udp_in[16], resent[16], twice[16];
  ESP_LOGI(TAG,
           "Cellular session (%s) after %" PRIu32 " s: %s out, %s in (IP, %" PRIu32 " and %" PRIu32
           " packets); TCP %s out, %s in, %" PRIu32 " connections, %" PRIu32 " segments sent again (%s), %" PRIu32
           " received twice (%s); UDP %s out, %s in",
           why, (now - this->session_began_) / 1000, kb(d.bytes_out, out, sizeof(out)), kb(d.bytes_in, in, sizeof(in)),
           d.packets_out, d.packets_in, kb(d.tcp_out, tcp_out, sizeof(tcp_out)), kb(d.tcp_in, tcp_in, sizeof(tcp_in)),
           d.connects, d.resent, kb(d.resent_bytes, resent, sizeof(resent)), d.received_twice,
           kb(d.received_twice_bytes, twice, sizeof(twice)), kb(d.udp_out, udp_out, sizeof(udp_out)),
           kb(d.udp_in, udp_in, sizeof(udp_in)));
  // Each connection of the session: what came in against what was new, to see where a connection's bytes go
  uint32_t since = this->session_tick_;
  traffic_counter.each_flow([since](const modemsup::TrafficCounter::Flow &f) {
    if (static_cast<int32_t>(f.first_used - since) <= 0)
      return;
    ESP_LOGI(TAG,
             "  TCP with port %u: in %u packets, %" PRIu32 " B (data %" PRIu32 " B, %" PRIu32 " B of it again, %" PRIu32
             " B new); out %u packets, %" PRIu32 " B (data %" PRIu32 " B, %" PRIu32 " B again)",
             f.remote_port, f.in.packets, f.in.ip_bytes, f.in.payload, f.in.again,
             f.in.valid ? f.in.end - f.in.first : 0, f.out.packets, f.out.ip_bytes, f.out.payload, f.out.again);
  });
}

void ModemSupervisor::on_shutdown() {
  this->close_session_(millis(), "ended by sleep or restart");
  save_carried();
}
#endif

}  // namespace esphome::modem_supervisor

#ifdef USE_MODEM_TRAFFIC
modemsup::TrafficCounter *modemsup::cellular_traffic() { return &esphome::modem_supervisor::traffic_counter; }
uint32_t modemsup::cellular_data_total() {
  return esphome::modem_supervisor::carried_at_boot + esphome::modem_supervisor::live_bytes();
}
#endif

#ifdef USE_MODEM_TRAFFIC
extern "C" err_t __real_ip4_input(struct pbuf *p, struct netif *inp);  // NOLINT(bugprone-reserved-identifier)

// NOLINTNEXTLINE(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" err_t __wrap_ip4_input(struct pbuf *p, struct netif *inp) {
  if (inp != nullptr && inp == esphome::modem_supervisor::ppp_netif)
    esphome::modem_supervisor::count_packet(p, false);
  return __real_ip4_input(p, inp);
}
#endif
