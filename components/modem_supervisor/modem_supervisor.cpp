#include "modem_supervisor.h"

#include <cinttypes>

#include <esp_system.h>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::modem_supervisor {

static const char *const TAG = "modem_supervisor";

// The modem component takes one AT command at a time: at least this long
// between two, and a dropped one is tried again this much later.
static constexpr uint32_t COMMAND_GAP_MS = 1000;

void ModemSupervisor::setup() {
  this->new_sim_pref_ = global_preferences->make_preference<bool>(fnv1_hash("modem_supervisor_new_sim"));
  this->settings_pref_ = global_preferences->make_preference<uint32_t>(fnv1_hash("modem_supervisor_settings"));
  // Never connected since this firmware arrived counts as a new SIM too.
  bool new_sim = true;
  this->new_sim_pref_.load(&new_sim);
  this->settings_pref_.load(&this->settings_applied_);

  esp_reset_reason_t reason = esp_reset_reason();
  modemsup::Start how = reason == ESP_RST_POWERON     ? modemsup::Start::POWER_ON
                        : reason == ESP_RST_DEEPSLEEP ? modemsup::Start::WAKE
                                                      : modemsup::Start::RESTART;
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
                "  Restart on boot: %s%s\n"
                "  Restart after %u answers without a connection (0: never)\n"
                "  Restart after %" PRIu32 " s without a connection (0: never)\n"
                "  First registration wait: %" PRIu32 " s\n"
                "  Full functionality after each sync: %s\n"
                "  First answer commands: %u, settings: %u",
                this->restart_command_, YESNO(c.restart_on_boot),
                c.restart_on_power_on ? " (and after a power-on: testing)" : "", (unsigned) c.restart_after_syncs,
                c.restart_after_ms / 1000, c.first_registration_ms / 1000, YESNO(this->restore_full_functionality_),
                (unsigned) this->first_answer_commands_.size(), (unsigned) this->settings_.size());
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
  if (this->settings_due_ != 0 && static_cast<int32_t>(now - this->settings_due_) >= 0) {
    this->settings_due_ = 0;
    if (this->settings_applied_ != this->settings_hash_) {
      ESP_LOGI(TAG, "Sending the module's settings (changed since they were last sent)");
      for (const char *command : this->settings_)
        this->enqueue_(command, now);
      this->settings_queued_ = true;
    }
  }
  this->send_next_(now);
}

void ModemSupervisor::on_state_(modem::ModemState state) {
  uint32_t now = App.get_loop_component_start_time();
  switch (state) {
    case modem::ModemState::MODEM_STATE_SYNCED: {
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
      } else if (this->restore_full_functionality_) {
        // The modem component powers the SIM down (AT+CFUN=0) to write the
        // APN, then sends AT+CFUN=4, which on some modules (the SIM7070)
        // leaves the SIM off until a power cycle. Full functionality brings
        // it back within a second.
        this->enqueue_("AT+CFUN=1", now + COMMAND_GAP_MS);
      }
      // Settings once a start, past a restart or the AT+CFUN=1, when they
      // changed since they were last sent
      if (!this->settings_.empty() && !this->settings_queued_ && this->settings_applied_ != this->settings_hash_)
        this->settings_due_ = (now + this->settings_delay_) | 1;
      break;
    }
    case modem::ModemState::MODEM_STATE_CONNECTED:
      if (this->logic_.on_connect()) {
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
    this->settings_applied_ = this->settings_hash_;
    this->settings_pref_.save(&this->settings_applied_);
    global_preferences->sync();
  }
}

void ModemSupervisor::save_new_sim_() {
  bool new_sim = this->logic_.new_sim();
  this->new_sim_pref_.save(&new_sim);
  global_preferences->sync();
}

}  // namespace esphome::modem_supervisor
