#pragma once

#include <array>

#include "esphome/core/defines.h"
#include "esphome/core/preferences.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include <esp_http_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esphome/components/tracker_uplink/transport.h"

#include "compact.h"

#ifdef USE_FILE_LOGGER
#include "esphome/components/file_logger/file_logger.h"
#endif
#ifdef USE_MODEM_TRAFFIC
#include "esphome/components/modem_supervisor/traffic.h"
#endif

namespace esphome::compact_gps_uplink {

/// Whether a TLS session is kept in RTC memory for the next connection (tls_session.cpp).
bool tls_session_kept();
/// Whether the device is on Wi-Fi now.
bool on_wifi();

using tracker_uplink::SendResult;
using tracker_uplink::Transport;
using namespace tracker_uplink;  // the request bits

#ifdef USE_COMPACT_GPS_FIRMWARE
/// Whether the server asks for a firmware update, and over which networks.
enum class UpdateWanted : uint8_t { NONE, ANY_NETWORK, WIFI_ONLY };

/// A firmware image the server offers: where to download it (deflated), and
/// the MD5 and size of the image once inflated.
struct FirmwareOffer {
  static constexpr size_t URL_MAX = 160;
  char url[URL_MAX + 1];
  char md5[33];
  uint32_t size;
};
#endif

/// Posts a body to an HTTPS URL (a Home Assistant webhook) from a task of its
/// own, so the main loop never waits for DNS, TCP, TLS or the server. One
/// request at a time; the connection is kept open between requests when the
/// server allows, and a TLS session ticket shortens the next handshake when it
/// doesn't. The body goes out as base64 text (see compact.h) written in small
/// pieces as it's encoded: it's never in memory whole, so its size costs no RAM.
class WebhookPoster {
 public:
  /// Start the task. Call once, from setup().
  bool start(const std::string &url);
  /// Whether a post can be made now.
  bool idle() const { return this->state_.load() == IDLE; }
  /// Post body[0..len), which must stay unchanged until the result is taken.
  /// False when a post is under way. local: to the local address (set_local_url()).
  bool post(const uint8_t *body, size_t len, bool local = false);
  /// Gives the rest of a body, in the poster's task (a read from a card, kept
  /// off the main loop): exactly len bytes from position pos, or false.
  using Fill = bool (*)(void *ctx, size_t pos, uint8_t *out, size_t len);
  /// Post head[0..head_len) (unchanged until the result is taken), then
  /// fill_len bytes from fill. The result is FILL_FAILED when fill fails.
  /// local: to the local address (set_local_url()) instead of the URL.
  bool post_filled(const uint8_t *head, size_t head_len, size_t fill_len, Fill fill, void *ctx, bool local = false);
  /// Home Assistant's local address for the webhook, for posts marked local
  /// (everything on the home network). Set while idle. Never logged: a way in
  /// that Home Assistant Cloud doesn't guard. ESP-IDF's own errors name a host
  /// only when it doesn't resolve, so a local post resolves it first itself
  /// and goes no further when it can't.
  static constexpr size_t LOCAL_URL_MAX = 160;
  void set_local_url(const char *url);
  const char *local_url() const { return this->local_url_; }
  /// Whether a URL's host resolves (silently: see set_local_url()).
  static bool host_resolves(const char *url);
  /// How long a post to the local address waits for Home Assistant: on
  /// another network, an address that doesn't answer soon won't.
  static constexpr int LOCAL_TIMEOUT_MS = 3000;
  static constexpr int FILL_FAILED = -2;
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
  // The longest answer: Home Assistant's local address, or (with firmware
  // updates) the firmware image's letters, then "<md5> <size> <url>"
  static constexpr size_t ANSWER_MAX = 16 + 33 + 10 + LOCAL_URL_MAX;
  /// Close the kept connection (its TLS memory) while idle; false while a post runs.
  bool close_idle();
  /// The ESP-IDF error of the last post that got no answer.
  esp_err_t last_error() const { return this->error_.load(); }
  /// Connections the last post opened: 0 it went over the kept one, 1 a new
  /// one, 2 the kept one had closed and the request went again over a new one.
  uint8_t last_connects() const { return this->last_connects_.load(); }
#ifdef USE_MODEM_TRAFFIC
  /// The cellular link's traffic while the last post ran (anything else sent meanwhile too). Read once the
  /// result is taken.
  const modemsup::TrafficTotals &last_cellular() const { return this->cellular_; }
#endif

