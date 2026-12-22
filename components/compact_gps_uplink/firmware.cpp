#include "compact_gps_uplink.h"

#ifdef USE_COMPACT_GPS_FIRMWARE

#include <cstring>

#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>

#if __has_include("esphome/components/ota/ota_inflate.h")
// Where a pull request for ESPHome moves it (docs/esphome-requests/07-09-pr.md, 08)
#include "esphome/components/ota/ota_inflate.h"
#else
#include "esphome/components/esphome/ota/ota_esphome_inflate.h"
#endif
#include "esphome/components/ota/ota_backend_factory.h"
#include "esphome/components/watchdog/watchdog.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/core/version.h"

namespace esphome::compact_gps_uplink {

ESPHOME_LOG_TAG(TAG, "compact_gps_uplink.firmware");

namespace {

// Home Assistant deflates the image with a 4 KB window (zlib's wbits 12),
// what ESPHome's OTA inflater takes; the window is also the output buffer.
constexpr size_t WINDOW = 4096;
constexpr size_t INPUT = 1024;
constexpr int TIMEOUT_MS = 30000;

// The inflater's state, with what its read callback needs: about 6 KB, held
// only while an update downloads.
struct Download : OtaInflateState {
  esp_http_client_handle_t client{nullptr};
  size_t received{0};
  uint8_t input[INPUT];
  uint8_t window[WINDOW];
};

int read_more(OtaInflateState *state) {
  auto *d = static_cast<Download *>(state);
  App.feed_wdt();
  int n = esp_http_client_read(d->client, reinterpret_cast<char *>(d->input), INPUT);
  if (n <= 0)
    return -1;  // the end, or a failure: the size and MD5 checks tell which
  d->received += n;
  state->source = d->input + 1;
  state->source_limit = d->input + n;
  return d->input[0];
}

// What this installer last installed, and the image it then ran: an offer of
// the same image while that image still runs isn't downloaded again (the
// integration once kept asking, and the same image went in six times).
struct Installed {
  char md5[33];
  char image[9];
};

esp_http_client_handle_t open_download(const char *url, int *status) {
  esp_http_client_config_t config{};
  config.url = url;
  config.timeout_ms = TIMEOUT_MS;
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.buffer_size = 1024;
  config.buffer_size_tx = 512;
  *status = -1;
  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (client == nullptr)
    return nullptr;
  esp_err_t err = esp_http_client_open(client, 0);
  if (err == ESP_OK && esp_http_client_fetch_headers(client) >= 0)
    *status = esp_http_client_get_status_code(client);
  if (*status != 200 && err != ESP_OK) {
    ESP_LOGW(TAG, "Firmware update: no connection (%s)", esp_err_to_name(err));
  }
  return client;
}

ESPPreferenceObject installed_pref() {
  return global_preferences->make_preference<Installed>(fnv1_hash("compact_gps_uplink_installed"));
}

}  // namespace

void CompactGpsTransport::note_installed_image() {
  Installed installed{};
  auto pref = installed_pref();
  // The first start after an install: the image now running is the one it
  // installed (or the one it rolled back to, which isn't offered again either)
  if (pref.load(&installed) && installed.image[0] == '\0') {
    std::strncpy(installed.image, this->image_, sizeof(installed.image));
    pref.save(&installed);
  }
}

bool CompactGpsTransport::install_firmware() {
  const FirmwareOffer *offer = this->offer_.get();
  if (offer == nullptr)
    return false;
  Installed installed{};
  if (installed_pref().load(&installed) && std::strncmp(installed.md5, offer->md5, sizeof(installed.md5)) == 0 &&
      std::strncmp(installed.image, this->image_, sizeof(installed.image)) == 0) {
    ESP_LOGW(TAG, "Firmware update: Home Assistant offers the image already installed and running; not downloading it "
                  "again");
    this->offer_.reset();
    return false;
  }
  if (!this->release())
    return false;
  // A read may wait out the whole timeout
  watchdog::WatchdogManager watchdog(TIMEOUT_MS + 5000);
  auto download = make_unique<Download>();
  uint32_t started = millis();
  int status = -1;
  esp_http_client_handle_t client = nullptr;
  // On the home network from Home Assistant itself (no TLS, no cloud relay),
  // through Home Assistant Link if it doesn't answer. Neither link is logged.
  char local[FirmwareOffer::URL_MAX + WebhookPoster::LOCAL_URL_MAX + 1];
  if (this->use_local_() &&
      ::trackcodec::compact_local_link(this->poster_.local_url(), offer->url, local, sizeof(local)) &&
      WebhookPoster::host_resolves(local)) {
    client = open_download(local, &status);
    if (status == 200) {
      ESP_LOGI(TAG, "Firmware update: downloading from Home Assistant's local address");
    } else {
      ESP_LOGW(TAG,
               "Firmware update: Home Assistant's local address didn't answer (HTTP %d); through Home "
               "Assistant Link",
               status);
      if (client != nullptr)
        esp_http_client_cleanup(client);
      client = nullptr;
    }
  }
  if (client == nullptr)
    client = open_download(offer->url, &status);
  if (client == nullptr) {
    ESP_LOGW(TAG, "Firmware update: no memory for the download");
    this->offer_.reset();
    return false;
  }
  download->client = client;
  const char *failure = nullptr;
  std::unique_ptr<ota::OTABackend> backend;
  if (status != 200) {
    ESP_LOGW(TAG, "Firmware update: the download didn't start (HTTP %d)", status);
    failure = "";
  } else {
    backend = ota::make_ota_backend();
    if (backend->begin(offer->size) != ota::OTA_RESPONSE_OK) {
      failure = "the update partition couldn't be prepared";
      backend.reset();
    }
  }
  size_t written = 0;
  int res = OTA_INFLATE_DATA_ERROR;
  if (failure == nullptr) {
    backend->set_update_md5(offer->md5);
    ota_inflate_init(download.get(), download->window, WINDOW);
    download->source_read_cb = read_more;
    do {
      res = ota_inflate(download.get());
      // After a failed read the decoder may still emit a block's zeros: eof
      if (res < 0 || download->eof)
        break;
      size_t produced = download->dest - download->window;
      if (produced > offer->size - written) {
        res = OTA_INFLATE_DATA_ERROR;
        break;
      }
      if (backend->write(download->window, produced) != ota::OTA_RESPONSE_OK) {
        failure = "writing to flash failed";
        break;
      }
      written += produced;
      App.feed_wdt();
    } while (res != OTA_INFLATE_DONE);
    if (failure == nullptr && (res != OTA_INFLATE_DONE || written != offer->size))
      failure = "the download was cut short or isn't a deflated image";
    if (failure == nullptr && backend->end() != ota::OTA_RESPONSE_OK)
      failure = "its MD5 didn't match";
  }
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
  size_t received = download->received;
  download.reset();
  if (failure != nullptr) {
    if (backend != nullptr)
      backend->abort();
    if (*failure != '\0')
      ESP_LOGW(TAG, "Firmware update failed: %s (%u of %" PRIu32 " bytes from %u downloaded)", failure,
               (unsigned) written, offer->size, (unsigned) received);
    this->offer_.reset();  // the next try asks for the link again
    return false;
  }
  ESP_LOGI(TAG, "Firmware update installed: %" PRIu32 " bytes from %u downloaded in %" PRIu32 " s; restarting",
           offer->size, (unsigned) received, (millis() - started) / 1000);
  // The new image's ID is known once it runs: note_installed_image() adds it
  std::strncpy(installed.md5, offer->md5, sizeof(installed.md5));
  installed.image[0] = '\0';
  installed_pref().save(&installed);
  App.safe_reboot();
  return true;
}

}  // namespace esphome::compact_gps_uplink

#endif  // USE_COMPACT_GPS_FIRMWARE
