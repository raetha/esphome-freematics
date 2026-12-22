#pragma once
#include "sim.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"
namespace esphome { namespace setup_priority { constexpr float WIFI = 250; }
class Component { public: virtual ~Component() = default; virtual void setup() {} virtual void loop() {} virtual void dump_config() {} virtual void on_shutdown() {} virtual float get_setup_priority() const { return 0; }
 bool failed{false}, loop_on{true}; std::string status;
 void mark_failed(const char *r) { failed = true; status = r; } bool is_failed() const { return failed; } bool setup_check(bool ok, const char *r = "") { if (!ok) mark_failed(r); return ok; }
 void enable_loop_soon_any_context() { loop_on = true; } void disable_loop() { loop_on = false; } void status_set_warning(const char *s) { status = s; } void status_set_error(const char *s) { status = s; } void status_clear_warning() { status = ""; } void status_clear_error() { status = ""; } }; }
