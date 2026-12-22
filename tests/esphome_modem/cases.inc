  auto online_at = [] { for (auto it = sim::log.rbegin(); it != sim::log.rend(); ++it) if (it->find("WAIT_IP -> CONNECTED") != std::string::npos) return atof(it->c_str()); return -1.0; };
  run("connects", 60000, [] {}); CHECK(conn_n == 1 && module.radio_off == 1 && C->is_connected() && module.restarts == 0);
  run("drop, module fine", 120000, [] { at(40000, [] { lose(); }); }); CHECK(conn_n == 2 && disc_n == 1 && C->is_connected() && module.restarts == 0 && module.init == sync_n);
  printf("   dropped at 40.0, back at %.1f\n", online_at());
#ifdef CASE_REDIAL
  CHECK(module.radio_off == 1 && sync_n == 1 && has("dialling again") && online_at() < 47);
#else
  CHECK(module.radio_off == 2 && sync_n == 2);
#endif
  run("drop, refuses PPP until restarted", 400000, [] { at(40000, [] { module.refuse_ppp = true; lose(); }); });
  printf("   dropped at 40.0, back at %.1f\n", online_at());
#ifdef CASE_RESTART
  CHECK(module.restarts == 1 && module.refusals == 2 && conn_n == 2 && C->is_connected() && App.reboots == 0);
  run("refuses for good: restarts get rarer", 7200000, [] { C->set_reboot_timeout(0); at(1, [] {}); for (uint32_t t = 100; t < 7200000; t += 100) at(t, [] { module.refuse_ppp = true; }); });
  { int gap = 0, prev = 0; std::string gaps; for (auto &l : sim::log) if (l.find("restarting the modem") != std::string::npos) { int t = atoi(l.c_str()); if (prev) { gap = t - prev; gaps += std::to_string(gap) + " "; } prev = t; } printf("   seconds between restarts: %s\n", gaps.c_str()); }
  CHECK(module.refusals >= 32 && module.restarts >= 5 && module.restarts < 25);
  run("modem refuses the restart command", 300000, [] { C->set_reboot_timeout(0); module.refuse_restart = true; at(40000, [] { module.refuse_ppp = true; lose(); }); at(200000, [] { module.refuse_ppp = false; }); });
  CHECK(has("The modem refused the restart") && C->is_connected());
  run("disabled during the restart", 200000, [] { at(40000, [] { module.refuse_ppp = true; lose(); }); at(1000, [] {}); for (uint32_t t = 41000; t < 200000; t += 50) at(t, [] { if (module.restarts == 1 && C->is_enabled() && sim::now < module.restart_until) C->disable(); }); });
  CHECK(C->is_disabled() && module.restarts == 1 && C->ppp_refusals_ == 0 && C->ppp_restarts_ == 0);
  run("no coverage: never restarted", 3600000, [] { C->set_reboot_timeout(0); module.cover = false; }); CHECK(module.restarts == 0 && module.refusals == 0);
  run("PPP starts but gives no address: not restarted", 1200000, [] { C->set_reboot_timeout(0); module.no_ip = true; }); CHECK(module.restarts == 0 && module.dials > 5);
#else
  if (module.restarts == 0) printf("   (never recovers by itself; refused %d times)\n", module.refusals);
#endif
#ifdef CASE_REDIAL
  run("drop with the network gone", 200000, [] { at(40000, [] { module.cover = false; lose(); }); at(90000, [] { module.cover = true; }); });
  CHECK(module.radio_off == 2 && !has("dialling again") && conn_n == 2 && C->is_connected());
  run("redial refused: falls back to the old way once", 200000, [] { at(40000, [] { module.refuse_ppp = true; lose(); }); at(46500, [] { module.refuse_ppp = false; }); });
  CHECK(module.radio_off == 2 && conn_n == 2 && C->is_connected());
  run("redial gets no address: falls back", 300000, [] { at(40000, [] { module.no_ip = true; lose(); }); at(80000, [] { module.no_ip = false; }); });
  CHECK(module.radio_off == 2 && conn_n == 2 && C->is_connected()); printf("   dropped at 40.0, back at %.1f\n", online_at());
  run("disable while connected: no redial", 120000, [] { at(40000, [] { C->disable(); }); }); CHECK(C->is_disabled() && !has("dialling again") && module.radio_off == 2 && module.dials == 1);
  run("drop, then disabled before the teardown", 120000, [] { at(40000, [] { lose(); }); at(40500, [] { C->disable(); }); }); CHECK(C->is_disabled() && module.dials == 1 && !C->redial_);
  run("ten drops in a row", 400000, [] { for (int i = 1; i <= 10; i++) at(30000 * i, [] { lose(); }); }); CHECK(conn_n == 11 && module.radio_off == 1);
