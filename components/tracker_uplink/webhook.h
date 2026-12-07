#pragma once

#include "esphome/core/defines.h"

#ifdef USE_UPLINK_WEBHOOK

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include <esp_http_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "transport.h"

#ifdef USE_FILE_LOGGER
#include "esphome/components/file_logger/file_logger.h"
#endif

namespace esphome::tracker_uplink {

/// Posts a body to an HTTPS URL (a Home Assistant webhook) from a task of its
/// own, so the main loop never waits for DNS, TCP, TLS or the server. One
/// request at a time; the connection is kept open between requests when the
/// server allows, and a TLS session ticket shortens the next handshake when it
/// doesn't.
class WebhookPoster {
 public:
  /// Allocate the body buffer and start the task. Call once, from setup().
  bool start(const std::string &url, size_t max_body);
  /// Whether a post can be made now.
  bool idle() const { return this->state_.load() == IDLE; }
  /// Post the body as base64 text (see compact.h). False when a post is under
  /// way or it's too big.
  bool post(const uint8_t *body, size_t len);
  /// Fills the rest of a body, in the poster's task (a read from a card, kept
  /// off the main loop): the bytes written to out (at most max), or -1.
  using Fill = int (*)(void *ctx, uint8_t *out, size_t max);
  /// Post body's first head bytes and what fill adds after them (body has
  /// room for head + max). The result is FILL_FAILED when fill fails;
  /// last_filled() says how much it added.
  bool post_filled(uint8_t *body, size_t head, size_t max, Fill fill, void *ctx);
  static constexpr int FILL_FAILED = -2;
  size_t last_filled() const { return this->filled_.load(); }
  /// Free memory, and its largest block, when the last post failed.
  size_t heap_free() const { return this->heap_free_.load(); }
  size_t heap_block() const { return this->heap_block_.load(); }
  /// How long the last post took (a failure with its retry on a new connection).
  uint32_t took_ms() const { return this->took_ms_.load(); }
  /// How the last post's first try went (ESP_OK, or why it was sent again).
  esp_err_t first_error() const { return this->first_error_.load(); }
  /// While a post runs, 0; once it's done, its HTTP status, or -1 when there
  /// was no answer; reading a finished result makes the poster idle again.
  /// answer gets the start of the answer's body (nul-terminated, at most
  /// ANSWER_MAX characters).
  int take_result(char *answer = nullptr);
  static constexpr size_t ANSWER_MAX = 15;
  /// The ESP-IDF error of the last post that got no answer.
  esp_err_t last_error() const { return this->error_.load(); }
  /// Connections the last post opened: 0 it went over the kept one, 1 a new
  /// one, 2 the kept one had closed and the request went again over a new one.
  uint8_t last_connects() const { return this->last_connects_.load(); }

 protected:
  enum State : uint8_t { IDLE, QUEUED, DONE };
  static void task_(void *arg);
  static esp_err_t on_event_(esp_http_client_event_t *event);
  int perform_();
  int perform_once_();

  std::atomic<uint8_t> state_{IDLE};
  std::atomic<int> status_{0};
  std::atomic<esp_err_t> error_{ESP_OK};
  uint8_t connects_{0};  // counted by on_event_, in the poster's task
  std::atomic<uint8_t> last_connects_{0};
  std::unique_ptr<uint8_t[]> body_;  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  size_t max_body_{0};
  size_t len_{0};
  uint8_t *raw_{nullptr};  // a body to fill, in the poster's task
  size_t head_{0};
  size_t fill_max_{0};
  Fill fill_{nullptr};
  void *fill_ctx_{nullptr};
  std::atomic<size_t> filled_{0};
  std::atomic<size_t> heap_free_{0};
  std::atomic<size_t> heap_block_{0};
  std::atomic<uint32_t> took_ms_{0};
  std::atomic<esp_err_t> first_error_{ESP_OK};
  char answer_[ANSWER_MAX + 1]{};  // filled by on_event_, in the poster's task
  size_t answer_len_{0};
  esp_http_client_handle_t client_{nullptr};
  TaskHandle_t task_handle_{nullptr};
};

/// Compact batches (compact.h) posted to a Home Assistant webhook over HTTPS,
/// for the Freematics integration (raetha/ha-freematics); a 2xx answer
/// acknowledges a batch.
class WebhookTransport final : public Transport {
 public:
  void set_url(const std::string &url) { this->url_ = url; }
  const char *server() const override { return "Home Assistant"; }
  bool setup(size_t batch_max) override;
  void dump_config() override;
  bool ready() override { return this->poster_.idle(); }
  size_t send(const RecordQueue &records, size_t max) override;
  SendResult poll(uint32_t now) override;
  const char *ack_note() const override { return this->ack_note_; }
  uint8_t take_requests() override {
    uint8_t requests = this->requests_;
    this->requests_ = 0;
    return requests;
  }
#ifdef USE_FILE_LOGGER
  /// Upload this log when Home Assistant asks (over Wi-Fi only).
  void set_file_logger(file_logger::FileLogger *log) { this->log_ = log; }
  void background(uint32_t now, bool may_start) override;
  bool uploading(uint32_t now) const override {
    // Paused off Wi-Fi: awake a little longer for Wi-Fi to come back.
    return this->upload_.active || (this->upload_.paused && now - this->upload_.paused_at < LOG_PAUSE_AWAKE);
  }
#endif
  void set_identity(const char *model, const char *firmware, const uint8_t *mac) override {
    this->model_ = model;
    this->firmware_ = firmware;
    this->mac_ = mac;
  }

