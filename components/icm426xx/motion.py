"""`motion: - platform: icm426xx`: the sensor as an ESPHome motion component."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import i2c
from esphome.components.motion import motion_schema, new_motion_component
from esphome.types import ConfigType

from . import ICM426xx, g_value

DEPENDENCIES = ["i2c"]

CONF_MOTION_THRESHOLD = "motion_threshold"
CONF_MOTION_HOLD = "motion_hold"

CONFIG_SCHEMA = (
    motion_schema(ICM426xx, has_accel=True, has_gyro=True)
    .extend(
        {
            # Change between two samples (10 ms apart) that counts as movement
            cv.Optional(CONF_MOTION_THRESHOLD, default="100mg"): cv.All(
                g_value, cv.Range(min=0.01, max=2.0)
            ),
            # The movement binary sensor stays on this long after the last movement
            cv.Optional(CONF_MOTION_HOLD, default="10s"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=cv.TimePeriod(seconds=1)),
            ),
        }
    )
    .extend(i2c.i2c_device_schema(0x68))
)


async def to_code(config: ConfigType) -> None:
    var = await new_motion_component(config)
    await i2c.register_i2c_device(var, config)
    cg.add(var.set_motion_threshold(config[CONF_MOTION_THRESHOLD]))
    cg.add(var.set_motion_hold(config[CONF_MOTION_HOLD]))
