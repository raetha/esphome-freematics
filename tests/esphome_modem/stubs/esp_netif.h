#pragma once
#include "sim.h"
struct esp_ip4_addr_t{uint32_t addr;}; struct esp_netif_ip_info_t{esp_ip4_addr_t ip,netmask,gw;}; struct esp_netif_t{}; struct esp_netif_config_t{}; struct ip_event_got_ip_t{esp_netif_ip_info_t ip_info;};
struct esp_netif_dns_info_t{ struct{ struct{ esp_ip4_addr_t ip4;} u_addr;} ip;}; enum esp_netif_dns_type_t{ESP_NETIF_DNS_MAIN,ESP_NETIF_DNS_BACKUP};
#define ESP_NETIF_DEFAULT_PPP() {}
#define IPSTR "%u"
#define IP2STR(x) ((unsigned)(x)->addr)
inline esp_netif_t*esp_netif_new(esp_netif_config_t*){static esp_netif_t n;return &n;}
inline esp_err_t esp_netif_get_ip_info(esp_netif_t*,esp_netif_ip_info_t*i){*i={};return 0;} inline esp_err_t esp_netif_get_dns_info(esp_netif_t*,esp_netif_dns_type_t,esp_netif_dns_info_t*){return 0;}
inline const char *esp_err_to_name(int) { return "err"; }