 protected:
  enum State : uint8_t { IDLE, QUEUED, DONE };
  static void task_(void *arg);
  static esp_err_t on_event_(esp_http_client_event_t *event);
  bool make_client_(const char *url, int timeout_ms);
  int perform_();
  int perform_once_();
  esp_err_t stream_();
  // Raw bytes encoded and written at a time (a multiple of 3, so the pieces'
  // base64 joins up): on the poster task's stack, with their text.
  static constexpr size_t PIECE = 768;
  // stream_()'s own error when fill fails: no use sending it again.
  static constexpr esp_err_t FILL_ERROR = ESP_ERR_INVALID_SIZE;

  std::atomic<uint8_t> state_{IDLE};
  std::atomic<int> status_{0};
  std::atomic<esp_err_t> error_{ESP_OK};
  uint8_t connects_{0};  // counted by on_event_, in the poster's task
  std::atomic<uint8_t> last_connects_{0};
  const uint8_t *head_{nullptr};  // the body: head_len_ bytes here, then fill_len_ from fill_
  size_t head_len_{0};
  size_t fill_len_{0};
  Fill fill_{nullptr};
  void *fill_ctx_{nullptr};
  std::atomic<size_t> heap_free_{0};
  std::atomic<size_t> heap_block_{0};
  std::atomic<uint32_t> took_ms_{0};
  std::atomic<esp_err_t> first_error_{ESP_OK};
  char answer_[ANSWER_MAX + 1]{};  // filled by on_event_, in the poster's task
  size_t answer_len_{0};
  esp_http_client_handle_t client_{nullptr};
  TaskHandle_t task_handle_{nullptr};
  const char *url_{nullptr};  // the transport's, which outlives the poster's task
  char local_url_[LOCAL_URL_MAX + 1]{};
  std::atomic<bool> want_local_{false};
  bool at_local_{false};  // where the client points: the poster's task only
#ifdef USE_MODEM_TRAFFIC
  modemsup::TrafficTotals cellular_{};  // written by the poster's task before the result is published
#endif
};

/// Compact batches (compact.h) posted to a Home Assistant webhook over HTTPS,
/// for the Compact GPS Tracker integration (raetha/ha-compact-gps-tracker); a 202
/// acknowledges a batch (trackcodec::TakenCheck).
class CompactGpsTransport final : public Transport {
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
  void background(uint32_t now, bool may_start) override;
#ifdef USE_FILE_LOGGER
  /// Upload this log when Home Assistant asks (over Wi-Fi only).
  void set_file_logger(file_logger::FileLogger *log) { this->log_ = log; }
  bool uploading(uint32_t now) const override {
    // Paused off Wi-Fi: awake a little longer for Wi-Fi to come back. Resting
    // after failures: not (the device may sleep; it goes on at the next wake).
    return this->upload_.active ||
           (this->upload_.paused && !this->upload_.resting && now - this->upload_.paused_at < LOG_PAUSE_AWAKE);
  }
#endif
  void set_identity(const char *model, const char *firmware, const uint8_t *mac) override;
  bool report_wanted() const override { return this->new_image_ && !this->identity_sent_; }
  void set_vehicle_text(const char *vin, const char *fault_codes, const char *pending_codes,
                        const char *permanent_codes) override;
#ifdef USE_COMPACT_GPS_FIRMWARE
  UpdateWanted update_wanted() const { return this->update_wanted_; }
  bool firmware_wanted() const { return this->update_wanted_ != UpdateWanted::NONE; }
  bool firmware_wifi_only() const { return this->update_wanted_ == UpdateWanted::WIFI_ONLY; }
  /// The integration's firmware key for this device: the request for the
  /// image's link proves it (HMAC-SHA256 of "?F <time>"), so the webhook URL
  /// alone doesn't get the image, which holds this build's secrets.
  void set_firmware_key(const std::array<uint8_t, 16> &key) { this->firmware_key_ = key; }
  bool fetch_offer();
  const FirmwareOffer *firmware_offer() const { return this->offer_.get(); }
  void drop_offer() { this->offer_.reset(); }
  /// Downloads the offered image and installs it with ESPHome's OTA inflater,
  /// then restarts. Blocks the loop until done; false when it failed (the offer
  /// is dropped, so the next try asks again) or the log upload comes first.
  bool install_firmware();
  /// At start: notes the image now running beside the MD5 of the one
  /// install_firmware() last installed, so the same offer isn't taken twice.
  void note_installed_image();
  bool release() {
#ifdef USE_FILE_LOGGER
    if (this->log_wanted_ || this->upload_.active)
      return false;  // the log first
#endif
    return this->poster_.close_idle();
  }
#endif

