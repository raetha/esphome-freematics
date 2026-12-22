"""Crash and rollover detection from a motion sensor fixed in a vehicle.

A crash is a change of speed of 8 km/h or more within 150 ms along the ground,
the trigger of cars' own event data recorders (US 49 CFR 563, UN Regulation
160); a rollover, the sensor tilting past an angle from upright. Armed during
trips (the trip tracker arms it) or always, never in the first moments after
power-up. Not an emergency call system: see docs/crash-detection.md.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome import automation
from esphome.components import icm426xx
from esphome.components.const import CONF_ACCELEROMETER_RANGE
from esphome.const import CONF_ID
from esphome.types import ConfigType

DOMAIN = "crash_detection"
CODEOWNERS = ["@raetha"]
DEPENDENCIES = ["motion"]

CONF_CRASH_DETECTION_ID = "crash_detection_id"
CONF_IMU_ID = "imu_id"
CONF_DELTA_V_THRESHOLD = "delta_v_threshold"
CONF_ROLLOVER_ANGLE = "rollover_angle"
CONF_STARTUP_DELAY = "startup_delay"
CONF_ALWAYS_ARMED = "always_armed"
CONF_GYROSCOPE = "gyroscope"
CONF_ON_CRASH = "on_crash"
CONF_ON_ROLLOVER = "on_rollover"

crash_detection_ns = cg.esphome_ns.namespace("crash_detection")
CrashDetection = crash_detection_ns.class_("CrashDetection", cg.Component)


def _speed_kmh(value: object) -> float:
    """A change of speed: 8, "8 km/h" or "8km/h"."""
    if isinstance(value, str):
        text = value.strip().lower()
        if text.endswith("km/h"):
            return cv.float_(text[:-4].strip())
    return cv.float_(value)


def _degrees(value: object) -> float:
    """An angle: 60, "60°" or "60deg"."""
    if isinstance(value, str):
        value = value.strip().lower().removesuffix("°").removesuffix("deg").strip()
    return cv.float_(value)


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(CrashDetection),
        cv.GenerateID(CONF_IMU_ID): cv.use_id(icm426xx.ICM426xxComponent),
        # The cars' recorders' trigger: 8 km/h within 150 ms
        cv.Optional(CONF_DELTA_V_THRESHOLD, default=8.0): cv.All(
            _speed_kmh, cv.Range(min=1.0, max=50.0)
        ),
        # Tilt from upright that counts as a rollover (0: none)
        cv.Optional(CONF_ROLLOVER_ANGLE, default=60.0): cv.All(
            _degrees, cv.Range(min=0.0, max=180.0)
        ),
        # Nothing counts this long after power-up (the dongle being plugged in)
        cv.Optional(
            CONF_STARTUP_DELAY, default="15s"
        ): cv.positive_time_period_milliseconds,
        # Armed outside trips too: for bench tests
        cv.Optional(CONF_ALWAYS_ARMED, default=False): cv.boolean,
        # The gyroscope while armed: follows a rollover as it happens (about 0.6 mA)
        cv.Optional(CONF_GYROSCOPE, default=True): cv.boolean,
        cv.Optional(CONF_ON_CRASH): automation.validate_automation({}),
        cv.Optional(CONF_ON_ROLLOVER): automation.validate_automation({}),
    }
).extend(cv.COMPONENT_SCHEMA)


def _final_validate(config: ConfigType) -> ConfigType:
    """A crash goes past the smaller ranges, and would read low."""
    full = fv.full_config.get()
    imu = full.get_config_for_path(full.get_path_for_id(config[CONF_IMU_ID])[:-1])
    if imu[CONF_ACCELEROMETER_RANGE] != "16G":
        raise cv.Invalid(
            "Crash detection needs the motion sensor's widest range: "
            f"set '{CONF_ACCELEROMETER_RANGE}: 16G' on it",
            path=[CONF_IMU_ID],
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    imu = await cg.get_variable(config[CONF_IMU_ID])
    var = cg.new_Pvariable(config[CONF_ID], imu)
    await cg.register_component(var, config)
    cg.add(var.set_delta_v_threshold(config[CONF_DELTA_V_THRESHOLD]))
    cg.add(var.set_rollover_angle(config[CONF_ROLLOVER_ANGLE]))
    cg.add(var.set_startup_delay(config[CONF_STARTUP_DELAY]))
    cg.add(var.set_always_armed(config[CONF_ALWAYS_ARMED]))
    cg.add(var.set_use_gyroscope(config[CONF_GYROSCOPE]))
    cg.add_define("USE_CRASH_DETECTION")
    for conf in config.get(CONF_ON_CRASH, []):
        await automation.build_callback_automation(
            var,
            "add_on_crash_callback",
            [(cg.float_, "delta_v_kmh"), (cg.float_, "peak_g")],
            conf,
        )
    for conf in config.get(CONF_ON_ROLLOVER, []):
        await automation.build_callback_automation(
            var, "add_on_rollover_callback", [(cg.float_, "tilt_deg")], conf
        )
