#pragma once
#include "sim.h"
struct esp_modem_uart_term_config{int tx_io_num,rx_io_num,rts_io_num,cts_io_num,rx_buffer_size,tx_buffer_size,event_queue_size,port_num,baud_rate{115200},flow_control;}; struct esp_modem_dte_config_t{int dte_buffer_size; esp_modem_uart_term_config uart_config;}; struct esp_modem_dce_config_t{const char*apn;}; constexpr int ESP_MODEM_FLOW_CONTROL_HW=2;
#define ESP_MODEM_DTE_DEFAULT_CONFIG() {}
#define ESP_MODEM_DCE_DEFAULT_CONFIG(a) {a}