 protected:
  std::string url_;
  // Sent on batches until one carrying them is acknowledged: once per boot.
  const char *model_{nullptr};
  const char *firmware_{nullptr};
  const uint8_t *mac_{nullptr};
  bool identity_sent_{false};
  // The VIN as last sent with the identity, so a new one (or the first) goes again
  char vin_[18]{};
  char vin_sent_[18]{};
  const char *fault_codes_{""};
  const char *pending_codes_{nullptr};
  const char *permanent_codes_{nullptr};
  bool identity_in_flight_{false};
  // This image hasn't been reported yet (its ID differs from the one last
  // reported, kept in flash): reported at once, on any network
  bool new_image_{false};
  // Home Assistant's local address, used for everything while the device is
  // on a Wi-Fi connection where it answers, Home Assistant Link otherwise.
  // Each Wi-Fi connection is checked once (the "?H" request posted to the
  // local address: Home Assistant itself must answer, since a network can
  // accept a TCP connection to any address), and that holds until the next one; the address is asked for once
  // ("?H") and kept through sleep in RTC memory (local.cpp).
  bool use_local_() const { return this->local_ok_ && on_wifi(); }
  void local_background_(uint32_t now, bool may_start);
  void local_failed_(const char *what);
  void restore_local_();
  enum class LocalStep : uint8_t { LOCAL_IDLE, LOCAL_ASKING, LOCAL_CHECKING };
  LocalStep local_step_{LocalStep::LOCAL_IDLE};
  bool local_ok_{false};       // the local address answered on this Wi-Fi connection
  bool local_checked_{false};  // this Wi-Fi connection has been checked
  bool local_asked_{false};    // the address has been asked for this start
  bool was_on_wifi_{false};
  bool kept_on_wifi_{false};     // the network the kept connection was opened over was Wi-Fi
  bool kept_up_{false};          // a network was up when last looked
  bool close_kept_{false};       // the network changed: close the kept connection when idle
  bool in_flight_local_{false};  // the batch or request in flight went to the local address
#ifdef USE_FILE_LOGGER
  uint8_t local_stalls_{0};  // local chunks failed in a row since one got through
#endif
#ifdef USE_COMPACT_GPS_FIRMWARE
  // Held only from the link's answer until the try that uses it
  std::unique_ptr<FirmwareOffer> offer_;
  UpdateWanted update_wanted_{UpdateWanted::NONE};
  bool offer_in_flight_{false};
  std::array<uint8_t, 16> firmware_key_{};
  uint32_t offer_refused_ms_{0};  // millis() when Home Assistant last refused the request; 0: never
  // "?F <Unix time> <proof>": kept while it's posted (the poster sends from it)
  char offer_request_[96]{};
  // The running image's ID, sent with the identity: the first 8 hex digits of
  // its ELF SHA-256, as many as ESP-IDF keeps by default
  char image_[9]{};
#endif
  void note_connection_(uint32_t now);
  bool taken_(int status, bool local);
  ESPPreferenceObject taken_pref_() const;
  ::trackcodec::TakenCheck taken_check_;
  void take_answer_(const char *answer);
#ifdef USE_COMPACT_GPS_FIRMWARE
  void take_offer_(const char *answer);
  void poll_offer_();
  void take_update_wanted_(uint8_t requests);
#endif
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
  char ack_note_[192]{};
  uint8_t buf_[1024];
#ifdef USE_FILE_LOGGER
  // Uploads go in chunks of up to this much of a file, one post at a time;
  // a body too large for something on the way (HTTP 413), or a write that
  // stalls, halves it. Each post costs a round trip through Home Assistant
  // Cloud, so the bigger the faster; it's streamed from the card, so its size
  // costs no RAM. The largest the integration takes: its 64 KB of base64 hold
  // 48 KB, the header included (Home Assistant Link takes bodies past that,
  // and a 413 halves it should either limit shrink).
  static constexpr size_t LOG_CHUNK = 49152 - ::trackcodec::COMPACT_LOG_HEADER;
  // Above this, any failure halves the chunk first, in case something on the
  // way starts refusing large bodies without saying 413.
  static constexpr size_t LOG_CHUNK_PROVEN = 8192;
  // A local address that has taken chunks: stalls tried again there before the cloud
  static constexpr uint8_t LOCAL_STALLS_MAX = 3;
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
  // This many chunks failed in a row: the upload rests, so a link that keeps
  // stalling doesn't keep the device awake on the car's battery all night. It
  // goes on from its place at the next wake, or after LOG_REST if awake.
  static constexpr uint8_t LOG_FAILURES_REST = 6;
  static constexpr uint32_t LOG_REST = 30 * 60 * 1000;
  // An upload rests after this long too, however it's going, so a slow link
  // can't keep the device awake on the car's battery for hours.
  static constexpr uint32_t LOG_RUN_MAX = 20 * 60 * 1000;
  // This many chunks in a row got through: the chunk size doubles again (up
  // to LOG_CHUNK), so one stall doesn't leave the rest crawling.
  static constexpr uint8_t LOG_GROW_AFTER = 8;
  size_t chunk_max_{LOG_CHUNK};
  // At most this much of each file, its end (a log that outgrew its size).
  static constexpr uint32_t LOG_UPLOAD_MAX = 2 * 1024 * 1024;
  void upload_background_(uint32_t now, bool may_start);
  void begin_file_(uint8_t file);
  static bool fill_chunk_(void *ctx, size_t pos, uint8_t *out, size_t len);
  void start_upload_(uint32_t now, bool fresh = false);
  void go_on_at_(uint32_t now, uint8_t file, uint32_t offset);
  void end_upload_(uint32_t now, const char *why, bool pause = false);
  file_logger::FileLogger *log_{nullptr};
  uint8_t log_head_[::trackcodec::COMPACT_LOG_HEADER]{};  // the chunk in flight's header
  struct {
    bool active{false};
    bool paused{false};   // stopped off Wi-Fi: goes on from where it was
    bool resting{false};  // paused after LOG_FAILURES_REST failures or LOG_RUN_MAX, until rest_until
    bool fresh{false};    // the next chunk begins the upload again, whatever Home Assistant has
    uint32_t paused_at{0};
    uint32_t rest_until{0};
    uint32_t run_started{0};  // when it started or last went on: LOG_RUN_MAX from here
    uint8_t good_run{0};      // chunks in a row that got through at this size
    bool in_flight{false};
    bool local{false};  // the chunk in flight went to the local address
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

}  // namespace esphome::compact_gps_uplink
