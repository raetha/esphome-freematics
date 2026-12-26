#pragma once
// Just enough of ESPHome to run freematics_link on the host, with a clock the
// test moves (tests/cpp/link_sim.cpp).
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>

extern uint32_t g_now;
extern bool g_log;

#define ESP_LOG_HOST(level, tag, format, ...) \
  do { \
    if (g_log) \
      std::printf("%8.1f [" level "] " format "\n", g_now / 1000.0, ##__VA_ARGS__); \
  } while (0)
#define ESP_LOGE(tag, ...) ESP_LOG_HOST("E", tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) ESP_LOG_HOST("W", tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) ESP_LOG_HOST("I", tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) ESP_LOG_HOST("D", tag, __VA_ARGS__)
#define ESP_LOGV(tag, ...) \
  do { \
  } while (0)
#define ESP_LOGCONFIG(tag, ...) ESP_LOG_HOST("C", tag, __VA_ARGS__)
#define LOG_PIN(...) \
  do { \
  } while (0)
#define LOG_STR_LITERAL(s) (s)
#define YESNO(b) ((b) ? "YES" : "NO")
#define ONOFF(b) ((b) ? "ON" : "OFF")

namespace esphome {
struct LogString;
#define LOG_STR(s) (reinterpret_cast<const LogString *>(s))
#define LOG_STR_ARG(s) (reinterpret_cast<const char *>(s))

namespace setup_priority {
static constexpr float DATA = 600.0f;
}
class Component {
 public:
  virtual ~Component() = default;
  virtual void setup() {}
  virtual void loop() {}
  virtual void dump_config() {}
  virtual float get_setup_priority() const { return 0; }
};
struct Application {
  uint32_t get_loop_component_start_time() const { return g_now; }
};
extern Application App;

class GPIOPin {
 public:
  virtual ~GPIOPin() = default;
  virtual void setup() = 0;
  virtual void digital_write(bool value) = 0;
};

inline uint32_t fnv1_hash(const char *s) {
  uint32_t h = 2166136261UL;
  for (; *s != '\0'; s++)
    h = (h * 16777619UL) ^ static_cast<uint8_t>(*s);
  return h;
}
inline uint16_t encode_uint16(uint8_t a, uint8_t b) { return static_cast<uint16_t>(a << 8 | b); }
inline uint32_t encode_uint32(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  return static_cast<uint32_t>(a) << 24 | static_cast<uint32_t>(b) << 16 | static_cast<uint32_t>(c) << 8 | d;
}

struct ESPPreferenceObject {
  template<typename T> bool load(T *value) { return false; }
  template<typename T> bool save(const T *value) { return true; }
};
struct ESPPreferences {
  template<typename T> ESPPreferenceObject make_preference(uint32_t hash) { return {}; }
};
extern ESPPreferences *global_preferences;

template<typename... Ts> class Trigger {
 public:
  void trigger(const Ts &...x) {}
};
template<typename... Ts> class Action {
 public:
  virtual ~Action() = default;
  virtual void play(const Ts &...x) = 0;
};
template<typename T> class Parented {
 protected:
  T *parent_{nullptr};
};
}  // namespace esphome
