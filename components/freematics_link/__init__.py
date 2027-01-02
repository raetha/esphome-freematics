"""The Freematics ONE+ co-processor link: internal GNSS and battery voltage, read only.

The co-processor (an STM32) owns the vehicle bus and the internal GNSS receiver.
This component sends it only commands it answers itself (ATI, ATRV, ATGPSON,
ATGPS, and ATGPSOFF and ATLP before sleeping); there is no way to send it
anything else, so nothing reaches the bus. Its obd: block and
freematics_link.obd_read action add standard OBD-II requests (read-only
services 01, 03, 07, 09 and 0A), which do reach the car: see
docs/vehicle-data.md. obd_protocol picks the bus they use (ATSP<n>); "auto"
finds it with one 0100 request on each of the two 500 kbit/s formats, never
ELM327's own search. Its listen: block hears what the car broadcasts, and sends
the car nothing.
"""

import subprocess
from pathlib import Path

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome import automation, pins
from esphome.components import sensor, uart
from esphome.const import (
    CONF_ID,
    CONF_LENGTH,
    CONF_MULTIPLY,
    CONF_OFFSET,
    CONF_RESET_PIN,
    CONF_SPEED,
)
from esphome.core import CORE
from esphome.types import ConfigType

DOMAIN = "freematics_link"
CODEOWNERS = ["@raetha"]
DEPENDENCIES = ["uart"]
MULTI_CONF = False

CONF_FREEMATICS_LINK_ID = "freematics_link_id"
CONF_GNSS_INTERVAL = "gnss_interval"
CONF_BATTERY_INTERVAL = "battery_interval"
CONF_CORRECTED_VOLTAGE = "corrected_voltage"
CONF_GNSS_RESTART = "gnss_restart"
CONF_ON_FIX = "on_fix"
CONF_OBD = "obd"
CONF_VOLTAGE = "voltage"
CONF_MIN_VOLTAGE = "min_voltage"
CONF_ON_VOLTAGE = "on_voltage"
CONF_SETTLE_TIME = "settle_time"
CONF_OBD_PROTOCOL = "obd_protocol"
CONF_LISTEN = "listen"
CONF_ASK = "ask"
CONF_OPENING = "opening"
CONF_OPENING_BELOW = "opening_below"
CONF_OPENING_SPEED = "opening_speed"
CONF_BUS = "bus"
CONF_BYTE = "byte"
CONF_CAR_ON_ID = "car_on_id"
CONF_ENGINE = "engine"
CONF_HYBRID_EV_BATTERY = "hybrid_ev_battery"
CONF_MASK = "mask"
CONF_MAX_STEP = "max_step"
CONF_ODOMETER = "odometer"
CONF_VIN = "vin"
CONF_VIN_ID = "vin_id"

# ELM327 protocol numbers (ATSP<n>) for the OBD-II CAN buses (ISO 15765-4); 0:
# found by asking 0100 on 11-bit, then 29-bit IDs at 500 kbit/s. 250 kbit/s only
# when chosen: asking at the wrong bit rate puts errors on the car's bus.
OBD_PROTOCOLS = {
    "auto": 0,
    "can_11bit_500k": 6,
    "can_29bit_500k": 7,
    "can_29bit_250k": 8,
    "can_11bit_250k": 9,
}

freematics_link_ns = cg.esphome_ns.namespace("freematics_link")
FreematicsLink = freematics_link_ns.class_(
    "FreematicsLink", cg.Component, uart.UARTDevice
)
ObdReadAction = freematics_link_ns.class_(
    "ObdReadAction", automation.Action, cg.Parented.template(FreematicsLink)
)
freematics_ns = cg.global_ns.namespace("freematics")
Fix = freematics_ns.struct("Fix")
ListenSignal = freematics_ns.struct("ListenSignal")
ListenValue = freematics_ns.enum("ListenValue", is_class=True)

# What a car's file can say it broadcasts, in km/h, km and percent; the engine
# is running when its value isn't 0 (only logged so far)
LISTEN_VALUES = {
    CONF_SPEED: ListenValue.LISTEN_VALUE_SPEED,
    CONF_ODOMETER: ListenValue.LISTEN_VALUE_ODOMETER,
    CONF_HYBRID_EV_BATTERY: ListenValue.LISTEN_VALUE_BATTERY,
    CONF_ENGINE: ListenValue.LISTEN_VALUE_ENGINE,
}


def _within_frame(config: ConfigType) -> ConfigType:
    if config[CONF_BYTE] + config[CONF_LENGTH] > 8:
        raise cv.Invalid("byte and length reach past the frame's 8 bytes")
    return config


