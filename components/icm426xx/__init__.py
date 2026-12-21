"""TDK ICM-426xx motion sensors (the ICM-42627 so far), on ESPHome's `motion`.

`motion: - platform: icm426xx` gives acceleration and rotation to `motion`'s
sensors through its axis map and calibration. On top of that, from the
chip's 100 samples a second: a movement binary sensor, every sample to other
components, and before deep sleep, icm426xx.arm_wake leaves it in low-power
wake-on-motion.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import i2c
from esphome.components.motion import MotionComponent
from esphome.const import CONF_ID
from esphome.core import ID
from esphome.types import ConfigType

CODEOWNERS = ["@raetha"]
DOMAIN = "icm426xx"

CONF_ICM426XX_ID = "icm426xx_id"

icm426xx_ns = cg.esphome_ns.namespace("icm426xx")
ICM426xx = icm426xx_ns.class_("ICM426xx", MotionComponent, i2c.I2CDevice)
ArmWakeAction = icm426xx_ns.class_("ArmWakeAction", automation.Action)

CONF_THRESHOLD = "threshold"


def g_value(value: object) -> float:
    """An acceleration: 0.1, "100mg" or "4g"."""
    if isinstance(value, str):
        text = value.strip().lower()
        if text.endswith("mg"):
            return cv.float_(text[:-2]) / 1000
        if text.endswith("g"):
            return cv.float_(text[:-1])
    return cv.float_(value)


@automation.register_action(
    "icm426xx.arm_wake",
    ArmWakeAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(ICM426xx),
            # 0: no wake on motion, the accelerometer off
            cv.Required(CONF_THRESHOLD): cv.templatable(
                cv.All(g_value, cv.Range(min=0.0, max=1.0))
            ),
        }
    ),
    synchronous=True,
)
async def arm_wake_to_code(
    config: ConfigType, action_id: ID, template_arg: cg.TemplateArguments, args: list
) -> cg.MockObj:
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    threshold = await cg.templatable(config[CONF_THRESHOLD], args, float)
    cg.add(var.set_threshold(threshold))
    return var
