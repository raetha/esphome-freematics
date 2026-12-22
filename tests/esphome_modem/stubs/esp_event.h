#pragma once
#include "esp_netif.h"
using esp_event_base_t=const char*; constexpr int ESP_EVENT_ANY_ID=-1; extern esp_event_base_t IP_EVENT,NETIF_PPP_STATUS; enum{IP_EVENT_PPP_GOT_IP=6,IP_EVENT_PPP_LOST_IP=7};
using handler_t=void(*)(void*,esp_event_base_t,int32_t,void*); namespace sim{extern handler_t ip_h,ppp_h; extern void*harg;}
inline esp_err_t esp_event_handler_register(esp_event_base_t b,int,handler_t h,void*a){(b==IP_EVENT?sim::ip_h:sim::ppp_h)=h;sim::harg=a;return 0;}
