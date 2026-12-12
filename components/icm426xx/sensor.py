"""The ICM-426xx's sensors: acceleration, rotation and the chip's temperature."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import (
    CONF_ACCELERATION_X,
    CONF_ACCELERATION_Y,
    CONF_ACCELERATION_Z,
    CONF_GYROSCOPE_X,
    CONF_GYROSCOPE_Y,
    CONF_GYROSCOPE_Z,
    CONF_TEMPERATURE,
    DEVICE_CLASS_TEMPERATURE,
    ICON_ACCELERATION_X,
    ICON_ACCELERATION_Y,
    ICON_ACCELERATION_Z,
    ICON_GYROSCOPE_X,
    ICON_GYROSCOPE_Y,
    ICON_GYROSCOPE_Z,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_DEGREE_PER_SECOND,
    UNIT_METER_PER_SECOND_SQUARED,
)
from esphome.types import ConfigType

from . import CONF_ICM426XX_ID, ICM426xx

DEPENDENCIES = ["icm426xx"]


def _axis(unit: str, icon: str) -> cv.Schema:
    return sensor.sensor_schema(
        unit_of_measurement=unit,
        icon=icon,
        accuracy_decimals=2,
        state_class=STATE_CLASS_MEASUREMENT,
    )


ACCELERATION = (CONF_ACCELERATION_X, CONF_ACCELERATION_Y, CONF_ACCELERATION_Z)
GYROSCOPE = (CONF_GYROSCOPE_X, CONF_GYROSCOPE_Y, CONF_GYROSCOPE_Z)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ICM426XX_ID): cv.use_id(ICM426xx),
        cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
            unit_of_measurement=UNIT_CELSIUS,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_TEMPERATURE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        # Each the latest sample at the polling interval
        **{
            cv.Optional(key): _axis(UNIT_METER_PER_SECOND_SQUARED, icon)
            for key, icon in zip(
                ACCELERATION,
                (ICON_ACCELERATION_X, ICON_ACCELERATION_Y, ICON_ACCELERATION_Z),
                strict=True,
            )
        },
        # Any of these keeps the gyroscope on while the sensor streams
        **{
            cv.Optional(key): _axis(UNIT_DEGREE_PER_SECOND, icon)
            for key, icon in zip(
                GYROSCOPE,
                (ICON_GYROSCOPE_X, ICON_GYROSCOPE_Y, ICON_GYROSCOPE_Z),
                strict=True,
            )
        },
    }
)


async def _sensors(config: ConfigType, keys: tuple[str, ...]) -> list:
    return [
        await sensor.new_sensor(conf) if (conf := config.get(key)) else cg.nullptr
        for key in keys
    ]


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_ICM426XX_ID])
    if conf := config.get(CONF_TEMPERATURE):
        cg.add(parent.set_temperature_sensor(await sensor.new_sensor(conf)))
    if any(key in config for key in ACCELERATION):
        cg.add(parent.set_accel_sensors(*await _sensors(config, ACCELERATION)))
    if any(key in config for key in GYROSCOPE):
        cg.add(parent.set_gyro_sensors(*await _sensors(config, GYROSCOPE)))
