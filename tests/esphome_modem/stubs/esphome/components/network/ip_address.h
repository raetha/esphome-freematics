#pragma once
#include "esp_netif.h"
#include <array>
namespace esphome::network { constexpr size_t IP_ADDRESS_BUFFER_SIZE=40; struct IPAddress { IPAddress()=default; template<class T> IPAddress(T*){} const char*str_to(char*b){strcpy(b,"ip");return b;} }; using IPAddresses=std::array<IPAddress,5>; }