#endif
#ifdef CASE_OFF
  auto off_at = [] { for (auto &l : sim::log) if (l.find("Modem switched off") != std::string::npos) return atof(l.c_str()); return -1.0; };
  static uint32_t disabled_at; auto watch = [] { disabled_at = 0; for (uint32_t t = 30000; t < 100000; t += 20) at(t, [] { if (!disabled_at && C->is_disabled()) disabled_at = sim::now; }); };
  run("power off while connected", 100000, [&] { watch(); at(40000, [] { C->power_off(); }); });
  CHECK(module.power_downs == 1 && !module.on && C->is_disabled() && module.radio_off == 2 && disc_n == 1); printf("   off at %.1f, disabled at %.1f\n", off_at(), disabled_at / 1000.0); CHECK(disabled_at / 1000.0 >= off_at() - 0.06);
  run("power off while already disabled", 100000, [&] { watch(); at(30000, [] { C->disable(); }); at(50000, [] { C->power_off(); }); }); CHECK(module.power_downs == 1 && C->is_disabled());
  run("power off while searching", 100000, [&] { module.cover = false; watch(); at(20000, [] { C->power_off(); }); }); CHECK(module.power_downs == 1 && C->is_disabled());
#ifndef USE_MODEM_POWER_KEY
  run("power off a silent modem", 100000, [&] { module.on = false; at(20000, [] { C->power_off(); }); }); CHECK(module.power_downs == 0 && C->is_disabled() && has("not answering, so it was not"));
#endif
  run("never enabled, then power off", 60000, [&] { at(20000, [] { C->power_off(); }); }, false); CHECK(module.power_downs == 1 && C->is_disabled());
  run("power off called before setup", 60000, [&] { C->power_off(); }, false); CHECK(module.power_downs == 1 && C->is_disabled());
  run("enabled again before it was sent", 100000, [&] { at(40000, [] { C->power_off(); }); at(40100, [] { C->enable(); }); }); CHECK(module.power_downs == 0 && C->is_connected());
  run("off, key pressed by the user, enabled", 200000, [&] { at(40000, [] { C->power_off(); }); at(80000, [] { module.on = true; module.cfun = 1; module.real = modem_mode::COMMAND_MODE; C->enable(); }); }); CHECK(C->is_connected() && conn_n == 2);
  run("power off twice", 100000, [&] { at(40000, [] { C->power_off(); C->power_off(); }); at(60000, [] { C->power_off(); }); }); CHECK(module.power_downs == 1 && C->is_disabled());
  { InternalGPIOPin p; ModemComponent c(&p, &p, "X", nullptr, "a"); c.mark_failed("x"); c.power_off(); CHECK(c.is_disabled()); }
#endif
#ifdef USE_MODEM_POWER_KEY
  static InternalGPIOPin key; auto keyed = [] { key = {}; C->set_power_key(&key, 1000, 2000, 5000); };
  run("key: starts switched off", 90000, [&] { keyed(); module.on = false; }); CHECK(C->is_connected() && key.presses == 1);
  run("key: already on, not pressed", 90000, [&] { keyed(); }); CHECK(C->is_connected() && key.presses == 0);
#ifdef CASE_OFF
  run("key: power off, later enable presses it on again", 200000, [&] { keyed(); at(40000, [] { C->power_off(); }); at(80000, [] { C->enable(); }); }); CHECK(C->is_connected() && conn_n == 2 && key.presses == 1 && module.power_downs == 1);
  run("key: power off, stays off", 400000, [&] { keyed(); at(40000, [] { C->power_off(); }); }); CHECK(C->is_disabled() && !module.on && key.presses == 0);
#endif
#ifdef CASE_RESTART
  run("key: refused PPP restarts, no press while it boots", 400000, [&] { keyed(); at(40000, [] { module.refuse_ppp = true; lose(); }); }); CHECK(C->is_connected() && module.restarts == 1); printf("   presses %d, back at %.1f\n", key.presses, online_at());
#endif
#endif
