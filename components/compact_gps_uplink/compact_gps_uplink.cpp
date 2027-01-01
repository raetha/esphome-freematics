#include "compact_gps_uplink.h"

#include <algorithm>
#include <esp_heap_caps.h>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include <esp_app_desc.h>
#ifdef USE_COMPACT_GPS_FIRMWARE
#include <ctime>
#include "esphome/components/hmac_sha256/hmac_sha256.h"
#endif

#include "compact.h"
#include "esphome/components/tracker_uplink/tracker.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/components/network/util.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif

namespace esphome::compact_gps_uplink {

static const char *const TAG = "compact_gps_uplink";

namespace {
// The image last reported to Home Assistant (its ELF SHA-256's first 8 bytes in hex)
struct ReportedImage {
  char id[17];
};
ESPPreferenceObject reported_pref() {
  return global_preferences->make_preference<ReportedImage>(fnv1_hash("compact_gps_uplink_reported"));
}
void running_image(ReportedImage *out) {
  std::memset(out, 0, sizeof(*out));
  esp_app_get_elf_sha256(out->id, sizeof(out->id));
}
}  // namespace

void CompactGpsTransport::set_identity(const char *model, const char *firmware, const uint8_t *mac) {
  this->model_ = model;
  this->firmware_ = firmware;
  this->mac_ = mac;
  ReportedImage running;
  ReportedImage reported{};
  running_image(&running);
  this->new_image_ = !reported_pref().load(&reported) || std::strcmp(reported.id, running.id) != 0;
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
  this->restore_local_();
  uint8_t seen = 0;
  if (this->taken_pref_().load(&seen))
    this->taken_check_.restore(seen);
  return true;
}

// The ways a 202 has come (TakenCheck), kept in flash for this webhook: another
// one may be another Home Assistant's, with an older integration.
ESPPreferenceObject CompactGpsTransport::taken_pref_() const {
  return global_preferences->make_preference<uint8_t>(fnv1_hash(this->url_.c_str()) ^ fnv1_hash("compact_gps_taken"));
}

bool CompactGpsTransport::taken_(int status, bool local) {
  uint8_t before = this->taken_check_.seen();
  bool taken = this->taken_check_.taken(status, local);
  uint8_t seen = this->taken_check_.seen();
  if (seen != before)
    this->taken_pref_().save(&seen);  // once per way
  return taken;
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
                                           const char *permanent_codes) {
  this->fault_codes_ = fault_codes;
  this->pending_codes_ = pending_codes;
  this->permanent_codes_ = permanent_codes;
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
  size_t count = 0;
  while (count < records.size() && count < max && enc.add(records.at(count), compact_kind(records.at(count).kind)))
    count++;
  bool local = this->use_local_();
  if (count == 0 || !this->poster_.post(this->buf_, enc.size(), local))
    return 0;
  this->in_flight_ = count;
  this->in_flight_local_ = local;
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
  const bool local = this->in_flight_local_;
  if (local) {
    this->in_flight_local_ = false;
    if (status < 0) {
      // Through Home Assistant Link at once instead
      this->local_failed_(esp_err_to_name(this->poster_.last_error()));
      return SendResult::RETRY;
    }
  }
  if (this->taken_(status, local)) {
    if (this->identity_in_flight_) {
      this->identity_sent_ = true;
      std::memcpy(this->vin_sent_, this->vin_, sizeof(this->vin_sent_));
      if (this->new_image_) {
        // Written once per image
        ReportedImage running;
        running_image(&running);
        reported_pref().save(&running);
        this->new_image_ = false;
      }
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
  } else if (status == 200) {
    ESP_LOGW(TAG,
             "Home Assistant answered, but not the integration (it's still starting, or doesn't know this webhook); "
             "%u records kept",
             (unsigned) n);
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

// Before this the clock isn't set (2025-01-01): the request's time would be refused
static constexpr time_t CLOCK_SET = 1735689600;
// A refused request (the key or the clock wrong) isn't repeated for this long
static constexpr uint32_t OFFER_REFUSED_WAIT_MS = 30 * 60 * 1000;

bool CompactGpsTransport::fetch_offer() {
  if (this->offer_in_flight_ || this->in_flight_ > 0 || this->update_wanted_ == UpdateWanted::NONE)
    return false;
#ifdef USE_FILE_LOGGER
  // The log first: an update restarts the device and would cut it short
  if (this->log_wanted_ || this->upload_.active || this->upload_.in_flight)
    return false;
#endif
  // The request for the image's link, base64-encoded like every body:
  // "?F <Unix time> <proof>", the proof HMAC-SHA256 of "?F <time>" with the
  // firmware key, so the key never travels and each request works once
  if (this->offer_refused_ms_ != 0 && millis() - this->offer_refused_ms_ < OFFER_REFUSED_WAIT_MS)
    return false;
  time_t now = ::time(nullptr);
  if (now < CLOCK_SET)
    return false;
  int len = snprintf(this->offer_request_, sizeof(this->offer_request_), "?F %lld", static_cast<long long>(now));
#ifdef USE_HMAC_SHA256_PSA
  // hmac_sha256 ignores PSA's errors: without PSA (normally started by the
  // first TLS connection) the proof would be wrong, and the refusal blamed on the key
  if (psa_crypto_init() != PSA_SUCCESS) {
    ESP_LOGW(TAG, "Can't ask for the firmware image: no PSA crypto");
    return false;
  }
#endif
  hmac_sha256::HmacSHA256 hmac;
  hmac.init(this->firmware_key_.data(), this->firmware_key_.size());
  hmac.add(this->offer_request_, len);
  hmac.calculate();
  this->offer_request_[len++] = ' ';
  hmac.get_hex(this->offer_request_ + len);  // 64 hex digits and a terminator: fits
  len += 64;
  bool local = this->use_local_();
  if (!this->poster_.post(reinterpret_cast<const uint8_t *>(this->offer_request_), len, local))
    return false;
  this->offer_in_flight_ = true;
  this->in_flight_local_ = local;
  return true;
}

void CompactGpsTransport::poll_offer_() {
  char answer[WebhookPoster::ANSWER_MAX + 1];
  int status = this->poster_.take_result(answer);
  if (status == 0)
    return;
  this->offer_in_flight_ = false;
  if (this->in_flight_local_) {
    this->in_flight_local_ = false;
    if (status < 0) {
      this->local_failed_(esp_err_to_name(this->poster_.last_error()));
      return;  // asked again, through Home Assistant Link
    }
  }
  if (status == 404) {
    // No image to offer any more (removed, or already installed)
    this->take_update_wanted_(0);
  } else if (status == 403) {
    ESP_LOGW(TAG, "Home Assistant refused the request for the firmware image: check that ha_firmware_key is "
                  "the firmware key the integration shows (the device's Configure), and the clock; "
                  "asking again in 30 minutes");
    this->offer_refused_ms_ = millis() | 1;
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

void CompactGpsTransport::background(uint32_t now, bool may_start) {
  // Wi-Fi came or went, or the network dropped (a cellular connection lost
  // and made again): a connection kept over the old one is dead, and the next
  // post would find that out with error lines from ESP-IDF. Closed as soon as
  // the poster is idle, so the next post opens a new one.
  bool wifi = on_wifi();
  bool up = network::is_connected();
  if (wifi != this->kept_on_wifi_ || up != this->kept_up_) {
    this->kept_on_wifi_ = wifi;
    this->kept_up_ = up;
    this->close_kept_ = true;
  }
  if (this->close_kept_ && this->poster_.close_idle())
    this->close_kept_ = false;
#ifdef USE_COMPACT_GPS_FIRMWARE
  if (this->offer_in_flight_) {
    this->poll_offer_();
    return;
  }
#endif
  this->local_background_(now, may_start);
  if (this->local_step_ != LocalStep::LOCAL_IDLE)
    return;
#ifdef USE_FILE_LOGGER
  this->upload_background_(now, may_start);
#endif
}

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
