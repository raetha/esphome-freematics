#pragma once
#include "sim.h"
namespace esphome { inline uint32_t millis() { return sim::now; } inline void delay(uint32_t ms) { sim::advance(ms, false); } inline uint32_t fnv1_hash(const char *) { return 1; }
template<class S> class LazyCallbackManager; template<class... A> class LazyCallbackManager<void(A...)> { std::vector<std::function<void(A...)>> v; public: template<class F> void add(F &&f) { v.emplace_back(f); } void call(A... a) { for (auto &f : v) f(a...); } }; }