 protected:
  std::string url_;
  // Sent on batches until one carrying them is acknowledged: once per boot.
  const char *model_{nullptr};
  const char *firmware_{nullptr};
  const uint8_t *mac_{nullptr};
  bool identity_sent_{false};
  bool identity_in_flight_{false};
  void note_connection_(uint32_t now);
  void take_answer_(const char *answer);
  WebhookPoster poster_;
  uint16_t sequence_{0};
  size_t in_flight_{0};
  // How batches reached Home Assistant since boot: over the kept connection, a
  // new one, or a new one after the kept one had closed (the request sent twice).
  uint32_t batches_kept_{0};
  uint32_t batches_new_{0};
  uint32_t batches_resent_{0};
  uint32_t last_answer_ms_{0};  // 0: none yet
  uint8_t requests_{0};         // from the answers, until taken
  bool log_wanted_{false};      // the last answer asked for the log
  char ack_note_[96]{};
  uint8_t buf_[1024];
#ifdef USE_FILE_LOGGER
  // Uploads go in chunks of up to this much of a file, one post at a time;
  // a body too large for something on the way (HTTP 413) halves it. Each
  // post costs a round trip through Home Assistant Cloud, so the bigger the
  // faster: this one and its base64 copy are 19 KB of RAM.
  static constexpr size_t LOG_CHUNK = 8192;
  static constexpr size_t LOG_CHUNK_MIN = 512;
  // A chunk waits until there's this much memory: a new TLS connection takes
  // about 30 KB, a stalled one holds its unsent data too, and the rest of the
  // device needs some (with less, one stall ran the heap out: an abort).
  static constexpr size_t LOG_MEMORY_FREE = 32 * 1024;
  static constexpr size_t LOG_MEMORY_BLOCK = 16 * 1024;
  // After a failed chunk the next try waits 10 s, doubling up to this.
  static constexpr uint32_t LOG_RETRY_MAX = 5 * 60 * 1000;
  // A paused upload keeps the device awake this long; after that it may sleep
  // (Home Assistant keeps the upload's place for the next wake).
  static constexpr uint32_t LOG_PAUSE_AWAKE = 120000;
  size_t chunk_max_{LOG_CHUNK};
  // At most this much of each file, its end (a log that outgrew its size).
  static constexpr uint32_t LOG_UPLOAD_MAX = 2 * 1024 * 1024;
  void begin_file_(uint8_t file);
  static int fill_chunk_(void *ctx, uint8_t *out, size_t max);
  void start_upload_(uint32_t now, bool fresh = false);
  void go_on_at_(uint32_t now, uint8_t file, uint32_t offset);
  void end_upload_(uint32_t now, const char *why, bool pause = false);
  file_logger::FileLogger *log_{nullptr};
  std::unique_ptr<uint8_t[]> chunk_;  // NOLINT(cppcoreguidelines-avoid-c-arrays)
  struct {
    bool active{false};
    bool paused{false};  // stopped off Wi-Fi: goes on from where it was
    bool fresh{false};   // the next chunk begins the upload again, whatever Home Assistant has
    uint32_t paused_at{0};
    bool in_flight{false};
    uint8_t file{1};
    uint32_t offset{0};
    uint32_t size{0};  // of what's sent of the file
    uint32_t base{0};  // where in the file that starts
    uint32_t len{0};   // of the chunk in flight
    uint32_t generation{0};
    uint32_t retry_at{0};
    uint32_t started{0};
    uint32_t bytes{0};
    uint8_t failures{0};  // chunks failed in a row (the retry waits longer)
  } upload_;
#endif
};

}  // namespace esphome::tracker_uplink

#endif  // USE_UPLINK_WEBHOOK
