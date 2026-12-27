#pragma once

#include <atomic>
#include <cstdio>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#include "log_line.h"

namespace esphome::file_logger {

/// Writes the device's log to a file (on an SD card, sd_card), so what happened
/// away from Wi-Fi can be read later. Lines wait in memory; a low-priority task
/// of its own writes them to the file, so a slow card never holds up the main
/// loop. When the file reaches max_size it becomes <path>.1 and a new one
/// starts, so the log takes at most twice max_size (three times, while an
/// upload holds rotation).
class FileLogger final : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  /// Before a planned restart or deep sleep: let the writer task write and sync what's waiting.
  void on_shutdown() override;
  // After the file systems are mounted.
  float get_setup_priority() const override { return setup_priority::IO; }

  void set_path(const char *path) { this->path_ = path; }
  void set_max_size(uint32_t bytes) { this->max_size_ = bytes; }
  void set_level(uint8_t level) { this->level_ = level; }
  /// Only this tag's lines go to the file, or all but this tag's.
  void set_only_tag(const char *tag) { this->only_tag_ = tag; }
  void set_skip_tag(const char *tag) { this->skip_tag_ = tag; }
  void set_buffer_size(uint32_t bytes) { this->buffer_size_ = bytes; }
  void set_flush_interval(uint32_t ms) { this->flush_interval_ = ms; }

  void on_log(uint8_t level, const char *tag, const char *message, size_t message_len);

  /// Empty the log: the writer task deletes both files and starts a new one,
  /// which begins with a line saying so. Lines logged since are kept.
  void clear() { this->clear_now_.store(true); }

  /// Reading the files elsewhere (an upload): file 0 is the current one, 1
  /// the one before. Each call opens the file, so a read never sees a file
  /// renamed under it; generation() tells a reader when the files were
  /// rotated or cleared since it started, so its offsets mean something else.
  /// Both run in the caller's task and wait for the card (a few ms each).
  /// The file's size now; 0 when there's none.
  uint32_t file_size(uint8_t file);
  /// Up to max bytes from offset; the count read, or -1 when it can't be read.
  int read(uint8_t file, uint32_t offset, uint8_t *buf, size_t max);
  uint32_t generation() const { return this->generation_.load(); }
  /// Have what's waiting written and synced soon (before a reader starts).
  void sync() { this->sync_now_.store(true); }
  /// While a reader goes through the files (an upload), the current one isn't
  /// rotated at max_size, only at twice that.
  void hold_rotation(bool hold) { this->hold_rotation_.store(hold); }

 protected:
  static void writer_task_(void *self);
  void write_loop_();
  bool open_();
  void rotate_();
  void clear_files_();

  // Shared between the main loop (on_log) and the writer task.
  Mutex lock_;
  filelog::ByteRing ring_;
  uint32_t dropped_{0};

  // The writer task's own; read elsewhere only for status.
  FILE *file_{nullptr};
  std::atomic<bool> is_open_{false};
  std::atomic<bool> failed_{false};
  std::atomic<uint32_t> written_{0};
  std::atomic<bool> sync_now_{false};
  std::atomic<bool> clear_now_{false};
  std::atomic<bool> hold_rotation_{false};
  std::atomic<uint32_t> generation_{0};  // goes up when the files are rotated or cleared

  TaskHandle_t task_{nullptr};
  const char *path_{""};
  const char *only_tag_{nullptr};
  const char *skip_tag_{nullptr};
  uint32_t max_size_{512 * 1024};
  uint32_t buffer_size_{4096};
  uint32_t flush_interval_{10000};
  uint8_t level_{7};
  bool warned_{false};
  // Held while the files are renamed or deleted, and while one is read.
  Mutex file_lock_;
  void file_path_(uint8_t file, char *out, size_t size) const;
};

template<typename... Ts> class ClearAction final : public Action<Ts...>, public Parented<FileLogger> {
 public:
  void play(const Ts &...x) override { this->parent_->clear(); }
};

}  // namespace esphome::file_logger