CAN_ID = cv.int_range(min=1, max=0x1FFFFFFF)

LISTEN_SIGNAL_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_ID): CAN_ID,
            # The first of its bytes (0 to 7), the highest one first
            cv.Required(CONF_BYTE): cv.int_range(min=0, max=7),
            cv.Optional(CONF_LENGTH, default=1): cv.int_range(min=1, max=4),
            cv.Optional(CONF_MASK, default=0xFFFFFFFF): cv.hex_uint32_t,
            cv.Optional(CONF_MULTIPLY, default=1.0): cv.float_,
            cv.Optional(CONF_OFFSET, default=0.0): cv.float_,
            # Two in a row further apart than this aren't believed
            cv.Required(CONF_MAX_STEP): cv.positive_float,
        }
    ),
    _within_frame,
)

LISTEN_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_BUS): cv.one_of(
            *(name for name in OBD_PROTOCOLS if name != "auto"), lower=True
        ),
        # A broadcast that comes only while the car is on
        cv.Required(CONF_CAR_ON_ID): CAN_ID,
        # The VIN: the part first, 1 to 3, then 7, 7 and 3 characters
        cv.Optional(CONF_VIN_ID): CAN_ID,
        **{cv.Optional(key): LISTEN_SIGNAL_SCHEMA for key in LISTEN_VALUES},
    }
)


def _interval_or_off(value):
    if value in (0, "0", "0s", "off", False):
        return cv.TimePeriod(milliseconds=0)
    return cv.All(
        cv.positive_time_period_milliseconds,
        cv.Range(min=cv.TimePeriod(milliseconds=500)),
    )(value)


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(FreematicsLink),
            cv.Optional(CONF_RESET_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_GNSS_INTERVAL, default="2s"): _interval_or_off,
            cv.Optional(CONF_BATTERY_INTERVAL, default="60s"): _interval_or_off,
            # The dongle's own battery reading, which adds battery_offset(): its
            # correction is learned against the co-processor's reading and the
            # car's (with obd:)
            cv.Optional(CONF_CORRECTED_VOLTAGE): cv.use_id(sensor.Sensor),
            # No fix this long: the GNSS is switched off and on again (0s: never)
            cv.Optional(CONF_GNSS_RESTART, default="10min"): _interval_or_off,
            cv.Optional(CONF_ON_FIX): automation.validate_automation({}),
            # The car's OBD bus
            cv.Optional(CONF_OBD_PROTOCOL, default="auto"): cv.enum(
                OBD_PROTOCOLS, lower=True
            ),
            # Standard OBD-II requests: off unless this block is given
            cv.Optional(CONF_OBD): cv.Schema(
                {
                    # The 12 V reading that tells the OBD port's power from USB
                    cv.Required(CONF_VOLTAGE): cv.use_id(sensor.Sensor),
                    # Below: powered over USB, no car to ask
                    cv.Optional(CONF_MIN_VOLTAGE, default=9.0): cv.float_,
                    # At or above: the car is on (its 12 V system charging);
                    # a trip that never reaches it (a tow) isn't asked
                    cv.Optional(CONF_ON_VOLTAGE, default=13.2): cv.float_,
                    # No request until the car has been on this long: its
                    # modules start up first
                    cv.Optional(
                        CONF_SETTLE_TIME, default="180s"
                    ): cv.positive_time_period_milliseconds,
                    # false: no request is ever sent, only what's heard is read
                    cv.Optional(CONF_ASK, default=True): cv.boolean,
                    # Testing: each start's first request is one 0100 on its own
                    cv.Optional(CONF_OPENING, default=False): cv.boolean,
                    # Testing: and not before the car does this many km/h (0: any)
                    cv.Optional(CONF_OPENING_SPEED, default=0): cv.float_range(
                        min=0, max=130
                    ),
                    # Testing: and only while it does less than this (0: any)
                    cv.Optional(CONF_OPENING_BELOW, default=0): cv.float_range(
                        min=0, max=130
                    ),
                }
            ),
            # The car's broadcasts, without a request: a car's file (packages/cars/)
            cv.Optional(CONF_LISTEN): LISTEN_SCHEMA,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    DOMAIN, baud_rate=115200, require_tx=True, require_rx=True
)


