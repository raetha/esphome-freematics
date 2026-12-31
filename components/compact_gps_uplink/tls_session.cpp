// Keeps the webhook's TLS session through deep sleep, so the first connection
// after a wake resumes it (about 0.6 KB on the wire) instead of a full
// handshake (about 4.7 KB, and on LTE often as much again sent twice).
//
// esp_http_client keeps the session only in the heap, for as long as the
// client lives. Two linker wraps carry it further: each session esp-tls hands
// out is also written, serialized, to RTC memory, which deep sleep keeps; and
// a connection that starts without a session gets the one kept there, if it's
// for the same host. A server that no longer takes it answers with a full
// handshake, whose new session replaces it.

#include "esphome/core/defines.h"
#ifdef USE_ESP32
#include <sdkconfig.h>
#endif
#if defined(USE_ESP32) && defined(CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
#define KEEP_TLS_SESSION

#include <cstdlib>
#include <cstring>
#include <ctime>

#define MBEDTLS_ALLOW_PRIVATE_ACCESS  // the session's master secret and ticket lifetime
#include <esp_attr.h>
#include <esp_tls.h>
#include <mbedtls/ssl.h>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace compact_gps_uplink {

ESPHOME_LOG_TAG(TAG, "compact_gps_uplink");

static constexpr uint32_t KEPT_MAGIC = 0x544C5353;  // "TLSS"
static constexpr size_t KEPT_HOST = 48;
static constexpr size_t KEPT_DATA = 512;  // a TLS 1.2 session with its ticket, no peer certificate

struct KeptSession {
  uint32_t magic;
  uint16_t len;
  uint16_t check;     // crc16 over host and data: a power-on leaves this memory random
  uint32_t master;    // a hash of the session's master secret: a resumed session keeps it
  uint32_t lifetime;  // the server's ticket lifetime hint (s), 0 if it gave none
  int64_t saved_at;   // the clock (s) when kept, 0 if it wasn't set yet
  char host[KEPT_HOST];
  uint8_t data[KEPT_DATA];
};
RTC_NOINIT_ATTR static KeptSession kept;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static uint16_t kept_check() {
  return crc16(reinterpret_cast<const uint8_t *>(&kept.host), sizeof(kept.host) + kept.len);
}

static bool kept_valid() { return kept.magic == KEPT_MAGIC && kept.len <= KEPT_DATA && kept.check == kept_check(); }

bool tls_session_kept() { return kept_valid(); }

static uint32_t master_hash(const mbedtls_ssl_session &session) {
  uint32_t hash = 2166136261UL;  // FNV-1a
  for (unsigned char c : session.master)
    hash = (hash ^ c) * 16777619UL;
  return hash != 0 ? hash : 1;  // 0 means "none offered"
}

static int64_t clock_now() {
  time_t now = ::time(nullptr);
  return now > 1700000000 ? static_cast<int64_t>(now) : 0;  // before the clock is set, unknown
}

// Seconds since the session was kept, or -1 if the clock can't say
static int32_t kept_age() {
  int64_t now = clock_now();
  return now != 0 && kept.saved_at != 0 && now >= kept.saved_at ? static_cast<int32_t>(now - kept.saved_at) : -1;
}

}  // namespace compact_gps_uplink
}  // namespace esphome

using esphome::compact_gps_uplink::kept;
using esphome::compact_gps_uplink::KEPT_DATA;
using esphome::compact_gps_uplink::KEPT_HOST;
using esphome::compact_gps_uplink::KEPT_MAGIC;
using esphome::compact_gps_uplink::TAG;

// The host of the connection being made: esp_tls_get_client_session() gets
// only the TLS context, so the wrap below notes it on the way in.
static char connecting_host[KEPT_HOST];  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
// The kept session was offered to this connection: its hash, to tell whether the server took it
static uint32_t offered_master = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static int32_t offered_age = -1;     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

