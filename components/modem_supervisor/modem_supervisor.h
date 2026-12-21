#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "esphome/components/modem/modem_component.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif

#include "supervisor.h"
#include "traffic.h"

namespace esphome::modem_supervisor {

class ModemSupervisor;
/// The configuration's supervisor, for packages that work with or without
/// cellular (behind USE_MODEM_SUPERVISOR); nullptr when there is none.
extern ModemSupervisor *global_modem_supervisor;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// Keeps a cellular module driven by ESPHome's modem component working: restarts
/// it when it answers but never connects, leaves a SIM's first registration
/// alone, and sends the module the settings it needs at every start.
class ModemSupervisor final : public Component {
#ifdef USE_SENSOR
  SUB_SENSOR(data_used)
#endif
 public:
  void set_modem(modem::ModemComponent *modem) {
    this->modem_ = modem;
    global_modem_supervisor = this;
  }
  void set_config(const modemsup::Config &config) { this->logic_ = modemsup::Supervisor(config); }
  void set_restart_command(const char *command) { this->restart_command_ = command; }
  void add_first_answer_command(const char *command) { this->first_answer_commands_.push_back(command); }
  void add_setting(const char *command) { this->settings_.push_back(command); }
  void set_settings_delay(uint32_t ms) { this->settings_delay_ = ms; }
  void set_power_down_command(const char *command) { this->power_down_command_ = command; }

  void setup() override;
  void loop() override;
  void dump_config() override;
#ifdef USE_MODEM_TRAFFIC
  void on_shutdown() override;
#endif
  // Before the automations that ask whether a first registration is awaited
  float get_setup_priority() const override { return setup_priority::DATA; }

  /// A SIM's first registration is awaited: nothing should cut the module's
  /// search short (a restart, sleep, switching it off for Wi-Fi).
  bool waiting_first_registration() const { return this->logic_.waiting(); }
  /// No connection since the last power-on (the only way to change the SIM).
  bool new_sim() const { return this->logic_.new_sim(); }
  /// The module has answered since the start.
  bool answered() const { return this->logic_.answered(); }
  /// Before deep sleep: out of PPP and CMUX, then the module's own power-down
  /// command 5 s later (as Freematics' library sends it). Only once it has
  /// answered: a module never started has nothing to stop.
  void power_down();

 protected:
  struct Pending {
    const char *command;
    uint32_t not_before;
  };
  static constexpr size_t QUEUE = 16;
  static constexpr uint32_t CARRIED_SAVE_ID = 0;
  static constexpr uint32_t DATA_SENSOR_ID = 1;
  static constexpr uint32_t POWER_DOWN_ID = 2;

  void on_state_(modem::ModemState state);
  void restart_(const char *why);
  void enqueue_(const char *command, uint32_t not_before);
  void send_next_(uint32_t now);
  void save_new_sim_();
#ifdef USE_MODEM_TRAFFIC
  void open_session_(uint32_t now);
  void close_session_(uint32_t now, const char *why);
#endif

  modem::ModemComponent *modem_{nullptr};
  modemsup::Supervisor logic_;
  const char *restart_command_{"AT+CFUN=1,1"};
  const char *power_down_command_{"AT+CPOWD=1"};
  std::vector<const char *> first_answer_commands_;
  std::vector<const char *> settings_;
  uint32_t settings_delay_{8000};  // after a restart, for the module to answer again
  bool settings_queued_{false};
  bool settings_sent_{false};  // this start
  ESPPreferenceObject new_sim_pref_;
  // AT commands to send, one at a time (the modem component takes one command
  // at a time), at least a second apart
  std::array<Pending, QUEUE> queue_{};
  size_t queue_head_{0};
  size_t queue_len_{0};
  uint32_t last_send_{0};
#ifdef USE_MODEM_TRAFFIC
  modemsup::TrafficTotals session_start_{};
  uint32_t session_began_{0};
  uint32_t session_tick_{0};  // the counter's tick() when the session began: its connections are newer
  bool session_open_{false};
#endif
};

}  // namespace esphome::modem_supervisor
