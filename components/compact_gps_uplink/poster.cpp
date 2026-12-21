// The webhook client: one post at a time, made in a task of its own so the
// loop never waits on the network (WebhookPoster in compact_gps_uplink.h).
#include "compact_gps_uplink.h"

#include <cstring>

#include <esp_crt_bundle.h>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::compact_gps_uplink {

static const char *const TAG = "compact_gps_uplink";

bool WebhookPoster::start(const std::string &url) {
  this->url_ = url.c_str();
  if (!this->make_client_(this->url_, 20000))
    return false;
  return xTaskCreate(WebhookPoster::task_, "webhook", 10240, this, 1, &this->task_handle_) == pdPASS;
}

// A client for one address. ESP-IDF's client keeps the transport (TCP or TLS)
// it picked for its first connection, so a change between http:// and https://
// takes a new client, or TLS is spoken to a plain HTTP port (-0x7200).
bool WebhookPoster::make_client_(const char *url, int timeout_ms) {
  if (this->client_ != nullptr) {
    esp_http_client_cleanup(this->client_);
    this->client_ = nullptr;
  }
  esp_http_client_config_t config{};
  config.url = url;  // copied by esp_http_client_init
  config.method = HTTP_METHOD_POST;
  config.timeout_ms = timeout_ms;
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.user_agent = "freematics";  // short: it's sent with every request
  config.buffer_size = 512;
  config.buffer_size_tx = 512;
  config.disable_auto_redirect = true;
  config.event_handler = WebhookPoster::on_event_;
  config.user_data = this;
  // No TCP keep-alive probes: they would cost data between batches. HTTP/1.1
  // keeps the connection itself open while the server does.
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
  // Only over TLS: on plain HTTP ESP-IDF logs an error at every connection
  config.save_client_session = std::strncmp(url, "https:", 6) == 0;
#endif
  this->client_ = esp_http_client_init(&config);
  if (this->client_ == nullptr)
    return false;
  esp_http_client_set_header(this->client_, "Content-Type", "text/plain");
  return true;
}

bool WebhookPoster::post(const uint8_t *body, size_t len, bool local) {
  return this->post_filled(body, len, 0, nullptr, nullptr, local);
}

void WebhookPoster::set_local_url(const char *url) {
  std::strncpy(this->local_url_, url, LOCAL_URL_MAX);
  this->local_url_[LOCAL_URL_MAX] = '\0';
}

bool WebhookPoster::post_filled(const uint8_t *head, size_t head_len, size_t fill_len, Fill fill, void *ctx,
                                bool local) {
  if (this->state_.load() != IDLE)
    return false;
  this->want_local_.store(local && this->local_url_[0] != '\0');
  this->head_ = head;
  this->head_len_ = head_len;
  this->fill_len_ = fill_len;
  this->fill_ = fill;
  this->fill_ctx_ = ctx;
  this->status_.store(0);
  this->state_.store(QUEUED);
  xTaskNotifyGive(this->task_handle_);
  return true;
}

int WebhookPoster::take_result(char *answer) {
  if (this->state_.load() != DONE)
    return 0;
  int status = this->status_.load();
  if (answer != nullptr)
    memcpy(answer, this->answer_, sizeof(this->answer_));
  this->state_.store(IDLE);
  return status;
}

esp_err_t WebhookPoster::on_event_(esp_http_client_event_t *event) {
  auto *self = static_cast<WebhookPoster *>(event->user_data);
  if (event->event_id == HTTP_EVENT_ON_CONNECTED) {
    self->connects_++;
  } else if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0) {
    // The answer's body: empty, or a few letters (requests). Kept only up to
    // ANSWER_MAX; the rest is read and dropped by the client.
    size_t n = std::min(static_cast<size_t>(event->data_len), ANSWER_MAX - self->answer_len_);
    memcpy(self->answer_ + self->answer_len_, event->data, n);
    self->answer_len_ += n;
    self->answer_[self->answer_len_] = '\0';
  }
  return ESP_OK;
}

