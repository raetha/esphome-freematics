"""The cellular data counted on the device (count_traffic), as a sensor: a
running total that only goes up, for Home Assistant's statistics and its
Utility Meter helper (a total per day, per month, last month's)."""

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components import sensor
from esphome.const import DEVICE_CLASS_DATA_SIZE, STATE_CLASS_TOTAL_INCREASING
from esphome.types import ConfigType

from . import CONF_COUNT_TRAFFIC, ModemSupervisor

DEPENDENCIES = ["modem_supervisor"]

CONF_MODEM_SUPERVISOR_ID = "modem_supervisor_id"
CONF_DATA_USED = "data_used"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_MODEM_SUPERVISOR_ID): cv.use_id(ModemSupervisor),
        cv.Optional(CONF_DATA_USED): sensor.sensor_schema(
            unit_of_measurement="kB",
            icon="mdi:swap-vertical",
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_DATA_SIZE,
            state_class=STATE_CLASS_TOTAL_INCREASING,
        ),
    }
)


def _final_validate(config: ConfigType) -> ConfigType:
    if CONF_DATA_USED in config and not fv.get_declaring_config(
        config[CONF_MODEM_SUPERVISOR_ID]
    ).get(CONF_COUNT_TRAFFIC, True):
        raise cv.Invalid(
            f"{CONF_DATA_USED} needs modem_supervisor's {CONF_COUNT_TRAFFIC}: true"
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_MODEM_SUPERVISOR_ID])
    if (data_used := config.get(CONF_DATA_USED)) is not None:
        cg.add(parent.set_data_used_sensor(await sensor.new_sensor(data_used)))
