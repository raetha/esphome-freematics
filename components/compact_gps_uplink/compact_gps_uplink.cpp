#include "compact_gps_uplink.h"

#include <algorithm>
#include <esp_heap_caps.h>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include <esp_app_desc.h>
#include <esp_crt_bundle.h>

#include "compact.h"
#include "esphome/components/tracker_uplink/tracker.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif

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
  config.save_client_session = true;
#endif
  this->client_ = esp_http_client_init(&config);
  if (this->client_ == nullptr)
    return false;
  esp_http_client_set_header(this->client_, "Content-Type", "text/plain");
  return true;
}

bool WebhookPoster::post(const uint8_t *body, size_t len) { return this->post_filled(body, len, 0, nullptr, nullptr); }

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
    if (!this->make_client_(local ? this->local_url_ : this->url_, local ? 5000 : 20000)) {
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
    this->heap_free_.store(heap_caps_get_free_size(MALLOC_CAP_8BIT));
    this->heap_block_.store(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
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

bool CompactGpsTransport::setup(size_t batch_max) {
#ifdef USE_COMPACT_GPS_FIRMWARE
  esp_app_get_elf_sha256(this->image_, sizeof(this->image_));
  this->note_installed_image();
#endif
  // A new start begins at a random batch number, so Home Assistant never
  // mistakes the first batches after a restart for ones it has seen.
  this->sequence_ = static_cast<uint16_t>(random_uint32());
  if (!this->poster_.start(this->url_)) {
    ESP_LOGE(TAG, "Could not start the webhook client");
    return false;
  }
  return true;
}

void CompactGpsTransport::dump_config() {
  // The URL itself stays out of the log: the webhook ID in it is the only key.
  ESP_LOGCONFIG(TAG,
                "  Protocol: compact batches to a Home Assistant webhook over HTTPS\n"
                "  Batches since boot: %" PRIu32 " over the kept connection, %" PRIu32 " over a new one, %" PRIu32
                " sent twice (the kept connection had closed)\n"
                "  TLS session kept through sleep: %s",
                this->batches_kept_, this->batches_new_, this->batches_resent_,
                tls_session_kept() ? LOG_STR_LITERAL("yes") : LOG_STR_LITERAL("no"));
}

static ::trackcodec::CompactKind compact_kind(uint8_t decision) {
  switch (static_cast<::trackcodec::Decision>(decision)) {
    case ::trackcodec::Decision::START:
      return ::trackcodec::COMPACT_START;
    case ::trackcodec::Decision::STOP:
      return ::trackcodec::COMPACT_STOP;
    case ::trackcodec::Decision::HEARTBEAT:
      return ::trackcodec::COMPACT_HEARTBEAT;
    default:
      return ::trackcodec::COMPACT_FIX;
  }
}

void CompactGpsTransport::set_vehicle_text(const char *vin, const char *fault_codes, const char *pending_codes,
                                           const char *permanent_codes, const char *make_codes) {
  this->fault_codes_ = fault_codes;
  this->pending_codes_ = pending_codes;
  this->permanent_codes_ = permanent_codes;
  this->make_codes_ = make_codes;
  if (std::strcmp(vin, this->vin_) == 0)
    return;
  std::strncpy(this->vin_, vin, sizeof(this->vin_) - 1);
  if (std::strcmp(this->vin_, this->vin_sent_) != 0)
    this->identity_sent_ = false;  // a VIN Home Assistant hasn't had: with the identity again
}

size_t CompactGpsTransport::send(const RecordQueue &records, size_t max) {
  ::trackcodec::CompactEncoder enc;
  enc.begin(this->buf_, sizeof(this->buf_), this->sequence_, records.at(0).time);
  if (!this->identity_sent_)
    enc.set_identity(this->model_, this->firmware_, this->mac_, this->vin_);
#ifdef USE_COMPACT_GPS_FIRMWARE
  if (!this->identity_sent_)
    enc.set_image(this->image_);
#endif
#ifdef USE_MODEM_TRAFFIC
  enc.set_cellular_data(modemsup::cellular_data_total());
#endif
  enc.set_fault_codes(this->fault_codes_);
  enc.set_pending_codes(this->pending_codes_);
  enc.set_permanent_codes(this->permanent_codes_);
  enc.set_make_codes(this->make_codes_);
  size_t count = 0;
  while (count < records.size() && count < max && enc.add(records.at(count), compact_kind(records.at(count).kind)))
    count++;
  if (count == 0 || !this->poster_.post(this->buf_, enc.size()))
    return 0;
  this->in_flight_ = count;
  this->identity_in_flight_ = enc.identity_added();
  const size_t sent = ::trackcodec::base64_size(enc.size());
  this->bytes_sent_ += sent;
  ESP_LOGD(TAG, "Posting %u records in %u bytes", (unsigned) count, (unsigned) sent);
  return count;
}

SendResult CompactGpsTransport::poll(uint32_t now) {
  char answer[WebhookPoster::ANSWER_MAX + 1];
  int status = this->poster_.take_result(answer);
  if (status == 0)
    return SendResult::PENDING;
  size_t n = this->in_flight_;
  this->in_flight_ = 0;
  this->sequence_++;
  if (status >= 200 && status < 300) {
    if (this->identity_in_flight_) {
      this->identity_sent_ = true;
      std::memcpy(this->vin_sent_, this->vin_, sizeof(this->vin_sent_));
    }
    this->note_connection_(now);
    this->take_answer_(answer);
    return SendResult::ACKED;
  }
  if (status < 0) {
    ESP_LOGW(TAG,
             "No answer from Home Assistant (%s after %" PRIu32
             " s; free memory %u, largest block %u); %u records kept",
             esp_err_to_name(this->poster_.last_error()), this->poster_.took_ms() / 1000,
             (unsigned) this->poster_.heap_free(), (unsigned) this->poster_.heap_block(), (unsigned) n);
#ifdef USE_MODEM_TRAFFIC
    const modemsup::TrafficTotals &c = this->poster_.last_cellular();
    if (c.bytes_out != 0 || c.bytes_in != 0) {
      ESP_LOGW(TAG,
               "That try's cellular traffic: %" PRIu32 " B out, %" PRIu32 " B in, %" PRIu32 " sent again, %" PRIu32
               " received twice",
               c.bytes_out, c.bytes_in, c.resent, c.received_twice);
    }
#endif
  } else if (status == 404 || status == 405) {
    ESP_LOGW(TAG, "Home Assistant doesn't know this webhook (HTTP %d): check the URL and the integration", status);
  } else {
    ESP_LOGW(TAG, "Home Assistant answered HTTP %d; %u records kept", status, (unsigned) n);
  }
  return SendResult::FAILED;
}

#ifdef USE_COMPACT_GPS_FIRMWARE
static constexpr uint8_t UPDATE_LETTERS =
    ::trackcodec::COMPACT_REQUEST_UPDATE | ::trackcodec::COMPACT_REQUEST_UPDATE_WIFI;

void CompactGpsTransport::take_update_wanted_(uint8_t requests) {
  UpdateWanted wanted = UpdateWanted::NONE;
  if (requests & ::trackcodec::COMPACT_REQUEST_UPDATE) {
    wanted = UpdateWanted::ANY_NETWORK;
  } else if (requests & ::trackcodec::COMPACT_REQUEST_UPDATE_WIFI) {
    wanted = UpdateWanted::WIFI_ONLY;
  }
  if (wanted == this->update_wanted_)
    return;
  if (wanted == UpdateWanted::NONE) {
    ESP_LOGI(TAG, "Home Assistant no longer asks for a firmware update");
    this->offer_.reset();
  } else {
    ESP_LOGI(TAG, "Home Assistant asks for a firmware update, %s",
             wanted == UpdateWanted::WIFI_ONLY ? LOG_STR_LITERAL("over Wi-Fi") : LOG_STR_LITERAL("over any network"));
  }
  this->update_wanted_ = wanted;
}

// The request for the image's link: "?F", base64-encoded like every body.
static constexpr uint8_t OFFER_REQUEST[] = {'?', 'F'};

bool CompactGpsTransport::fetch_offer() {
  if (this->offer_in_flight_ || this->in_flight_ > 0 || this->update_wanted_ == UpdateWanted::NONE)
    return false;
#ifdef USE_FILE_LOGGER
  // The log first: an update restarts the device and would cut it short
  if (this->log_wanted_ || this->upload_.active || this->upload_.in_flight)
    return false;
#endif
  if (!this->poster_.post(OFFER_REQUEST, sizeof(OFFER_REQUEST)))
    return false;
  this->offer_in_flight_ = true;
  return true;
}

void CompactGpsTransport::poll_offer_() {
  char answer[WebhookPoster::ANSWER_MAX + 1];
  int status = this->poster_.take_result(answer);
  if (status == 0)
    return;
  this->offer_in_flight_ = false;
  if (status == 404) {
    // No image to offer any more (removed, or already installed)
    this->take_update_wanted_(0);
  } else if (status < 200 || status >= 300) {
    ESP_LOGW(TAG, "Couldn't get the firmware image's link (%s)",
             status < 0 ? esp_err_to_name(this->poster_.last_error()) : LOG_STR_LITERAL("an HTTP error"));
  } else {
    this->take_offer_(answer);
  }
}

void CompactGpsTransport::take_offer_(const char *answer) {
  // Never logged: the link is the key to an image that holds this device's secrets
  this->take_update_wanted_(::trackcodec::compact_requests(answer) & UPDATE_LETTERS);
  if (this->update_wanted_ == UpdateWanted::NONE)
    return;
  char md5[33];
  uint32_t size = 0;
  const char *url = nullptr;
  size_t url_len = 0;
  if (!::trackcodec::compact_update_offer(answer, md5, &size, &url, &url_len) || url_len > FirmwareOffer::URL_MAX) {
    ESP_LOGW(TAG, "Home Assistant's link to the firmware image can't be read");
    return;
  }
  if (this->offer_ == nullptr)
    this->offer_ = make_unique<FirmwareOffer>();
  std::copy_n(url, url_len, this->offer_->url);
  this->offer_->url[url_len] = '\0';
  std::copy_n(md5, sizeof(md5), this->offer_->md5);
  this->offer_->size = size;
}
#endif

void CompactGpsTransport::take_answer_(const char *answer) {
  // A letter for each request from Home Assistant (compact.h).
  static_assert(::trackcodec::COMPACT_REQUEST_KEEP_AWAKE == REQUEST_KEEP_AWAKE);
  static_assert(::trackcodec::COMPACT_REQUEST_UPLOAD_LOG == REQUEST_UPLOAD_LOG);
  static_assert(::trackcodec::COMPACT_REQUEST_CLEAR_LOG == REQUEST_CLEAR_LOG);
  static_assert(::trackcodec::COMPACT_REQUEST_RESTART == REQUEST_RESTART);
  uint8_t requests = ::trackcodec::compact_requests(answer);
#ifdef USE_COMPACT_GPS_FIRMWARE
  this->take_update_wanted_(requests & UPDATE_LETTERS);
#endif
  // Firmware update letters are another component's: not requests for the loop
  requests &= REQUEST_KEEP_AWAKE | REQUEST_UPLOAD_LOG | REQUEST_CLEAR_LOG | REQUEST_RESTART;
  bool wanted = requests & REQUEST_UPLOAD_LOG;
  if ((requests & ~REQUEST_UPLOAD_LOG) != 0 || wanted != this->log_wanted_)
    ESP_LOGI(TAG, "Home Assistant asks: %s", answer[0] != '\0' ? answer : "nothing more");
  if (requests & REQUEST_CLEAR_LOG) {
    // Before an upload asked in the same answer, which then sends the new log
#ifdef USE_FILE_LOGGER
    if (this->log_ != nullptr) {
      ESP_LOGI(TAG, "Clearing the log on the card");
      this->log_->clear();
    } else
#endif
    {
      ESP_LOGI(TAG, "No log on the card to clear");
    }
    requests &= ~REQUEST_CLEAR_LOG;
  }
  this->requests_ |= requests;
  this->log_wanted_ = wanted;
}

#ifdef USE_FILE_LOGGER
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

// The host a URL names (no path: a webhook's ID is its only key).
static void url_host(const std::string &url, char *out, size_t size) {
  size_t start = url.find("://");
  start = start == std::string::npos ? 0 : start + 3;
  size_t end = url.find_first_of(":/", start);
  size_t len = std::min((end == std::string::npos ? url.size() : end) - start, size - 1);
  std::copy_n(url.data() + start, len, out);
  out[len] = '\0';
}

static bool on_wifi() {
#ifdef USE_WIFI
  return wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected();
#else
  return false;
#endif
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
#endif  // USE_FILE_LOGGER

#ifdef USE_FILE_LOGGER
// The request for Home Assistant's local address: "?H", base64-encoded like every body.
static constexpr uint8_t LOCAL_REQUEST[] = {'?', 'H'};

void CompactGpsTransport::poll_local_(uint32_t now) {
  char answer[WebhookPoster::ANSWER_MAX + 1];
  int status = this->poster_.take_result(answer);
  if (status == 0)
    return;
  bool url = status >= 200 && status < 300 &&
             (std::strncmp(answer, "http://", 7) == 0 || std::strncmp(answer, "https://", 8) == 0) &&
             std::strlen(answer) <= WebhookPoster::LOCAL_URL_MAX;
  if (url) {
    // Never logged, nor its host
    this->poster_.set_local_url(answer);
    this->local_ = Local::LOCAL_YES;
    this->local_stalls_ = 0xFF;
    ESP_LOGI(TAG, "Log upload: straight to Home Assistant's local address on Wi-Fi, Home Assistant Link if it "
                  "doesn't answer");
  } else if (status == 404 || status > 0) {
    this->local_ = Local::LOCAL_NO;  // none, or an integration that doesn't know the request
    char host[64];
    url_host(this->url_, host, sizeof(host));
    ESP_LOGI(TAG, "Log upload: Home Assistant gave no local address; through %s", host);
  } else {
    this->local_ = Local::LOCAL_UNKNOWN;  // no answer: asked again with the next chunk
    this->upload_.retry_at = now + 10000;
  }
}
#endif

#if defined(USE_FILE_LOGGER) || defined(USE_COMPACT_GPS_FIRMWARE)
void CompactGpsTransport::background(uint32_t now, bool may_start) {
#ifdef USE_COMPACT_GPS_FIRMWARE
  if (this->offer_in_flight_) {
    this->poll_offer_();
    return;
  }
#endif
#ifdef USE_FILE_LOGGER
  if (this->local_ == Local::LOCAL_ASKING) {
    this->poll_local_(now);
    return;
  }
  this->upload_background_(now, may_start);
#endif
}
#endif

#ifdef USE_FILE_LOGGER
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
      // from here, the same chunk at once, where the upload was; the local
      // address again next start
      char host[64];
      url_host(this->url_, host, sizeof(host));
      ESP_LOGW(TAG, "Log upload: Home Assistant's local address doesn't answer (%s); through %s until the next start",
               failure_words(this->poster_.last_error()), host);
      this->local_ = Local::LOCAL_NO;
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
               (unsigned) heap_caps_get_free_size(MALLOC_CAP_8BIT),
               (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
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
  size_t free_now = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  size_t block_now = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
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
  if (this->local_ == Local::LOCAL_UNKNOWN) {
    // Once a start, before the first chunk: where Home Assistant is locally
    if (this->poster_.post(LOCAL_REQUEST, sizeof(LOCAL_REQUEST)))
      this->local_ = Local::LOCAL_ASKING;
    return;
  }
  // The poster's task reads the chunk from the card (a few ms to tens of ms),
  // so the main loop doesn't wait for it; an empty file is the header alone.
  size_t header = ::trackcodec::compact_log_header(this->log_head_, up.file, up.offset, up.size, up.fresh);
  size_t len = up.offset < up.size ? std::min<size_t>(this->chunk_max_, up.size - up.offset) : 0;
  bool local = this->local_ == Local::LOCAL_YES;
  if (this->poster_.post_filled(this->log_head_, header, len, &CompactGpsTransport::fill_chunk_, this, local)) {
    up.len = static_cast<uint32_t>(len);
    up.in_flight = true;
    up.local = local;
  }
}
#endif

void CompactGpsTransport::note_connection_(uint32_t now) {
  // Whether Home Assistant (or Home Assistant Link) keeps the connection open
  // between batches decides much of each batch's cost on LTE: a new one costs a
  // TCP and TLS handshake, and one that closed while idle costs the request twice.
  const char *how;
  switch (this->poster_.last_connects()) {
    case 0:
      how = "kept connection";
      this->batches_kept_++;
      break;
    case 1:
      how = "new connection";
      this->batches_new_++;
      break;
    default:
      how = "sent twice: the kept connection had closed";
      this->batches_resent_++;
      break;
  }
  char after[32] = "";
  if (this->last_answer_ms_ != 0)
    snprintf(after, sizeof(after), ", %" PRIu32 " s after the last", (now - this->last_answer_ms_) / 1000);
  char cellular[112] = "";
#ifdef USE_MODEM_TRAFFIC
  const modemsup::TrafficTotals &c = this->poster_.last_cellular();
  if (c.bytes_out != 0 || c.bytes_in != 0) {
    snprintf(cellular, sizeof(cellular),
             "; cellular %" PRIu32 " B out, %" PRIu32 " B in in %" PRIu32 " s, %" PRIu32 " sent again, %" PRIu32
             " received twice",
             c.bytes_out, c.bytes_in, this->poster_.took_ms() / 1000, c.resent, c.received_twice);
  }
#endif
  snprintf(this->ack_note_, sizeof(this->ack_note_), " (%s%s%s)", how, after, cellular);
  this->last_answer_ms_ = now | 1;
}

}  // namespace esphome::compact_gps_uplink
