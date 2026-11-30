#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "esphome/components/modem/modem_component.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

#include "supervisor.h"

namespace esphome::modem_supervisor {

/// Keeps a cellular module driven by ESPHome's modem component working: restarts
/// it when it answers but never connects, leaves a SIM's first registration
/// alone, and sends the module settings it needs, once, when they change.
class ModemSupervisor final : public Component {
 public:
  void set_modem(modem::ModemComponent *modem) { this->modem_ = modem; }
  void set_config(const modemsup::Config &config) { this->logic_ = modemsup::Supervisor(config); }
  void set_restart_command(const char *command) { this->restart_command_ = command; }
  void set_restore_full_functionality(bool on) { this->restore_full_functionality_ = on; }
  void add_first_answer_command(const char *command) { this->first_answer_commands_.push_back(command); }
  void add_setting(const char *command) { this->settings_.push_back(command); }
  void set_settings_hash(uint32_t hash) { this->settings_hash_ = hash; }
  void set_settings_delay(uint32_t ms) { this->settings_delay_ = ms; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  // Before the automations that ask whether a first registration is awaited
  float get_setup_priority() const override { return setup_priority::DATA; }

  /// A SIM's first registration is awaited: nothing should cut the module's
  /// search short (a restart, sleep, switching it off for Wi-Fi).
  bool waiting_first_registration() const { return this->logic_.waiting(); }
  /// No connection since the last power-on (the only way to change the SIM).
  bool new_sim() const { return this->logic_.new_sim(); }
  /// The module has answered since the start.
  bool answered() const { return this->logic_.answered(); }

 protected:
  struct Pending {
    const char *command;
    uint32_t not_before;
  };
  static constexpr size_t QUEUE = 16;

  void on_state_(modem::ModemState state);
  void restart_(const char *why);
  void enqueue_(const char *command, uint32_t not_before);
  void send_next_(uint32_t now);
  void save_new_sim_();

  modem::ModemComponent *modem_{nullptr};
  modemsup::Supervisor logic_;
  const char *restart_command_{"AT+CFUN=1,1"};
  bool restore_full_functionality_{true};
  std::vector<const char *> first_answer_commands_;
  std::vector<const char *> settings_;
  uint32_t settings_hash_{0};
  uint32_t settings_delay_{8000};
  uint32_t settings_applied_{0};
  uint32_t settings_due_{0};  // when to send the settings (0: not now)
  bool settings_queued_{false};
  ESPPreferenceObject new_sim_pref_;
  ESPPreferenceObject settings_pref_;
  // AT commands to send, one at a time (the modem component takes one command
  // at a time), at least a second apart
  std::array<Pending, QUEUE> queue_{};
  size_t queue_head_{0};
  size_t queue_len_{0};
  uint32_t last_send_{0};
};

}  // namespace esphome::modem_supervisor
