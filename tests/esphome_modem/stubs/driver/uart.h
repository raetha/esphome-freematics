#pragma once
#include "sim.h"
using uart_port_t=int; constexpr int UART_NUM_0=0, UART_NUM_MAX=3; constexpr uint32_t UART_SIGNAL_TXD_INV=1,UART_SIGNAL_RXD_INV=2,UART_SIGNAL_RTS_INV=4,UART_SIGNAL_CTS_INV=8;
inline bool uart_is_driver_installed(int){return false;} inline esp_err_t uart_set_baudrate(int,int){return 0;} inline esp_err_t uart_wait_tx_done(int,uint32_t){return 0;} inline esp_err_t uart_set_line_inverse(int,uint32_t){return 0;}
