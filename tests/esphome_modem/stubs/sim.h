#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
struct SimEnd {};
namespace sim {
extern uint32_t now; extern bool notified; extern std::multimap<uint32_t, std::function<void()>> events;
extern std::vector<std::string> log; extern bool verbose;
void advance(uint32_t ms, bool wakeable);
void logf(char l, const char *fmt, ...);
}
using TickType_t = uint32_t; using esp_err_t = int;
constexpr int ESP_OK = 0; constexpr int pdTRUE = 1; constexpr TickType_t portMAX_DELAY = 0xFFFFFFFF;
#define pdMS_TO_TICKS(x) (x)
inline uint32_t ulTaskNotifyTake(int, TickType_t w) { sim::advance(w, true); sim::notified = false; return 1; }
inline void xTaskNotifyGive(void *) { sim::notified = true; }
