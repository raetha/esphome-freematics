"""The Freematics ONE+ co-processor link: internal GNSS and battery voltage, read only.

The co-processor (an STM32) owns the vehicle bus and the internal GNSS receiver.
This component sends it only commands it answers itself (ATI, ATRV, ATGPSON,
ATGPS, and ATGPSOFF and ATLP before sleeping); there is no way to send it
anything else, so nothing reaches the bus. A config that uses the
freematics_link.obd_listen action also gets the commands that make the
co-processor listen to the OBD port (ATZ, ATE0, ATH1, ATCSM1, ATSP<n>, ATM1,
ATM0): still no request to the car. Its obd: block and freematics_link.obd_read
action add standard OBD-II requests (read-only services 01, 03, 07 and 09),
which do reach the car: see docs/vehicle-data.md. obd_protocol picks the bus
both use (ATSP<n>); "auto" finds it with one 0100 request on each of the two
500 kbit/s formats, never ELM327's own search.
"""

import subprocess
from pathlib import Path

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome import automation, pins
from esphome.components import sensor, uart
from esphome.const import CONF_DURATION, CONF_ID, CONF_RESET_PIN
from esphome.core import CORE

DOMAIN = "freematics_link"
CODEOWNERS = ["@raetha"]
DEPENDENCIES = ["uart"]
MULTI_CONF = False

CONF_FREEMATICS_LINK_ID = "freematics_link_id"
CONF_GNSS_INTERVAL = "gnss_interval"
CONF_BATTERY_INTERVAL = "battery_interval"
CONF_GNSS_RESTART = "gnss_restart"
CONF_ON_FIX = "on_fix"
CONF_OBD = "obd"
CONF_VOLTAGE = "voltage"
CONF_MIN_VOLTAGE = "min_voltage"
CONF_OBD_PROTOCOL = "obd_protocol"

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
ObdListenAction = freematics_link_ns.class_(
    "ObdListenAction", automation.Action, cg.Parented.template(FreematicsLink)
)
Fix = cg.global_ns.namespace("freematics").struct("Fix")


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
            # No fix this long: the GNSS is switched off and on again (0s: never)
            cv.Optional(CONF_GNSS_RESTART, default="10min"): _interval_or_off,
            cv.Optional(CONF_ON_FIX): automation.validate_automation({}),
            # The car's OBD bus, for listening and asking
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
                }
            ),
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
    # 0: found by asking (auto)
    cg.add_define("FREEMATICS_OBD_PROTOCOL", config[CONF_OBD_PROTOCOL])
    if obd := config.get(CONF_OBD):
        cg.add_define("USE_FREEMATICS_OBD")
        voltage = await cg.get_variable(obd[CONF_VOLTAGE])
        cg.add(var.set_obd_voltage(voltage, obd[CONF_MIN_VOLTAGE]))
    for conf in config.get(CONF_ON_FIX, []):
        await automation.build_automation(var.get_fix_trigger(), [(Fix, "fix")], conf)


@automation.register_action(
    "freematics_link.obd_listen",
    ObdListenAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(FreematicsLink),
            cv.Optional(CONF_DURATION, default="60s"): cv.templatable(
                cv.All(
                    cv.positive_time_period_milliseconds,
                    cv.Range(
                        min=cv.TimePeriod(seconds=1), max=cv.TimePeriod(minutes=10)
                    ),
                )
            ),
        }
    ),
    # play() only records the request and returns: nothing waits
    synchronous=True,
)
async def obd_listen_to_code(config, action_id, template_arg, args):
    # Only a config that listens gets the listening commands compiled in
    cg.add_define("USE_FREEMATICS_OBD_LISTEN")
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    duration = await cg.templatable(config[CONF_DURATION], args, cg.uint32)
    cg.add(var.set_duration(duration))
    return var


def require_obd(keys: tuple[str, ...]):
    """A final check for the OBD entities and action: they need the obd: block,
    which is what turns the requests on (freematics_link is this hub, not
    another component's config)."""

    def check(config):
        if not any(key in config for key in keys):
            return config
        link = fv.full_config.get().get(DOMAIN, {})
        if CONF_OBD not in link:
            raise cv.Invalid(
                f"{', '.join(k for k in keys if k in config)} needs an obd: block "
                "in freematics_link, which turns on the requests to the car"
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
