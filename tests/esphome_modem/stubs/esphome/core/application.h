#pragma once
#include "esphome/core/component.h"
namespace esphome { struct Sched { std::optional<uint32_t> at; std::function<void()> f; template<class F> void set_timeout(void *, uint32_t t, F fn) { at = sim::now + t; f = fn; } void cancel_timeout(void *) { at.reset(); } };
struct AppT { Sched scheduler; int reboots{0}; void reboot() { reboots++; sim::logf('E', "REBOOT"); } std::string get_name() { return "sim"; } }; extern AppT App; }
