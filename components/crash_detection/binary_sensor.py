"""On from a rollover until the vehicle is back near upright."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor
from esphome.const import DEVICE_CLASS_SAFETY
from esphome.types import ConfigType

from . import CONF_CRASH_DETECTION_ID, CrashDetection

DEPENDENCIES = ["crash_detection"]

CONF_ROLLOVER = "rollover"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CRASH_DETECTION_ID): cv.use_id(CrashDetection),
        cv.Optional(CONF_ROLLOVER): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_SAFETY, icon="mdi:car-emergency"
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_CRASH_DETECTION_ID])
    if conf := config.get(CONF_ROLLOVER):
        cg.add(
            parent.set_rollover_binary_sensor(
                await binary_sensor.new_binary_sensor(conf)
            )
        )
