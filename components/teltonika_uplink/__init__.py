"""Report one car's trips to a tracking server (Traccar, say) in Teltonika's
formats over UDP: GH3000, the least data, or codec 8 (8E) for a record that
needs it, or always; each packet acknowledged by the server.

An uplink (tracker_uplink) with a Teltonika transport.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import socket
from esphome.components.tracker_uplink import (
    CONF_TRANSPORT_ID,
    UPLINK_SCHEMA,
    Transport,
    new_uplink,
)
from esphome.const import CONF_PORT
from esphome.types import ConfigType

DOMAIN = "teltonika_uplink"
CODEOWNERS = ["@raetha"]
DEPENDENCIES = ["network", "trip_tracker"]
AUTO_LOAD = ["tracker_uplink", "socket"]
MULTI_CONF = True

CONF_HOST = "host"
CONF_DEVICE_ID = "device_id"
CONF_ACK_TIMEOUT = "ack_timeout"
CONF_SERVER_NAME = "server_name"
CONF_CODEC = "codec"

teltonika_uplink_ns = cg.esphome_ns.namespace("teltonika_uplink")
TeltonikaTransport = teltonika_uplink_ns.class_("TeltonikaTransport", Transport)
Codec = cg.global_ns.namespace("trackcodec").enum("Codec")

CODECS = {
    # GH3000 (the least data; Traccar reads it), codec 8 or 8E for a packet
    # with a record that needs it
    "auto": Codec.CODEC_AUTO,
    # Codec 8 (8E when a record needs it) always: what Teltonika's current
    # trackers send, for platforms that don't read GH3000
    "codec8": Codec.CODEC_8,
}


def _device_id(value: str) -> str:
    value = cv.string_strict(value)
    if len(value) > 32 or not value.isprintable() or not value.isascii():
        raise cv.Invalid(
            "device_id must be up to 32 printable ASCII characters (empty: the one "
            "set at run time with set_fallback_device_id())"
        )
    return value


def _validate(config: ConfigType) -> ConfigType:
    socket.consume_sockets(1, DOMAIN, socket.SocketType.UDP)(config)
    return config


CONFIG_SCHEMA = cv.All(
    UPLINK_SCHEMA.extend(
        {
            cv.GenerateID(CONF_TRANSPORT_ID): cv.declare_id(TeltonikaTransport),
            cv.Required(CONF_HOST): cv.string_strict,
            cv.Optional(CONF_PORT, default=5027): cv.port,
            cv.Optional(CONF_CODEC, default="auto"): cv.enum(CODECS, lower=True),
            # Empty: the device's own, which the config sets at boot (the board
            # package: freematics_link's device_id())
            cv.Optional(CONF_DEVICE_ID, default=""): _device_id,
            # What the logs call the server
            cv.Optional(CONF_SERVER_NAME, default="Tracking server"): cv.All(
                cv.string_strict, cv.Length(min=1, max=32)
            ),
            cv.Optional(CONF_ACK_TIMEOUT, default="30s"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=cv.TimePeriod(seconds=2)),
            ),
        }
    ),
    _validate,
)


async def to_code(config: ConfigType) -> None:
    socket.require_ipv4_resolve()  # compiles the async DNS lookup it uses
    transport = cg.new_Pvariable(config[CONF_TRANSPORT_ID])
    cg.add(transport.set_host(config[CONF_HOST]))
    cg.add(transport.set_port(config[CONF_PORT]))
    cg.add(transport.set_default_device_id(config[CONF_DEVICE_ID]))
    cg.add(transport.set_server_name(config[CONF_SERVER_NAME]))
    cg.add(transport.set_codec(config[CONF_CODEC]))
    cg.add(transport.set_ack_timeout(config[CONF_ACK_TIMEOUT]))
    uplink = await new_uplink(config, transport)
    await cg.register_component(uplink, config)
