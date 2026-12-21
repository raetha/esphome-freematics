#pragma once

// When to restart a cellular module driven by ESPHome's modem component, and
// when to leave it searching. Plain C++, no ESPHome: tested on the host
// (tests/cpp/supervisor_cli.cpp). Times are milliseconds from any monotonic
// clock that may wrap.

#include <cstdint>

namespace modemsup {

struct Config {
  /// Restart a module that has answered but not connected this long, and
  /// again each period after; 0: never.
  uint32_t restart_after_ms{15 * 60 * 1000};
  /// Restart a module after this many more answers without a connection since
  /// it last connected, started or was switched off; 0: never. ESPHome's modem
  /// component resyncs only after a failed connection attempt, which it makes
  /// only once the module is registered, so this never restarts a module that
  /// is searching (a dead zone, a new SIM): the first-registration wait doesn't
  /// hold it. Each such restart that brings no connection doubles the count for
  /// the next one, up to 16 times, so a fault a restart can't fix isn't
  /// restarted every few seconds; only a connection that lasts
  /// STEADY_CONNECTION_MS ends the doubling, so patchy coverage's brief
  /// connections don't bring a restart after every drop. The modem component's own restart of a
  /// module whose SIM stays unready is followed by an answer too, counted like
  /// the others: nothing it makes public tells the two apart.
  uint8_t restart_after_syncs{3};
  /// After a power-on, until the first connection, this long with no
  /// watchdog restarts (restart_after_ms): a SIM's first registration can take
  /// minutes, and a restart starts its search over; 0: no wait.
  uint32_t first_registration_ms{20 * 60 * 1000};
  /// Restart the module the first time it answers after the microcontroller
  /// restarted while the module may have kept power (an update, a crash).
  bool restart_on_boot{true};
};

/// How the microcontroller started.
enum class Start : uint8_t {
  POWER_ON,     // power was cut: the module started afresh with it
  WAKE,         // from deep sleep, which powers the module down first
  RESTART,      // anything else: the module may have stayed on
  RESTART_OFF,  // a restart while the module was off (powered down, or not started since a wake or power-on)
};

/// What to do when the module has answered (the modem component synced).
struct SyncPlan {
  bool first_answer{false};  // its first answer since the start
  bool restart{false};       // restart it now
  bool stuck{false};         // because it answered too often without connecting
  uint8_t tries{0};          // answers without a connection before this one, when stuck
};

/// What the periodic check found.
struct CheckResult {
  bool restart{false};       // the watchdog ran out: restart the module
  bool kept_waiting{false};  // the watchdog ran out while a first registration is awaited: no restart
  bool wait_over{false};     // the first registration wasn't made in time: usual restarts from now
};

class Supervisor {
 public:
  explicit Supervisor(const Config &config = Config{}) : config_(config) {}

  const Config &config() const { return this->config_; }

  /// At start. new_sim_saved: no connection since the last power-on (kept in
  /// flash). Returns whether a first registration is awaited now.
  bool start(uint32_t now, Start how, bool new_sim_saved) {
    this->how_ = how;
    this->new_sim_ = how == Start::POWER_ON || new_sim_saved;
    this->waiting_ = this->new_sim_ && this->config_.first_registration_ms > 0;
    this->wait_started_ = now;
    return this->waiting_;
  }

  /// The module answered.
  SyncPlan on_sync(uint32_t now) {
    SyncPlan plan;
    plan.first_answer = !this->answered_;
    this->answered_ = true;
    if (this->syncs_ < UINT8_MAX)
      this->syncs_++;
    uint32_t threshold = static_cast<uint32_t>(this->config_.restart_after_syncs)
                         << (this->stuck_restarts_ < MAX_BACKOFF ? this->stuck_restarts_ : MAX_BACKOFF);
    plan.stuck = this->config_.restart_after_syncs > 0 && this->syncs_ > threshold;
    if (plan.stuck) {
      plan.tries = static_cast<uint8_t>(this->syncs_ - 1);
      if (this->stuck_restarts_ < UINT8_MAX)
        this->stuck_restarts_++;
    }
    bool kept_power = this->how_ == Start::RESTART;
    plan.restart = (plan.first_answer && kept_power && this->config_.restart_on_boot) || plan.stuck;
    if (plan.restart)
      this->syncs_ = 0;
    this->arm_(now);
    return plan;
  }

  /// Connected. Returns whether the SIM stopped counting as new (save it).
  bool on_connect(uint32_t now) {
    this->syncs_ = 0;
    this->connected_ = true;
    this->connected_at_ = now;
    this->watch_ = false;
    this->waiting_ = false;
    if (!this->new_sim_)
      return false;
    this->new_sim_ = false;
    return true;
  }

  /// The connection dropped. No restart for that: the module finds the network
  /// again by itself; one that can't is restarted by the count or the watchdog.
  void on_disconnect(uint32_t now) {
    this->syncs_ = 0;
    if (this->connected_ && now - this->connected_at_ >= STEADY_CONNECTION_MS)
      this->stuck_restarts_ = 0;
    this->connected_ = false;
    this->arm_(now);
  }

  /// Call often (every second or so). enabled/connected: the modem component's
  /// state now. A modem switched off (for Wi-Fi, for sleep) starts its count of
  /// answers without a connection again: its next answer is a new attempt, not
  /// a failed one.
  CheckResult check(uint32_t now, bool enabled, bool connected) {
    CheckResult result;
    if (!enabled)
      this->syncs_ = 0;
    if (this->waiting_ && now - this->wait_started_ >= this->config_.first_registration_ms) {
      this->waiting_ = false;
      result.wait_over = true;
    }
    if (this->watch_ && now - this->watch_started_ >= this->config_.restart_after_ms) {
      if (enabled && !connected) {
        if (this->waiting_) {
          result.kept_waiting = true;
        } else {
          result.restart = true;
          // Its next answer follows this restart, not a failed attempt
          this->syncs_ = 0;
        }
      }
      this->watch_started_ = now;  // and again each period after
    }
    return result;
  }

  /// A first registration is awaited: no watchdog restarts, and nothing should cut
  /// the module's search short (sleep, switching it off for Wi-Fi).
  bool waiting() const { return this->waiting_; }
  /// No connection since the last power-on.
  bool new_sim() const { return this->new_sim_; }
  /// The module has answered since the start.
  bool answered() const { return this->answered_; }

 protected:
  void arm_(uint32_t now) {
    if (this->config_.restart_after_ms == 0)
      return;
    this->watch_ = true;
    this->watch_started_ = now;
  }

  // The count's doubling stops here: 16 times restart_after_syncs
  static constexpr uint8_t MAX_BACKOFF = 4;
  // A connection this long ends the doubling (the module and its network were fine)
  static constexpr uint32_t STEADY_CONNECTION_MS = 5 * 60 * 1000;

  Config config_;
  Start how_{Start::POWER_ON};
  bool new_sim_{false};
  bool waiting_{false};
  bool answered_{false};
  bool watch_{false};
  bool connected_{false};
  uint8_t syncs_{0};
  uint8_t stuck_restarts_{0};  // restarts for answers without a connection since the last steady one
  uint32_t connected_at_{0};   // when the connection under way (connected_) began
  uint32_t wait_started_{0};
  uint32_t watch_started_{0};
};

}  // namespace modemsup