int WebhookPoster::perform_() {
  bool local = this->want_local_.load();
  if (local != this->at_local_ || this->client_ == nullptr) {
    // Another host: the kept connection goes. Locally, an address that
    // doesn't answer soon won't (another network than Home Assistant's).
    if (local && !host_resolves(this->local_url_)) {
      this->error_.store(ESP_ERR_HTTP_CONNECT);
      return -1;
    }
    if (!this->make_client_(local ? this->local_url_ : this->url_, local ? LOCAL_TIMEOUT_MS : 20000)) {
      this->error_.store(ESP_ERR_NO_MEM);
      return -1;
    }
    this->at_local_ = local;
  }
  this->connects_ = 0;
  int status = this->perform_once_();
  this->last_connects_.store(this->connects_);
  return status;
}

// One request: the body encoded and written piece by piece, then the answer.
esp_err_t WebhookPoster::stream_() {
  size_t total = this->head_len_ + this->fill_len_;
  esp_err_t err = esp_http_client_open(this->client_, static_cast<int>(::trackcodec::base64_size(total)));
  if (err != ESP_OK)
    return err;
  uint8_t raw[PIECE];
  char text[::trackcodec::base64_size(PIECE)];
  for (size_t pos = 0; pos < total; pos += PIECE) {
    size_t n = std::min(PIECE, total - pos);
    bool ok = ::trackcodec::gather_body(this->head_, this->head_len_, pos, n, raw,
                                        [this](size_t at, uint8_t *out, size_t len) {
                                          return this->fill_ != nullptr && this->fill_(this->fill_ctx_, at, out, len);
                                        });
    if (!ok)
      return FILL_ERROR;
    int len = static_cast<int>(::trackcodec::base64_encode(raw, n, text));
    if (esp_http_client_write(this->client_, text, len) != len)
      return ESP_ERR_HTTP_WRITE_DATA;
  }
  int64_t length = esp_http_client_fetch_headers(this->client_);
  if (length == -ESP_ERR_HTTP_EAGAIN)
    return ESP_ERR_HTTP_EAGAIN;
  if (length < 0)
    return ESP_ERR_HTTP_FETCH_HEADER;
  // The answer's body reaches on_event_ as it's read
  if (esp_http_client_flush_response(this->client_, nullptr) != ESP_OK)
    return ESP_ERR_HTTP_FETCH_HEADER;
  if (!esp_http_client_is_persistent_connection(this->client_))
    esp_http_client_close(this->client_);
  return ESP_OK;
}

int WebhookPoster::perform_once_() {
  this->answer_len_ = 0;
  this->answer_[0] = '\0';
  esp_err_t err = this->stream_();
  this->first_error_.store(err);
  if (err != ESP_OK && err != FILL_ERROR) {
    // A kept connection the server has since closed fails here: once more on a new one.
    esp_http_client_close(this->client_);
    this->answer_len_ = 0;
    this->answer_[0] = '\0';
    err = this->stream_();
  }
  if (err != ESP_OK) {
    this->error_.store(err);
    // A new TLS connection needs tens of KB in one block: with the error, how
    // much there was (memory or the network?).
    this->heap_free_.store(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    this->heap_block_.store(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    // A request cut off partway leaves the connection unusable
    esp_http_client_close(this->client_);
    return err == FILL_ERROR ? FILL_FAILED : -1;
  }
  return esp_http_client_get_status_code(this->client_);
}

bool WebhookPoster::close_idle() {
  if (!this->idle() || this->client_ == nullptr)
    return this->idle();
  esp_http_client_close(this->client_);  // the poster's task is waiting for the next post
  return true;
}

void WebhookPoster::task_(void *arg) {
  auto *self = static_cast<WebhookPoster *>(arg);
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (self->state_.load() != QUEUED)
      continue;
    uint32_t began = millis();  // the poster's own task: not the loop's time
#ifdef USE_MODEM_TRAFFIC
    modemsup::TrafficCounter *traffic = modemsup::cellular_traffic();
    modemsup::TrafficTotals before = traffic->totals();
#endif
    self->status_.store(self->perform_());
    self->took_ms_.store(millis() - began);
#ifdef USE_MODEM_TRAFFIC
    self->cellular_ = traffic->totals().since(before);
#endif
    self->state_.store(DONE);
  }
}

}  // namespace esphome::compact_gps_uplink
