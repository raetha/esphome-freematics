"""`motion: - platform: icm426xx`: the sensor as an ESPHome motion component."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import i2c
from esphome.components.const import (
    CONF_ACCELEROMETER_ODR,
    CONF_ACCELEROMETER_RANGE,
    CONF_GYROSCOPE_ODR,
    CONF_GYROSCOPE_RANGE,
)
from esphome.components.motion import motion_schema, new_motion_component
from esphome.types import ConfigType

from . import ICM426xxComponent, g_value, icm426xx_ns

DEPENDENCIES = ["i2c"]

CONF_MOTION_THRESHOLD = "motion_threshold"
CONF_MOTION_HOLD = "motion_hold"

#  Enum proxies (must match the C++ enum values exactly)
ICM426xxAccelRange = icm426xx_ns.enum("ICM426xxAccelRange")
ACCEL_RANGE_OPTIONS = ICM426xxAccelRange.options(
    "2G", "4G", "8G", "16G", prefix="ICM426XX_ACCEL_RANGE_"
)

ICM426xxGyroRange = icm426xx_ns.enum("ICM426xxGyroRange")
GYRO_RANGE_OPTIONS = {
    "125DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_125,
    "250DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_250,
    "500DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_500,
    "1000DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_1000,
    "2000DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_2000,
}

# The driver offered upstream takes every rate; here samples are judged at 100 a second
ICM426xxODR = icm426xx_ns.enum("ICM426xxODR")
ODR_OPTIONS = {"100HZ": ICM426xxODR.ICM426XX_ODR_100}

CONFIG_SCHEMA = (
    motion_schema(ICM426xxComponent, has_accel=True, has_gyro=True)
    .extend(
        {
            cv.Optional(CONF_ACCELEROMETER_RANGE, default="4G"): cv.enum(
                ACCEL_RANGE_OPTIONS, upper=True
            ),
            cv.Optional(CONF_ACCELEROMETER_ODR, default="100HZ"): cv.enum(
                ODR_OPTIONS, upper=True
            ),
            cv.Optional(CONF_GYROSCOPE_RANGE, default="2000DPS"): cv.enum(
                GYRO_RANGE_OPTIONS, upper=True
            ),
            cv.Optional(CONF_GYROSCOPE_ODR, default="100HZ"): cv.enum(
                ODR_OPTIONS, upper=True
            ),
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
    cg.add(var.set_accel_range(config[CONF_ACCELEROMETER_RANGE]))
    cg.add(var.set_accel_odr(config[CONF_ACCELEROMETER_ODR]))
    cg.add(var.set_gyro_range(config[CONF_GYROSCOPE_RANGE]))
    cg.add(var.set_gyro_odr(config[CONF_GYROSCOPE_ODR]))
    cg.add(var.set_motion_threshold(config[CONF_MOTION_THRESHOLD]))
    cg.add(var.set_motion_hold(config[CONF_MOTION_HOLD]))
