#pragma once
#include "sim.h"
namespace esphome { struct ESPPreferenceObject { template<class T> bool load(T*){return false;} template<class T> bool save(const T*){return true;} bool sync(){return true;} }; struct Prefs { template<class T> ESPPreferenceObject make_preference(uint32_t){return {};} }; extern Prefs *global_preferences; }
