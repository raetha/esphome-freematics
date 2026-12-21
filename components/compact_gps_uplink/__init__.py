"""Report one car's trips to Home Assistant's Compact GPS Tracker integration:
compact batches to its webhook over HTTPS. Its answers carry the
integration's requests (stay awake, upload or clear the log, restart, install
a firmware update), which this component carries out.

An uplink (tracker_uplink) with a Compact GPS transport.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import esp32, socket
from esphome.components.esphome import ota as esphome_ota
from esphome.components.tracker_uplink import (
    CONF_TRANSPORT_ID,
    UPLINK_SCHEMA,
    Transport,
    new_uplink,
)
from esphome.const import CONF_URL
from esphome.core import CORE
from esphome.types import ConfigType

DOMAIN = "compact_gps_uplink"
CODEOWNERS = ["@raetha"]
DEPENDENCIES = ["network", "trip_tracker"]
AUTO_LOAD = ["tracker_uplink", "socket", "watchdog"]
MULTI_CONF = True

CONF_LOG = "log"
CONF_FIRMWARE_UPDATES = "firmware_updates"

compact_gps_uplink_ns = cg.esphome_ns.namespace("compact_gps_uplink")
CompactGpsTransport = compact_gps_uplink_ns.class_("CompactGpsTransport", Transport)
FileLogger = cg.esphome_ns.namespace("file_logger").class_("FileLogger", cg.Component)


def _url(value: str) -> str:
    value = cv.string_strict(value)
    if not value.startswith("https://"):
        raise cv.Invalid("the webhook URL must start with https://")
    return value


def _validate(config: ConfigType) -> ConfigType:
    if not CORE.is_esp32:
        raise cv.Invalid("compact_gps_uplink needs an ESP32")
    socket.consume_sockets(1, DOMAIN, socket.SocketType.TCP)(config)
    return config


def _final_validate(config: ConfigType) -> ConfigType:
    # The installer uses ESPHome's native OTA inflater, compiled only with it
    if config[CONF_FIRMWARE_UPDATES] and "ota/esphome" not in CORE.loaded_platforms:
        raise cv.Invalid(f"'{CONF_FIRMWARE_UPDATES}' needs 'ota: - platform: esphome'")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


CONFIG_SCHEMA = cv.All(
    UPLINK_SCHEMA.extend(
        {
            cv.GenerateID(CONF_TRANSPORT_ID): cv.declare_id(CompactGpsTransport),
            cv.Required(CONF_URL): _url,
            # Upload this log (file_logger) when the integration asks, over
            # Wi-Fi only
            cv.Optional(CONF_LOG): cv.use_id(FileLogger),
            # Install the firmware image the integration offers
            cv.Optional(CONF_FIRMWARE_UPDATES, default=False): cv.boolean,
        }
    ),
    _validate,
)


async def to_code(config: ConfigType) -> None:
    esp32.request_http_client()
    esp32.require_certificate_bundle()
    # A TLS session ticket lets the next batch skip most of the handshake
    # when the server has closed the connection in between.
    esp32.require_mbedtls_tls_extras(["CONFIG_MBEDTLS_CLIENT_SSL_SESSION_TICKETS"])
    esp32.add_idf_sdkconfig_option("CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS", True)
    # ...and kept in RTC memory through deep sleep (tls_session.cpp), so the
    # first connection after a wake resumes it too
    cg.add_build_flag("-Wl,--wrap=esp_tls_conn_new_sync")
    cg.add_build_flag("-Wl,--wrap=esp_tls_get_client_session")
    # Only ESP-IDF's libraries call the wraps: -u makes the linker take them in
    cg.add_build_flag("-Wl,-u,__wrap_esp_tls_conn_new_sync")
    transport = cg.new_Pvariable(config[CONF_TRANSPORT_ID])
    cg.add(transport.set_url(config[CONF_URL]))
    if CONF_LOG in config:
        cg.add(transport.set_file_logger(await cg.get_variable(config[CONF_LOG])))
    if config[CONF_FIRMWARE_UPDATES]:
        # Sends the running image's ID and installs the image the integration
        # offers: only when asked for, as it costs flash and memory
        cg.add_define("USE_COMPACT_GPS_FIRMWARE")
        # Installs with the native OTA's inflater and the OTA backend
        esphome_ota.enable_deflate()
    uplink = await new_uplink(config, transport)
    await cg.register_component(uplink, config)
