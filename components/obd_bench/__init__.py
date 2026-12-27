"""Bench tests of the co-processor and the car's OBD bus, inside the normal
firmware: it borrows the co-processor from freematics_link while the car is on
and writes to the normal log, so a test is installed over the air and its log
uploaded like any other. For packages/bench-obd.yaml and
packages/car-capture.yaml; not for everyday use.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, freematics_link, sensor
from esphome.const import CONF_ID, CONF_MODE, CONF_VOLTAGE
from esphome.types import ConfigType

DOMAIN = "obd_bench"
CODEOWNERS = ["@raetha"]
DEPENDENCIES = ["freematics_link"]
AUTO_LOAD = ["binary_sensor", "sensor"]

CONF_BROADCAST_INTERVAL = "broadcast_interval"
CONF_BUS = "bus"
CONF_MOTION = "motion"
CONF_ON_VOLTAGE = "on_voltage"
CONF_RUN = "run"
CONF_WHILE_DRIVING = "while_driving"

obd_bench_ns = cg.esphome_ns.namespace("obd_bench")
ObdBench = obd_bench_ns.class_("ObdBench", cg.Component)
Mode = obd_bench_ns.enum("Mode", is_class=True)
MODES = {
    "listen": Mode.MODE_LISTEN,
    "listen_and_ask": Mode.MODE_LISTEN_AND_ASK,
    # What a car nobody has tried broadcasts and answers (packages/car-capture.yaml)
    "capture": Mode.MODE_CAPTURE,
}
BUSES = {"can_29bit_500k": True, "can_11bit_500k": False}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ObdBench),
        cv.GenerateID(freematics_link.CONF_FREEMATICS_LINK_ID): cv.use_id(
            freematics_link.FreematicsLink
        ),
        # The 12 V reading that says the car is on
        cv.Required(CONF_VOLTAGE): cv.use_id(sensor.Sensor),
        cv.Optional(CONF_ON_VOLTAGE, default=13.2): cv.float_,
        # listen_and_ask stops when this feels the car move
        cv.Optional(CONF_MOTION): cv.use_id(binary_sensor.BinarySensor),
        cv.Required(CONF_MODE): cv.enum(MODES, lower=True),
        cv.Optional(CONF_BUS, default="can_29bit_500k"): cv.one_of(*BUSES, lower=True),
        # listen_and_ask: parts 1 to 3 only, but driving or not
        cv.Optional(CONF_WHILE_DRIVING, default=False): cv.boolean,
        # listen_and_ask runs once for each number
        cv.Optional(CONF_RUN, default=1): cv.positive_not_null_int,
        # listen: a broadcast whose data changes is logged at most this often
        cv.Optional(
            CONF_BROADCAST_INTERVAL, default="5s"
        ): cv.positive_time_period_milliseconds,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(
        config[CONF_ID],
        await cg.get_variable(config[freematics_link.CONF_FREEMATICS_LINK_ID]),
        await cg.get_variable(config[CONF_VOLTAGE]),
        config[CONF_ON_VOLTAGE],
        config[CONF_MODE],
    )
    await cg.register_component(var, config)
    cg.add(var.set_bus_29bit(BUSES[config[CONF_BUS]]))
    cg.add(var.set_run(config[CONF_RUN]))
    cg.add(var.set_while_driving(config[CONF_WHILE_DRIVING]))
    cg.add(var.set_broadcast_interval(config[CONF_BROADCAST_INTERVAL]))
    if (motion := config.get(CONF_MOTION)) is not None:
        cg.add(var.set_motion(await cg.get_variable(motion)))
