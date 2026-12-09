"""The protocols tracker_uplink can send in: each a schema for its own
settings, a check, and the code that makes its Transport (transport.h).

Adding one: a Transport class in C++ with its codec in a plain header, and an
entry in PROTOCOLS.
"""

from collections.abc import Awaitable, Callable
from dataclasses import dataclass

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import esp32, socket
from esphome.const import CONF_PORT, CONF_URL
from esphome.core import CORE

tracker_uplink_ns = cg.esphome_ns.namespace("tracker_uplink")
Transport = tracker_uplink_ns.class_("Transport")
TeltonikaTransport = tracker_uplink_ns.class_("TeltonikaTransport", Transport)
WebhookTransport = tracker_uplink_ns.class_("WebhookTransport", Transport)

TRANSPORT_ID = "transport_id"
CONF_HOST = "host"
CONF_DEVICE_ID = "device_id"
CONF_ACK_TIMEOUT = "ack_timeout"
CONF_SERVER_NAME = "server_name"
CONF_LOG = "log"
CONF_FIRMWARE_UPDATES = "firmware_updates"
FileLogger = cg.esphome_ns.namespace("file_logger").class_("FileLogger", cg.Component)

trackcodec_ns = cg.global_ns.namespace("trackcodec")
Codec = trackcodec_ns.enum("Codec")


@dataclass(frozen=True)
class Protocol:
    schema: dict
    validate: Callable[[dict], dict]
    to_code: Callable[[dict], Awaitable[cg.MockObj]]


def _device_id(value):
    value = cv.string_strict(value)
    if len(value) > 32 or not value.isprintable() or not value.isascii():
        raise cv.Invalid(
            "device_id must be up to 32 printable ASCII characters (empty: the one "
            "set at run time with set_fallback_device_id())"
        )
    return value


def _url(value):
    value = cv.string_strict(value)
    if not value.startswith("https://"):
        raise cv.Invalid("the webhook URL must start with https://")
    return value


def _udp_schema(transport_class, port: int) -> dict:
    return {
        cv.GenerateID(TRANSPORT_ID): cv.declare_id(transport_class),
        cv.Required(CONF_HOST): cv.string_strict,
        cv.Optional(CONF_PORT, default=port): cv.port,
        # Empty: the device's own, which the config sets at boot (the board
        # package: freematics_link's device_id())
        cv.Optional(CONF_DEVICE_ID, default=""): _device_id,
        # What the logs call the server
        cv.Optional(CONF_SERVER_NAME, default="Tracking server"): cv.All(
            cv.string_strict, cv.Length(min=1, max=32)
        ),
    }


def _udp_validate(config):
    socket.consume_sockets(1, "tracker_uplink", socket.SocketType.UDP)(config)
    return config


async def _udp_transport(config):
    socket.require_ipv4_resolve()  # compiles the async DNS lookup it uses
    cg.add_define("USE_UPLINK_UDP")
    var = cg.new_Pvariable(config[TRANSPORT_ID])
    cg.add(var.set_host(config[CONF_HOST]))
    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_default_device_id(config[CONF_DEVICE_ID]))
    cg.add(var.set_server_name(config[CONF_SERVER_NAME]))
    return var


def _teltonika(codec):
    async def to_code(config):
        var = await _udp_transport(config)
        cg.add(var.set_codec(codec))
        cg.add(var.set_ack_timeout(config[CONF_ACK_TIMEOUT]))
        return var

    return to_code


_TELTONIKA_SCHEMA = {
    **_udp_schema(TeltonikaTransport, 5027),
    cv.Optional(CONF_ACK_TIMEOUT, default="30s"): cv.All(
        cv.positive_time_period_milliseconds,
        cv.Range(min=cv.TimePeriod(seconds=2)),
    ),
}


def _webhook_validate(config):
    if not CORE.is_esp32:
        raise cv.Invalid("the home_assistant protocol needs an ESP32")
    socket.consume_sockets(1, "tracker_uplink", socket.SocketType.TCP)(config)
    return config


async def _webhook(config):
    cg.add_define("USE_UPLINK_WEBHOOK")
    esp32.request_http_client()
    esp32.require_certificate_bundle()
    # A TLS session ticket lets the next batch skip most of the handshake
    # when the server has closed the connection in between.
    esp32.require_mbedtls_tls_extras(["CONFIG_MBEDTLS_CLIENT_SSL_SESSION_TICKETS"])
    esp32.add_idf_sdkconfig_option("CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS", True)
    var = cg.new_Pvariable(config[TRANSPORT_ID])
    cg.add(var.set_url(config[CONF_URL]))
    if CONF_LOG in config:
        cg.add(var.set_file_logger(await cg.get_variable(config[CONF_LOG])))
    if config[CONF_FIRMWARE_UPDATES]:
        # Takes Home Assistant's offers of a firmware image (the answer's
        # second line) and sends the running image's ID: only when asked for,
        # as the longer answer costs memory
        cg.add_define("USE_TRACKER_UPLINK_FIRMWARE")
    return var


PROTOCOLS: dict[str, Protocol] = {
    # Teltonika, automatic: GH3000 (the least data; Traccar reads it), codec 8
    # or 8E for a packet with a record that needs it; acknowledged
    "teltonika": Protocol(
        schema=_TELTONIKA_SCHEMA,
        validate=_udp_validate,
        to_code=_teltonika(Codec.CODEC_AUTO),
    ),
    # Teltonika codec 8 (8E when a record needs it) always: what Teltonika's
    # current trackers send, for platforms that don't read GH3000
    "codec8": Protocol(
        schema=_TELTONIKA_SCHEMA,
        validate=_udp_validate,
        to_code=_teltonika(Codec.CODEC_8),
    ),
    # Home Assistant's Freematics integration: compact batches to a webhook
    "home_assistant": Protocol(
        schema={
            cv.GenerateID(TRANSPORT_ID): cv.declare_id(WebhookTransport),
            cv.Required(CONF_URL): _url,
            # Upload this log (file_logger) when the integration asks, over
            # Wi-Fi only
            cv.Optional(CONF_LOG): cv.use_id(FileLogger),
            cv.Optional(CONF_FIRMWARE_UPDATES, default=False): cv.boolean,
        },
        validate=_webhook_validate,
        to_code=_webhook,
    ),
}
