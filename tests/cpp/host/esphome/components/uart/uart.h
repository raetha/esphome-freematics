#pragma once
#include "esphome/core/host.h"
namespace esphome::uart {
class UARTComponent {
 public:
  virtual ~UARTComponent() = default;
  virtual void write_str(const char *text) = 0;
  virtual size_t available() = 0;
  virtual bool read_byte(uint8_t *data) = 0;
};
class UARTDevice {
 public:
  void set_uart_parent(UARTComponent *parent) { this->parent_ = parent; }
  void write_str(const char *text) { this->parent_->write_str(text); }
  size_t available() { return this->parent_->available(); }
  bool read_byte(uint8_t *data) { return this->parent_->read_byte(data); }

 protected:
  UARTComponent *parent_{nullptr};
};
}  // namespace esphome::uart
