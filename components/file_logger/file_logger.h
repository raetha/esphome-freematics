#pragma once

#include <atomic>
#include <cstdio>
#include <memory>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#ifdef USE_FILE_LOGGER_HTTP
#include "esphome/components/web_server_base/web_server_base.h"
#endif

#include "log_line.h"

namespace esphome::file_logger {

class FileLogger;

#ifdef USE_FILE_LOGGER_HTTP
/// Serves the log files over HTTP: /log (the current one) and /log.1 (the
/// one before), behind the web server's password. Runs in the HTTP server's
/// own task, reading the card a block at a time.
class LogDownloadHandler final : public AsyncWebHandler {
 public:
  explicit LogDownloadHandler(FileLogger *parent) : parent_(parent) {}
  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;

 protected:
  FileLogger *parent_;
};
#endif

/// Writes the device's log to a file (on an SD card, sd_card), so what happened
/// away from Wi-Fi can be read later. Lines wait in memory; a low-priority task
/// of its own writes them to the file, so a slow card never holds up the main
/// loop. When the file reaches max_size it becomes <path>.1 and a new one
/// starts, so the log takes at most twice max_size.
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
  void set_buffer_size(uint32_t bytes) { this->buffer_size_ = bytes; }
  void set_flush_interval(uint32_t ms) { this->flush_interval_ = ms; }

  void on_log(uint8_t level, const char *tag, const char *message, size_t message_len);

  /// Empty the log: the writer task deletes both files and starts a new one,
  /// which begins with a line saying so. Lines logged since are kept.
  void clear() { this->clear_now_.store(true); }

#ifdef USE_FILE_LOGGER_HTTP
  void set_web_server(web_server_base::WebServerBase *base) { this->web_server_ = base; }
  /// Sends a log file to an HTTP request (old: the one before the current);
  /// false when another download is under way.
  bool send_file(httpd_req_t *req, bool old);
#endif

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

  TaskHandle_t task_{nullptr};
  const char *path_{""};
  uint32_t max_size_{512 * 1024};
  uint32_t buffer_size_{4096};
  uint32_t flush_interval_{10000};
  uint8_t level_{7};
  bool warned_{false};
  // Held while the files are renamed, and while one is being downloaded.
  Mutex file_lock_;
#ifdef USE_FILE_LOGGER_HTTP
  web_server_base::WebServerBase *web_server_{nullptr};
  LogDownloadHandler handler_{this};
  std::unique_ptr<char[]> chunk_;  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  std::atomic<bool> sending_{false};
#endif
};

template<typename... Ts> class ClearAction final : public Action<Ts...>, public Parented<FileLogger> {
 public:
  void play(const Ts &...x) override { this->parent_->clear(); }
};

}  // namespace esphome::file_logger