def _source() -> str:
    """The commit of this repository the firmware was built from, as
    "<hash> (<commit date>)", or "unknown": ESPHome fetches components and
    packages with git, so their checkout knows it."""
    here = Path(__file__).resolve().parent
    try:
        out = subprocess.run(
            [
                "git",
                "-C",
                str(here),
                "log",
                "-1",
                "--format=%h (%cd)",
                "--date=format:%Y-%m-%d %H:%M",
            ],
            capture_output=True,
            text=True,
            timeout=10,
            check=True,
        ).stdout.strip()
        dirty = subprocess.run(
            ["git", "-C", str(here), "diff", "--quiet", "HEAD", "--", "."],
            capture_output=True,
            timeout=10,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return "unknown"
    return f"{out} with local changes" if dirty.returncode == 1 else out or "unknown"


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    cg.add(var.set_source(_source()))
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)
    if reset := config.get(CONF_RESET_PIN):
        cg.add(var.set_reset_pin(await cg.gpio_pin_expression(reset)))
    cg.add(var.set_gnss_interval(config[CONF_GNSS_INTERVAL].total_milliseconds))
    cg.add(var.set_gnss_restart(config[CONF_GNSS_RESTART].total_milliseconds))
    cg.add(var.set_battery_interval(config[CONF_BATTERY_INTERVAL].total_milliseconds))
    if corrected := config.get(CONF_CORRECTED_VOLTAGE):
        cg.add(var.set_corrected_voltage(await cg.get_variable(corrected)))
    # 0: found by asking (auto); a car's file says which
    listen = config.get(CONF_LISTEN)
    protocol = listen[CONF_BUS] if listen else config[CONF_OBD_PROTOCOL]
    cg.add_define("FREEMATICS_OBD_PROTOCOL", OBD_PROTOCOLS[protocol])
    if obd := config.get(CONF_OBD):
        cg.add_define("USE_FREEMATICS_OBD")
        cg.add_define("FREEMATICS_OBD_ASK", obd[CONF_ASK])
        voltage = await cg.get_variable(obd[CONF_VOLTAGE])
        cg.add(
            var.set_obd_voltage(voltage, obd[CONF_MIN_VOLTAGE], obd[CONF_ON_VOLTAGE])
        )
        cg.add(var.set_obd_settle(obd[CONF_SETTLE_TIME]))
        cg.add(var.set_obd_opening(obd[CONF_OPENING]))
        cg.add(
            var.set_obd_opening_speed(obd[CONF_OPENING_SPEED], obd[CONF_OPENING_BELOW])
        )
    if listen:
        cg.add_define("USE_FREEMATICS_LISTEN")
        if (vin_id := listen.get(CONF_VIN_ID)) is not None:
            cg.add(var.set_vin_id(vin_id))
        cg.add(var.set_car_on_id(listen[CONF_CAR_ON_ID]))
        for key, value in LISTEN_VALUES.items():
            if (signal := listen.get(key)) is None:
                continue
            fields = (
                CONF_ID,
                CONF_MASK,
                CONF_MULTIPLY,
                CONF_OFFSET,
                CONF_MAX_STEP,
                CONF_BYTE,
                CONF_LENGTH,
            )
            cg.add(
                var.set_listen_signal(
                    value,
                    cg.StructInitializer(
                        ListenSignal, *((f, signal[f]) for f in fields)
                    ),
                )
            )
    for conf in config.get(CONF_ON_FIX, []):
        await automation.build_automation(var.get_fix_trigger(), [(Fix, "fix")], conf)


def require_obd(keys: tuple[str, ...]):
    """A final check for the OBD entities: they need the obd: block, which is what
    turns the requests on, or a listen: block that says where the car broadcasts
    them (freematics_link is this hub, not another component's config)."""

    def check(config):
        if not any(key in config for key in keys):
            return config
        link = fv.full_config.get().get(DOMAIN, {})
        listen = link.get(CONF_LISTEN, {})
        heard = {*listen, *((CONF_VIN,) if CONF_VIN_ID in listen else ())}
        missing = [k for k in keys if k in config and k not in heard]
        if CONF_OBD not in link and missing:
            raise cv.Invalid(
                f"{', '.join(missing)} needs an obd: block in freematics_link, which "
                "turns on the requests to the car"
            )
        return config

    return check


@automation.register_action(
    "freematics_link.obd_read",
    ObdReadAction,
    cv.Schema({cv.GenerateID(): cv.use_id(FreematicsLink)}),
    # play() only records the request and returns: nothing waits
    synchronous=True,
)
async def obd_read_to_code(config, action_id, template_arg, args):
    # This hub's own config, which to_code can only reach through CORE
    if CONF_OBD not in CORE.config.get(DOMAIN, {}):
        raise cv.Invalid(
            "freematics_link.obd_read needs an obd: block in freematics_link"
        )
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var
