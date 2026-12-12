"""Each crash's change of speed and peak acceleration, published when it's over."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import STATE_CLASS_MEASUREMENT
from esphome.types import ConfigType

from . import CONF_CRASH_DETECTION_ID, CrashDetection

DEPENDENCIES = ["crash_detection"]

CONF_DELTA_V = "delta_v"
CONF_PEAK = "peak"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CRASH_DETECTION_ID): cv.use_id(CrashDetection),
        cv.Optional(CONF_DELTA_V): sensor.sensor_schema(
            unit_of_measurement="km/h",
            accuracy_decimals=0,
            icon="mdi:car-emergency",
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_PEAK): sensor.sensor_schema(
            unit_of_measurement="g",
            accuracy_decimals=1,
            icon="mdi:car-emergency",
            state_class=STATE_CLASS_MEASUREMENT,
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_CRASH_DETECTION_ID])
    if conf := config.get(CONF_DELTA_V):
        cg.add(parent.set_delta_v_sensor(await sensor.new_sensor(conf)))
    if conf := config.get(CONF_PEAK):
        cg.add(parent.set_peak_sensor(await sensor.new_sensor(conf)))
