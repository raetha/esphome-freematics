// The log upload: the card's log files sent to Home Assistant in chunks when
// it asks ("L"), between batches, picking up where it stopped.
#include "compact_gps_uplink.h"

#ifdef USE_FILE_LOGGER

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include <esp_heap_caps.h>

#include "esphome/core/log.h"

namespace esphome::compact_gps_uplink {

static const char *const TAG = "compact_gps_uplink";

// What a failed post's error means, in words for the log.
static const char *failure_words(esp_err_t err) {
  switch (err) {
    case ESP_ERR_HTTP_CONNECT:
      return "couldn't connect (refused, unreachable or no name)";
    case ESP_ERR_HTTP_WRITE_DATA:
      return "the connection stopped taking data while sending";
    case ESP_ERR_HTTP_EAGAIN:
      return "timed out: nothing moved for 20 s";
    case ESP_ERR_HTTP_FETCH_HEADER:
      return "sent, but no answer came";
    default:
      return esp_err_to_name(err);
  }
}

void CompactGpsTransport::start_upload_(uint32_t now, bool fresh) {
  this->log_->sync();
  this->upload_.fresh = fresh;
  this->upload_.active = true;
  this->upload_.paused = false;
  this->upload_.resting = false;
  this->upload_.in_flight = false;
  this->upload_.generation = this->log_->generation();
  this->begin_file_(1);
  this->upload_.retry_at = now;
  this->upload_.started = now;
  this->upload_.run_started = now;
  this->upload_.bytes = 0;
  this->upload_.failures = 0;
  this->upload_.good_run = 0;
  // While it's sent, the log isn't rotated (it would begin again)
  this->log_->hold_rotation(true);
  // Which way it goes is logged once the local address is known
  ESP_LOGI(TAG, "Uploading the log to Home Assistant over Wi-Fi (%" PRIu32 " + %" PRIu32 " bytes)", this->upload_.size,
           std::min(this->log_->file_size(0), LOG_UPLOAD_MAX));
}

bool CompactGpsTransport::fill_chunk_(void *ctx, size_t pos, uint8_t *out, size_t len) {
  auto *self = static_cast<CompactGpsTransport *>(ctx);
  const auto &up = self->upload_;
  // Less than asked where the file had bytes: it can't be read
  return self->log_->read(up.file, up.base + up.offset + pos, out, len) == static_cast<int>(len);
}

void CompactGpsTransport::begin_file_(uint8_t file) {
  uint32_t size = this->log_->file_size(file);
  this->upload_.file = file;
  this->upload_.offset = 0;
  this->upload_.size = std::min(size, LOG_UPLOAD_MAX);
  this->upload_.base = size - this->upload_.size;
  if (this->upload_.base > 0)
    ESP_LOGI(TAG, "Log upload: file %u is %" PRIu32 " bytes; sending its last %" PRIu32, file, size,
             this->upload_.size);
}

void CompactGpsTransport::go_on_at_(uint32_t now, uint8_t file, uint32_t offset) {
  auto &up = this->upload_;
  uint32_t size1 = up.file == 1 ? up.size : 0;  // file 1's part, sent before file 0
  this->begin_file_(file);
  // The current file only grows, but past LOG_UPLOAD_MAX the part sent slides
  // along it: then its offsets mean something else, and it begins again.
  if (offset > up.size || (file == 0 && up.base > 0 && offset > 0)) {
    ESP_LOGI(TAG, "Log upload: can't go on where Home Assistant is; beginning again");
    this->start_upload_(now, true);
    return;
  }
  up.offset = offset;
  up.bytes = (file == 0 ? size1 : 0) + offset;
  ESP_LOGI(TAG, "Log upload: going on at file %u, %" PRIu32 " KB in", file, offset / 1024);
}

void CompactGpsTransport::end_upload_(uint32_t now, const char *why, bool pause) {
  ESP_LOGI(TAG, "Log upload %s: %" PRIu32 " bytes in %" PRIu32 " s", why, this->upload_.bytes,
           (now - this->upload_.started) / 1000);
  this->upload_.active = false;
  this->upload_.paused = pause;
  this->upload_.paused_at = now;
  this->upload_.in_flight = false;
  this->log_->hold_rotation(false);
}

void CompactGpsTransport::upload_background_(uint32_t now, bool may_start) {
  if (this->log_ == nullptr)
    return;
  auto &up = this->upload_;
  if (up.in_flight) {
    char answer[WebhookPoster::ANSWER_MAX + 1];
    int status = this->poster_.take_result(answer);
    if (status == 0)
      return;
    up.in_flight = false;
    if (status == WebhookPoster::FILL_FAILED) {
      ESP_LOGW(TAG, "Log upload: can't read the card");
      this->end_upload_(now, "stopped");
      return;
    }
    if (up.local && status < 0 && this->local_stalls_ < LOCAL_STALLS_MAX) {
      // The local address has taken chunks: a stall on the home network is
      // tried again there (the cloud's relay is slower still), a few times
      this->local_stalls_++;
      ESP_LOGW(TAG, "Log upload: the local address stalled (%s); trying it again in 10 s",
               failure_words(this->poster_.last_error()));
      up.retry_at = now + 10000;
      return;
    }
    if (up.local && status < 0) {
      // Not Home Assistant's network (or it's down): Home Assistant Link
      // from here, the same chunk at once, where the upload was
      this->local_failed_(failure_words(this->poster_.last_error()));
      return;
    }

    if (status == 409) {
      // Not the chunk Home Assistant expects: it says where to go on (an
      // upload begun before this wake), or it lost the place (it restarted).
      uint8_t file = 0;
      uint32_t offset = 0;
      if (::trackcodec::compact_log_position(answer, &file, &offset)) {
        this->go_on_at_(now, file, offset);
      } else {
        ESP_LOGW(TAG, "Home Assistant lost the upload's place: beginning again");
        this->start_upload_(now, true);
      }
      return;
    }
    if (status < 200 || status >= 300)
      up.good_run = 0;
    if (status != 429 && (status < 200 || status >= 300) && this->chunk_max_ > LOG_CHUNK_PROVEN) {
      // Larger than chunks known to get through: maybe too large for something on the way
      this->chunk_max_ /= 2;
      if (status < 0) {
        ESP_LOGW(TAG, "Log upload: a %u-byte chunk failed after %" PRIu32 " s: %s; sending %u bytes at a time",
                 (unsigned) (2 * this->chunk_max_), this->poster_.took_ms() / 1000,
                 failure_words(this->poster_.last_error()), (unsigned) this->chunk_max_);
      } else {
        ESP_LOGW(TAG, "Log upload: a %u-byte chunk failed (HTTP %d); sending %u bytes at a time",
                 (unsigned) (2 * this->chunk_max_), status, (unsigned) this->chunk_max_);
      }
      up.retry_at = now + 10000;
      return;
    }
    if (status == 413 && this->chunk_max_ > LOG_CHUNK_MIN) {
      this->chunk_max_ /= 2;
      ESP_LOGW(TAG, "Log upload: a chunk was too large on its way to Home Assistant; sending %u bytes at a time",
               (unsigned) this->chunk_max_);
      return;  // the same place again, smaller
    }
    if (status == 429) {
      // Too many requests for something on the way: the same place again later.
      ESP_LOGW(TAG, "Log upload: asked to slow down; going on in 60 s");
      up.retry_at = now + 60000;
      return;
    }
    if (status >= 400 && status < 500) {
      // Not a chunk Home Assistant can take: sending it again won't help.
      ESP_LOGW(TAG, "Home Assistant refused a log chunk (HTTP %d)", status);
      this->end_upload_(now, "stopped");
      this->log_wanted_ = false;  // until the next batch's answer asks again
      return;
    }
    if (status < 200 || status >= 300) {
      // Each failure in a row waits twice as long, so a link that keeps
      // stalling isn't tried every few seconds for hours
      if (up.failures < 16)
        up.failures++;
      uint32_t wait = std::min<uint32_t>(10000u << std::min<uint8_t>(up.failures - 1, 5), LOG_RETRY_MAX);
      if (status < 0) {
        ESP_LOGW(TAG,
                 "Log upload: %s, after %" PRIu32 " s (free memory %u, largest block %u); next try in %" PRIu32 " s",
                 failure_words(this->poster_.last_error()), this->poster_.took_ms() / 1000,
                 (unsigned) this->poster_.heap_free(), (unsigned) this->poster_.heap_block(), wait / 1000);
        // A write that stalled held its whole chunk in memory meanwhile: smaller ones hold less
        if (this->poster_.last_error() != ESP_ERR_HTTP_CONNECT && this->chunk_max_ > 2048) {
          this->chunk_max_ /= 2;
          ESP_LOGI(TAG, "Log upload: sending %u bytes at a time", (unsigned) this->chunk_max_);
        }
      } else {
        ESP_LOGW(TAG, "Log upload: HTTP %d from Home Assistant after %" PRIu32 " s; next try in %" PRIu32 " s", status,
                 this->poster_.took_ms() / 1000, wait / 1000);
      }
      up.retry_at = now + wait;
      if (up.failures >= LOG_FAILURES_REST) {
        this->end_upload_(now, "resting: the link keeps failing; on from here at the next wake, or in 30 min", true);
        up.resting = true;
        up.rest_until = now + LOG_REST;
      }
      return;
    }
    up.failures = 0;
    if (this->chunk_max_ < LOG_CHUNK && ++up.good_run >= LOG_GROW_AFTER) {
      this->chunk_max_ = std::min(2 * this->chunk_max_, LOG_CHUNK);
      up.good_run = 0;
      ESP_LOGI(TAG, "Log upload: sending %u bytes at a time", (unsigned) this->chunk_max_);
    }
    this->take_answer_(answer);
    up.fresh = false;
    if (up.local)
      this->local_stalls_ = 0;
    if (this->poster_.first_error() != ESP_OK) {
      ESP_LOGD(TAG, "Log chunk at file %u, %" PRIu32 " KB: %" PRIu32 " ms, sent again on a new connection after %s",
               up.file, up.offset / 1024, this->poster_.took_ms(), esp_err_to_name(this->poster_.first_error()));
    } else {
      ESP_LOGD(TAG, "Log chunk at file %u, %" PRIu32 " KB: %" PRIu32 " ms", up.file, up.offset / 1024,
               this->poster_.took_ms());
    }
    if ((up.bytes + up.len) / (256 * 1024) != up.bytes / (256 * 1024))
      ESP_LOGI(TAG, "Log upload: %" PRIu32 " KB sent in %" PRIu32 " s (free memory %u, largest block %u)",
               (up.bytes + up.len) / 1024, (now - up.started) / 1000,
               (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
               (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    up.bytes += up.len;
    up.offset += up.len;
    if (up.offset >= up.size) {
      if (up.file == 0) {
        this->end_upload_(now, this->log_wanted_ ? "sent, but Home Assistant still asks for it" : "done");
        // Not again before the next batch's answer asks for it.
        this->log_wanted_ = false;
        return;
      }
      this->begin_file_(0);
    }
    if (!this->log_wanted_)
      this->end_upload_(now, "withdrawn by Home Assistant");
    return;
  }
  if (!up.active) {
    if (!this->log_wanted_ || !may_start || !on_wifi())
      return;
    if (up.resting) {
      if (static_cast<int32_t>(now - up.rest_until) < 0)
        return;
      up.resting = false;
      up.failures = 0;  // another round of tries
    }
    if (up.paused && this->log_->generation() == up.generation) {
      // Back on Wi-Fi: on from where it was (Home Assistant kept its place).
      ESP_LOGI(TAG, "Log upload: going on at %" PRIu32 " KB", up.bytes / 1024);
      up.active = true;
      up.paused = false;
      up.run_started = now;
      this->log_->hold_rotation(true);
    } else {
      this->start_upload_(now);
    }
  }
  if (!on_wifi()) {
    // Never over cellular: it goes on once it's back on Wi-Fi.
    this->end_upload_(now, "paused: off Wi-Fi", true);
    return;
  }
  if (!may_start || !this->poster_.idle() || static_cast<int32_t>(now - up.retry_at) < 0)
    return;
  size_t free_now = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  size_t block_now = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (free_now < LOG_MEMORY_FREE || block_now < LOG_MEMORY_BLOCK) {
    // Records and the rest of the device come first: the log waits
    ESP_LOGI(TAG, "Log upload: waiting for memory (free %u, largest block %u); next try in 30 s", (unsigned) free_now,
             (unsigned) block_now);
    up.retry_at = now + 30000;
    return;
  }
  if (now - up.run_started >= LOG_RUN_MAX) {
    this->end_upload_(now, "resting after 20 minutes; on from here at the next wake, or in 30 min", true);
    up.resting = true;
    up.rest_until = now + LOG_REST;
    return;
  }
  if (this->log_->generation() != up.generation) {
    // Cleared (rotation waits for the upload): offsets mean something else now.
    ESP_LOGI(TAG, "The log was cleared or rotated during its upload: beginning again");
    this->start_upload_(now, true);
  }
  // The poster's task reads the chunk from the card (a few ms to tens of ms),
  // so the main loop doesn't wait for it; an empty file is the header alone.
  size_t header = ::trackcodec::compact_log_header(this->log_head_, up.file, up.offset, up.size, up.fresh);
  size_t len = up.offset < up.size ? std::min<size_t>(this->chunk_max_, up.size - up.offset) : 0;
  bool local = this->use_local_();
  if (this->poster_.post_filled(this->log_head_, header, len, &CompactGpsTransport::fill_chunk_, this, local)) {
    up.len = static_cast<uint32_t>(len);
    up.in_flight = true;
    up.local = local;
  }
}

}  // namespace esphome::compact_gps_uplink

#endif  // USE_FILE_LOGGER
