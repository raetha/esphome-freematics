// Home Assistant's local address: everything goes there while the device is
// on a Wi-Fi connection where it answers, through Home Assistant Link
// otherwise. The address is never logged.

#include "compact_gps_uplink.h"

#include <cstdlib>
#include <cstring>

#include <esp_attr.h>
#include <lwip/netdb.h>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif

namespace esphome::compact_gps_uplink {

ESPHOME_LOG_TAG(TAG, "compact_gps_uplink");

namespace {

// Kept through deep sleep, so a wake needn't ask for it again. Lost with
// power; the check catches the random contents then.
constexpr uint32_t KEPT_MAGIC = 0x4C4F4332;  // "LOC2"
struct KeptLocal {
  uint32_t magic;
  uint16_t check;
  char url[WebhookPoster::LOCAL_URL_MAX + 1];
};
RTC_NOINIT_ATTR KeptLocal kept;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

uint16_t kept_check() { return crc16(reinterpret_cast<const uint8_t *>(kept.url), sizeof(kept.url)); }

// The request for Home Assistant's local address: "?H", base64-encoded like every body.
constexpr uint8_t LOCAL_REQUEST[] = {'?', 'H'};

// A URL's host and port (the scheme's default when none is given)
bool url_host_port(const char *url, char *host, size_t size, int *port) {
  const char *start = std::strstr(url, "://");
  if (start == nullptr)
    return false;
  *port = std::strncmp(url, "https", 5) == 0 ? 443 : 80;
  start += 3;
  size_t len = std::strcspn(start, ":/");
  if (len == 0 || len >= size)
    return false;
  std::memcpy(host, start, len);
  host[len] = '\0';
  if (start[len] == ':')
    *port = std::atoi(start + len + 1);
  return *port > 0 && *port < 65536;
}

}  // namespace

bool on_wifi() {
#ifdef USE_WIFI
  return wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected();
#else
  return false;
#endif
}

bool WebhookPoster::host_resolves(const char *url) {
  char host[LOCAL_URL_MAX + 1];
  int port;
  if (!url_host_port(url, host, sizeof(host), &port))
    return false;
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo *res = nullptr;
  int err = lwip_getaddrinfo(host, nullptr, &hints, &res);
  if (res != nullptr)
    lwip_freeaddrinfo(res);
  return err == 0;
}

void CompactGpsTransport::restore_local_() {
  if (kept.magic != KEPT_MAGIC || kept.check != kept_check() || kept.url[sizeof(kept.url) - 1] != '\0') {
    kept.magic = 0;
    return;
  }
  this->poster_.set_local_url(kept.url);
}

void CompactGpsTransport::local_background_(uint32_t now, bool may_start) {
  if (this->local_step_ != LocalStep::LOCAL_IDLE) {
    char answer[WebhookPoster::ANSWER_MAX + 1];
    int status = this->poster_.take_result(answer);
    if (status == 0)
      return;
    if (this->local_step_ == LocalStep::LOCAL_CHECKING) {
      this->local_step_ = LocalStep::LOCAL_IDLE;
      this->local_ok_ = status >= 200 && status < 300 && on_wifi();
      if (this->local_ok_) {
        ESP_LOGI(TAG, "Home Assistant's local address answers on this Wi-Fi connection: everything goes there");
      } else {
        ESP_LOGI(TAG, "Home Assistant's local address doesn't answer on this Wi-Fi connection: through Home "
                      "Assistant Link");
      }
      return;
    }
    this->local_step_ = LocalStep::LOCAL_IDLE;
    bool url = status >= 200 && status < 300 &&
               (std::strncmp(answer, "http://", 7) == 0 || std::strncmp(answer, "https://", 8) == 0) &&
               std::strlen(answer) <= WebhookPoster::LOCAL_URL_MAX;
    if (url) {
      this->poster_.set_local_url(answer);
      std::memset(kept.url, 0, sizeof(kept.url));
      std::strncpy(kept.url, answer, WebhookPoster::LOCAL_URL_MAX);
      kept.check = kept_check();
      kept.magic = KEPT_MAGIC;
      this->local_checked_ = false;  // checked next
    } else if (status > 0) {
      // None, or an integration that doesn't know the request
      ESP_LOGI(TAG, "Home Assistant gave no local address: through Home Assistant Link");
    }
    return;
  }
  bool wifi = on_wifi();
  if (wifi != this->was_on_wifi_) {
    // A new Wi-Fi connection (or none): decided again
    this->was_on_wifi_ = wifi;
    this->local_ok_ = false;
    this->local_checked_ = false;
  }
  // Decided before anything else goes, a batch that's due included (the
  // check takes a moment at home, at most LOCAL_TIMEOUT_MS elsewhere)
  if (!wifi || this->local_checked_ || !this->poster_.idle() || this->in_flight_ > 0)
    return;
  if (this->poster_.local_url()[0] == '\0') {
    // Asked for once a start, between batches; a wake keeps it in RTC memory
    if (this->local_asked_ || !may_start)
      return;
    if (this->poster_.post(LOCAL_REQUEST, sizeof(LOCAL_REQUEST))) {
      this->local_asked_ = true;
      this->local_step_ = LocalStep::LOCAL_ASKING;
    }
    return;
  }
  // Home Assistant's answer to "?H" says it's there (a network can accept a
  // TCP connection to any address: a phone's hotspot did)
  if (this->poster_.post(LOCAL_REQUEST, sizeof(LOCAL_REQUEST), true)) {
    this->local_checked_ = true;
    this->local_step_ = LocalStep::LOCAL_CHECKING;
  }
}

void CompactGpsTransport::local_failed_(const char *what) {
  // It answered the check but not this: Home Assistant Link until the next Wi-Fi connection
  this->local_ok_ = false;
  ESP_LOGW(TAG,
           "Home Assistant's local address stopped answering (%s): through Home Assistant Link until Wi-Fi "
           "connects again",
           what);
}

}  // namespace esphome::compact_gps_uplink
