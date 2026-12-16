"""The Freematics co-processor's version, from its ATI reply, and the car's VIN
and fault codes over OBD-II (with freematics_link's obd: block)."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import text_sensor
from esphome.const import CONF_VERSION, ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_FREEMATICS_LINK_ID, FreematicsLink, require_obd

DEPENDENCIES = ["freematics_link"]

CONF_DEVICE_ID = "device_id"
CONF_VIN = "vin"
CONF_FAULT_CODES = "fault_codes"
CONF_PENDING_FAULT_CODES = "pending_fault_codes"
CONF_PERMANENT_FAULT_CODES = "permanent_fault_codes"
CONF_MAKE_FAULT_CODES = "manufacturer_fault_codes"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_FREEMATICS_LINK_ID): cv.use_id(FreematicsLink),
        cv.Optional(CONF_VERSION): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
        cv.Optional(CONF_DEVICE_ID): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon="mdi:identifier"
        ),
        cv.Optional(CONF_VIN): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon="mdi:car-info"
        ),
        cv.Optional(CONF_FAULT_CODES): text_sensor.text_sensor_schema(
            icon="mdi:engine-outline"
        ),
        cv.Optional(CONF_PENDING_FAULT_CODES): text_sensor.text_sensor_schema(
            icon="mdi:engine-outline"
        ),
        # Service 0A: codes only the car clears, once it has seen the fault gone
        cv.Optional(CONF_PERMANENT_FAULT_CODES): text_sensor.text_sensor_schema(
            icon="mdi:engine-outline"
        ),
        # The make's own request (Volvo: UDS 19 02), once a start, for a car
        # whose VIN says it's that make: every module's codes, emissions or not
        cv.Optional(CONF_MAKE_FAULT_CODES): text_sensor.text_sensor_schema(
            icon="mdi:engine-outline"
        ),
    }
)

FINAL_VALIDATE_SCHEMA = require_obd(
    (
        CONF_VIN,
        CONF_FAULT_CODES,
        CONF_PENDING_FAULT_CODES,
        CONF_PERMANENT_FAULT_CODES,
        CONF_MAKE_FAULT_CODES,
    )
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_FREEMATICS_LINK_ID])
    if conf := config.get(CONF_VERSION):
        cg.add(parent.set_version_text_sensor(await text_sensor.new_text_sensor(conf)))
    for key, setter in (
        (CONF_DEVICE_ID, "set_device_id_text_sensor"),
        (CONF_VIN, "set_vin_text_sensor"),
        (CONF_FAULT_CODES, "set_fault_codes_text_sensor"),
        (CONF_PENDING_FAULT_CODES, "set_pending_fault_codes_text_sensor"),
        (CONF_PERMANENT_FAULT_CODES, "set_permanent_fault_codes_text_sensor"),
        (CONF_MAKE_FAULT_CODES, "set_make_fault_codes_text_sensor"),
    ):
        if conf := config.get(key):
            cg.add(getattr(parent, setter)(await text_sensor.new_text_sensor(conf)))
