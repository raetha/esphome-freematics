#pragma once
#include "sim.h"
namespace esphome { struct StaticTask { void (*fn)(void*){nullptr}; void*a{nullptr}; bool create(void(*f)(void*),const char*,uint32_t,void*p,int,bool){fn=f;a=p;return true;} bool is_created()const{return fn!=nullptr;} void*get_handle(){return this;} }; }
