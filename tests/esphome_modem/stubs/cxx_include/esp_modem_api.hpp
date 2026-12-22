#pragma once
#include "../driver/uart.h"
#include "../sim.h"
#include "../esp_netif.h"
#include "../esp_modem_config.h"
namespace esp_modem {
enum class command_result { OK, FAIL, TIMEOUT };
enum class modem_mode { UNDEF, COMMAND_MODE, DATA_MODE, CMUX_MODE, CMUX_MANUAL_MODE, CMUX_MANUAL_EXIT, CMUX_MANUAL_DATA, CMUX_MANUAL_COMMAND, CMUX_MANUAL_SWAP, RESUME_DATA_MODE, RESUME_COMMAND_MODE, RESUME_CMUX_MANUAL_MODE, RESUME_CMUX_MANUAL_DATA, AUTODETECT };
struct PdpContext { explicit PdpContext(std::string a) : apn(a) {} std::string apn; };
using dce_config = esp_modem_dce_config_t;
struct DTE { int write(uint8_t *, size_t n) { return n; } };
inline std::shared_ptr<DTE> create_uart_dte(const esp_modem_dte_config_t *) { return std::make_shared<DTE>(); }
// The simulated module
struct Module {
  bool on{true}, sim_ready{true}, refuse_ppp{false}, refuse_restart{false}, cover{true}, no_ip{false};
  int cfun{1}; modem_mode real{modem_mode::COMMAND_MODE}; uint32_t restart_until{0}, registered_at{0}, reg_time{8000};
  int restarts{0}, dials{0}, refusals{0}, radio_off{0}, power_downs{0}, init{0}; std::vector<std::string> sent;
  bool silent() const { return !on || sim::now < restart_until; }
  bool attached() const { return cover && cfun == 1 && registered_at != 0 && sim::now >= registered_at; }
  void radio(int f) { if (f == 1 && cfun != 1) registered_at = sim::now + reg_time; if (f == 0) { registered_at = 0; if (cfun) radio_off++; } cfun = f; }
  void restart() { restarts++; restart_until = sim::now + 12000; cfun = 0; radio(1); registered_at = restart_until + reg_time; real = modem_mode::COMMAND_MODE; refuse_ppp = false; }
};
extern Module module;
struct DCE {
  modem_mode mode{modem_mode::UNDEF};
  modem_mode get_mode() { return mode; }
  bool cmd_ok(uint32_t t) { if (module.silent()) { sim::advance(t, false); return false; } sim::advance(20, false); return true; }
  bool set_mode(modem_mode m);
  command_result sync() { return cmd_ok(500) ? command_result::OK : command_result::TIMEOUT; }
  command_result at(const std::string &, std::string &, int t) { return cmd_ok(t) ? command_result::OK : command_result::TIMEOUT; }
  template<class F> command_result command(const std::string &c, F f, uint32_t t) {
    std::string cmd = c.substr(0, c.size() - 1); module.sent.push_back(cmd);
    if (!cmd_ok(t)) return command_result::TIMEOUT;
    std::string r = "\r\nOK\r\n";
    if (cmd == "AT+CPIN?") r = module.sim_ready ? "\r\n+CPIN: READY\r\n\r\nOK\r\n" : "\r\n+CME ERROR: SIM failure\r\n";
    if (cmd == "AT+CEREG?") r = module.attached() ? "\r\n+CEREG: 0,1\r\n\r\nOK\r\n" : "\r\n+CEREG: 0,2\r\n\r\nOK\r\n";
    if (cmd == "AT+CREG?") r = "\r\n+CREG: 0,2\r\n\r\nOK\r\n";
    if (cmd == "ATI") module.init++;
    if (cmd == "AT+CFUN=1,1") { if (module.refuse_restart) r = "\r\nERROR\r\n"; else module.restart(); }
    return f(reinterpret_cast<const uint8_t *>(r.data()), r.size());
  }
  command_result ok() { return cmd_ok(1000) ? command_result::OK : command_result::TIMEOUT; }
  command_result set_radio_state(int s) { auto r = ok(); if (r == command_result::OK) module.radio(s); return r; }
  command_result set_pdp_context(PdpContext &) { return ok(); }
  command_result set_echo(bool) { return ok(); }
  command_result config_mobile_termination_error(int) { return ok(); }
  command_result get_network_attachment_state(int &a) { auto r = ok(); if (r == command_result::OK) a = module.attached(); return r; }
  command_result get_signal_quality(int &a, int &b) { a = 20; b = 0; return ok(); }
  command_result get_network_system_mode(int &a) { a = 7; return ok(); }
  command_result set_baud(int) { return ok(); }
  command_result set_flow_control(int, int) { return ok(); }
  command_result set_command_mode() { return ok(); }
  command_result power_down() { auto r = ok(); if (r == command_result::OK) { module.on = false; module.power_downs++; } return r; }
};
}  // namespace esp_modem
