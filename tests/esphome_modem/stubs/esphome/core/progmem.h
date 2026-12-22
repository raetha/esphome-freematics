#pragma once
#include "sim.h"
template<class... A> struct TableImpl{};
#define PROGMEM_STRING_TABLE(N, ...) struct N { template<class I> static const char *get_log_str(I e) { int i = static_cast<int>(e); static const char *const t[] = {__VA_ARGS__}; constexpr int n = sizeof(t)/sizeof(*t); return t[i >= 0 && i < n ? i : n - 1]; } }
