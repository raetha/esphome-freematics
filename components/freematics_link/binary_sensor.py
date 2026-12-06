"""Whether the Freematics co-processor's GNSS has a usable fix, and the car's
check engine light over OBD-II (with freematics_link's obd: block)."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor
from esphome.const import DEVICE_CLASS_PROBLEM

from . import CONF_FREEMATICS_LINK_ID, FreematicsLink, require_obd

DEPENDENCIES = ["freematics_link"]

CONF_FIX = "fix"
CONF_CHECK_ENGINE = "check_engine"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_FREEMATICS_LINK_ID): cv.use_id(FreematicsLink),
        cv.Optional(CONF_FIX): binary_sensor.binary_sensor_schema(),
        cv.Optional(CONF_CHECK_ENGINE): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_PROBLEM, icon="mdi:engine-outline"
        ),
    }
)

FINAL_VALIDATE_SCHEMA = require_obd((CONF_CHECK_ENGINE,))


async def to_code(config):
    parent = await cg.get_variable(config[CONF_FREEMATICS_LINK_ID])
    if conf := config.get(CONF_FIX):
        cg.add(
            parent.set_fix_binary_sensor(await binary_sensor.new_binary_sensor(conf))
        )
    if conf := config.get(CONF_CHECK_ENGINE):
        cg.add(
            parent.set_check_engine_binary_sensor(
                await binary_sensor.new_binary_sensor(conf)
            )
        )
