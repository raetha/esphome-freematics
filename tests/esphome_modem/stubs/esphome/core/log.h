#pragma once
#include "sim.h"
#define ESPHOME_LOG_TAG(n, s) static const char *const n = s
using LogString = char;
#define LOG_STR(x) (x)
#define LOG_STR_LITERAL(x) (x)
#define LOG_STR_ARG(x) (x)
#define LOG_SECRET(x) x
#define YESNO(b) ((b) ? "YES" : "NO")
#define ESP_LOGE(t, ...) sim::logf('E', __VA_ARGS__)
#define ESP_LOGW(t, ...) sim::logf('W', __VA_ARGS__)
#define ESP_LOGI(t, ...) sim::logf('I', __VA_ARGS__)
#define ESP_LOGD(t, ...) sim::logf('D', __VA_ARGS__)
#define ESP_LOGCONFIG(t, ...) sim::logf('C', __VA_ARGS__)
