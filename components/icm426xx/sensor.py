"""The ICM-426xx's temperature sensor (acceleration and rotation are `motion`'s)."""

from esphome.components.motion import (
    temperature_sensor_schema,
    temperature_sensor_to_code,
)
from esphome.types import ConfigType

from . import CONF_ICM426XX_ID, ICM426xx

AUTO_LOAD = ["icm426xx"]

CONFIG_SCHEMA = temperature_sensor_schema(
    CONF_ICM426XX_ID, ICM426xx, accuracy_decimals=1
)


async def to_code(config: ConfigType) -> None:
    await temperature_sensor_to_code(config, CONF_ICM426XX_ID)
