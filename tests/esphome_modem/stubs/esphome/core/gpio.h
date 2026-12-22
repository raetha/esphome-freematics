#pragma once
#include "sim.h"
namespace esphome { struct InternalGPIOPin { bool s{false}; int presses{0}; int get_pin(){return 1;} bool is_inverted(){return false;} void setup(){} void digital_write(bool b); }; }
#define LOG_PIN(a,b)
