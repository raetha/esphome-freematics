#include "file_logger.h"

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstring>
#include <ctime>

#include <sys/stat.h>
#include <unistd.h>

#include "esphome/core/log.h"
#include "esphome/components/logger/logger.h"

namespace esphome::file_logger {

static const char *const TAG = "file_logger";

// The writer task writes at most this much at a time, outside the lock.
static constexpr size_t WRITE_CHUNK = 512;
// How long the writer task sleeps when there's nothing to write.
static constexpr TickType_t IDLE_WAIT = pdMS_TO_TICKS(200);
// Before a clock is set, lines carry the uptime instead of the date.
static constexpr time_t CLOCK_SET = 1700000000;

void FileLogger::setup() {
  this->ring_.init(this->buffer_size_);
  if (logger::global_logger != nullptr) {
    logger::global_logger->add_log_callback(
        this, [](void *self, uint8_t level, const char *tag, const char *message, size_t message_len) {
          static_cast<FileLogger *>(self)->on_log(level, tag, message, message_len);
        });
  }
  // At idle priority, on either core: it only drains the buffer, in time the
  // loop and the network leave, so a slow or failing card holds up nothing
  // but itself (lines that don't fit while it's behind are counted as dropped).
  if (xTaskCreate(writer_task_, "file_logger", 4096, this, tskIDLE_PRIORITY, &this->task_) != pdPASS)
    this->mark_failed(LOG_STR("Couldn't start the writer task"));
}

void FileLogger::on_log(uint8_t level, const char *tag, const char *message, size_t message_len) {
  if (level > this->level_ || (this->only_tag_ != nullptr && strcmp(tag, this->only_tag_) != 0) ||
      (this->skip_tag_ != nullptr && strcmp(tag, this->skip_tag_) == 0))
    return;
  // Called from the main loop only (the logger hands other tasks' lines over to
  // it). It must not log.
  char line[320];
  size_t n = 0;
  time_t t = ::time(nullptr);
  if (t >= CLOCK_SET) {
    struct tm tm;
    gmtime_r(&t, &tm);
    n = strftime(line, sizeof(line), "%Y-%m-%d %H:%M:%SZ ", &tm);
  } else {
    n = snprintf(line, sizeof(line), "+%" PRIu32 "s ", millis() / 1000);
  }
  n += filelog::clean_line(message, message_len, line + n, sizeof(line) - n - 1);
  line[n++] = '\n';

  LockGuard guard(this->lock_);
  if (this->dropped_ != 0) {
    char note[48];
    int m = snprintf(note, sizeof(note), "[%" PRIu32 " log lines dropped]\n", this->dropped_);
    if (m > 0 && this->ring_.push(note, m))
      this->dropped_ = 0;
  }
  if (this->dropped_ != 0 || !this->ring_.push(line, n))
    this->dropped_++;
  // A warning or an error may come just before a power cut or a hang: onto the card at once
  if (level <= ESPHOME_LOG_LEVEL_WARN)
    this->sync_now_.store(true);
}

// The main loop only reports the writer task's state.
void FileLogger::loop() {
  bool trouble = !this->is_open_.load() || this->failed_.load();
  if (trouble && !this->warned_) {
    this->status_set_warning(LOG_STR("Can't write the log file (no card?)"));
    this->warned_ = true;
  } else if (!trouble && this->warned_) {
    this->status_clear_warning();
    this->warned_ = false;
  }
}

void FileLogger::writer_task_(void *self) { static_cast<FileLogger *>(self)->write_loop_(); }

bool FileLogger::open_() {
  this->file_ = fopen(this->path_, "a");
  this->is_open_.store(this->file_ != nullptr);
  return this->file_ != nullptr;
}

void FileLogger::on_shutdown() {
  if (this->file_ == nullptr)
    return;
  // The writer task writes what's waiting and syncs it; wait up to half a
  // second for it (shutdown is the one place a short wait is acceptable).
  this->sync_now_.store(true);
  for (int i = 0; i < 50 && this->sync_now_.load(); i++)
    vTaskDelay(pdMS_TO_TICKS(10));
}

void FileLogger::write_loop_() {
  char chunk[WRITE_CHUNK];
  TickType_t last_open_try = 0;
  TickType_t last_sync = xTaskGetTickCount();
  bool unsynced = false;
  for (;;) {
    TickType_t now = xTaskGetTickCount();
    if (this->file_ == nullptr) {
      // No card, or it failed: try again every minute.
      if ((last_open_try != 0 && now - last_open_try < pdMS_TO_TICKS(60000)) || !this->open_()) {
        last_open_try = now == 0 ? 1 : now;
        vTaskDelay(pdMS_TO_TICKS(1000));
        continue;
      }
      this->failed_.store(false);
    }

    if (this->clear_now_.exchange(false)) {
      this->clear_files_();
      unsynced = false;
      if (this->file_ == nullptr)
        continue;
    }

    size_t n = 0;
    {
      LockGuard guard(this->lock_);
      const char *data;
      n = std::min(this->ring_.peek(&data), WRITE_CHUNK);
      memcpy(chunk, data, n);
      this->ring_.consume(n);
    }
    if (n != 0) {
      if (fwrite(chunk, 1, n, this->file_) != n) {
        fclose(this->file_);
        this->file_ = nullptr;
        this->is_open_.store(false);
        this->failed_.store(true);
        continue;
      }
      this->written_.fetch_add(n);
      unsynced = true;
      continue;  // more may be waiting
    }

    if (!unsynced)
      this->sync_now_.store(false);  // nothing waiting: a shutdown needn't wait
    if (unsynced && (this->sync_now_.load() || now - last_sync >= pdMS_TO_TICKS(this->flush_interval_))) {
      // Everything waiting is written: make it survive a power cut.
      fflush(this->file_);
      fsync(fileno(this->file_));
      unsynced = false;
      last_sync = now;
      this->sync_now_.store(false);
      long size = ftell(this->file_);  // NOLINT(google-runtime-int): ftell's own type
      uint32_t limit = this->hold_rotation_.load() ? 2 * this->max_size_ : this->max_size_;
      if (size >= static_cast<long>(limit))  // NOLINT(google-runtime-int)
        this->rotate_();
    }
    vTaskDelay(IDLE_WAIT);
  }
}

void FileLogger::rotate_() {
  LockGuard guard(this->file_lock_);  // not while a reader has a file open
  this->generation_.fetch_add(1);
  fclose(this->file_);
  this->file_ = nullptr;
  char old[72];
  snprintf(old, sizeof(old), "%s.1", this->path_);
  remove(old);
  if (rename(this->path_, old) != 0)
    ESP_LOGW(TAG, "Can't rotate %s: %s", this->path_, strerror(errno));
  this->open_();
}

void FileLogger::clear_files_() {
  LockGuard guard(this->file_lock_);  // not while a reader has a file open
  this->generation_.fetch_add(1);
  fclose(this->file_);
  this->file_ = nullptr;
  char old[72];
  snprintf(old, sizeof(old), "%s.1", this->path_);
  remove(old);
  remove(this->path_);
  if (!this->open_()) {
    this->failed_.store(true);
    return;
  }
  // Said in the file itself: a line logged now could be written before the
  // files go, and be cleared with them.
  static const char NOTE[] = "[log cleared]\n";
  if (fwrite(NOTE, 1, sizeof(NOTE) - 1, this->file_) == sizeof(NOTE) - 1) {
    fflush(this->file_);
    fsync(fileno(this->file_));
  }
}

void FileLogger::dump_config() {
  uint32_t dropped;
  {
    LockGuard guard(this->lock_);
    dropped = this->dropped_;
  }
  ESP_LOGCONFIG(TAG,
                "File logger:\n"
                "  Path: %s (%s)\n"
                "  Max size: %" PRIu32 " bytes, then %s.1\n"
                "  Written since boot: %" PRIu32 " bytes; dropped lines waiting: %" PRIu32,
                this->path_, this->is_open_.load() ? "open" : "not open", this->max_size_, this->path_,
                this->written_.load(), dropped);
}

void FileLogger::file_path_(uint8_t file, char *out, size_t size) const {
  snprintf(out, size, file == 0 ? "%s" : "%s.1", this->path_);
}

uint32_t FileLogger::file_size(uint8_t file) {
  char path[72];
  this->file_path_(file, path, sizeof(path));
  LockGuard guard(this->file_lock_);
  struct stat st{};
  if (stat(path, &st) != 0) {
    if (errno != ENOENT)
      ESP_LOGW(TAG, "Can't read the size of %s: %s", path, strerror(errno));
    return 0;
  }
  return static_cast<uint32_t>(st.st_size);
}

int FileLogger::read(uint8_t file, uint32_t offset, uint8_t *buf, size_t max) {
  char path[72];
  this->file_path_(file, path, sizeof(path));
  LockGuard guard(this->file_lock_);
  FILE *f = fopen(path, "r");
  if (f == nullptr)
    return -1;
  int n = -1;
  if (fseek(f, static_cast<long>(offset), SEEK_SET) == 0)  // NOLINT(google-runtime-int)
    n = static_cast<int>(fread(buf, 1, max, f));
  fclose(f);
  return n;
}

}  // namespace esphome::file_logger