extern "C" {
int __real_esp_tls_conn_new_sync(const char *hostname, int hostlen, int port, const esp_tls_cfg_t *cfg, esp_tls_t *tls);
esp_tls_client_session_t *__real_esp_tls_get_client_session(esp_tls_t *tls);

int __wrap_esp_tls_conn_new_sync(const char *hostname, int hostlen, int port, const esp_tls_cfg_t *cfg,
                                 esp_tls_t *tls) {
  size_t n = hostlen > 0 && static_cast<size_t>(hostlen) < KEPT_HOST ? static_cast<size_t>(hostlen) : 0;
  std::memcpy(connecting_host, hostname, n);
  connecting_host[n] = '\0';
  offered_master = 0;
  if (cfg == nullptr || cfg->client_session != nullptr || n == 0 || !esphome::compact_gps_uplink::kept_valid() ||
      std::strcmp(kept.host, connecting_host) != 0)
    return __real_esp_tls_conn_new_sync(hostname, hostlen, port, cfg, tls);
  // Past the server's ticket lifetime it would refuse it: not worth the bytes
  int32_t age = esphome::compact_gps_uplink::kept_age();
  if (age >= 0 && kept.lifetime != 0 && static_cast<uint32_t>(age) > kept.lifetime) {
    ESP_LOGI(TAG,
             "TLS session kept through sleep is %" PRId32 " min old, past the server's %" PRIu32
             " min: a full handshake",
             age / 60, kept.lifetime / 60);
    kept.magic = 0;
    return __real_esp_tls_conn_new_sync(hostname, hostlen, port, cfg, tls);
  }
  // The session kept through sleep, loaded only for this connection's set-up
  // (mbedtls_ssl_set_session() copies it)
  auto *session = static_cast<esp_tls_client_session_t *>(calloc(1, sizeof(esp_tls_client_session_t)));
  if (session == nullptr)
    return __real_esp_tls_conn_new_sync(hostname, hostlen, port, cfg, tls);
  int ret;
  if (mbedtls_ssl_session_load(&session->saved_session, kept.data, kept.len) == 0) {
    esp_tls_cfg_t with = *cfg;
    with.client_session = session;
    offered_master = kept.master;
    offered_age = age;
    ret = __real_esp_tls_conn_new_sync(hostname, hostlen, port, &with, tls);
  } else {
    kept.magic = 0;  // not a session this build can read
    ret = __real_esp_tls_conn_new_sync(hostname, hostlen, port, cfg, tls);
  }
  mbedtls_ssl_session_free(&session->saved_session);
  free(session);
  return ret;
}

esp_tls_client_session_t *__wrap_esp_tls_get_client_session(esp_tls_t *tls) {
  esp_tls_client_session_t *session = __real_esp_tls_get_client_session(tls);
  if (session == nullptr || connecting_host[0] == '\0')
    return session;
  size_t len = 0;
  if (mbedtls_ssl_session_save(&session->saved_session, kept.data, KEPT_DATA, &len) != 0) {
    kept.magic = 0;
    ESP_LOGI(TAG, "TLS session too large to keep through sleep");
    return session;
  }
  uint32_t master = esphome::compact_gps_uplink::master_hash(session->saved_session);
  if (offered_master != 0) {
    // Resumed, the server keeps the master secret; a full handshake makes a new one
    // Its age in minutes, -1 when the clock wasn't set when it was kept or now
    int32_t minutes = offered_age >= 0 ? offered_age / 60 : -1;
    if (master == offered_master) {
      ESP_LOGI(TAG, "TLS session kept through sleep: resumed (kept %" PRId32 " min)", minutes);
    } else {
      ESP_LOGI(TAG, "TLS session kept through sleep: not taken, a full handshake (kept %" PRId32 " min)", minutes);
    }
    offered_master = 0;
  }
  if (kept.magic != KEPT_MAGIC || kept.lifetime != session->saved_session.ticket_lifetime) {
    ESP_LOGD(TAG, "TLS session: the server's ticket lifetime is %" PRIu32 " min",
             session->saved_session.ticket_lifetime / 60);
  }
  kept.master = master;
  kept.lifetime = session->saved_session.ticket_lifetime;
  kept.saved_at = esphome::compact_gps_uplink::clock_now();
  std::memset(kept.host, 0, sizeof(kept.host));
  std::strncpy(kept.host, connecting_host, KEPT_HOST - 1);
  kept.len = static_cast<uint16_t>(len);
  kept.check = esphome::compact_gps_uplink::kept_check();
  kept.magic = KEPT_MAGIC;
  return session;
}
}

#else

namespace esphome {
namespace compact_gps_uplink {
bool tls_session_kept() { return false; }
}  // namespace compact_gps_uplink
}  // namespace esphome

#endif
