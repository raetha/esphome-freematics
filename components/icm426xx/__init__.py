"""TDK ICM-426xx motion sensors, on ESPHome's `motion`.

The class, options, defaults and supported chips are those of the `icm426xx`
offered to ESPHome (docs/esphome-requests/07-09-pr.md), so a configuration
that uses nothing else moves to it unchanged. Added here, from the chip's 100
samples a second: a movement binary sensor, every sample to other components
with the gyroscope on request, and before deep sleep, icm426xx.arm_wake
leaves it in low-power wake-on-motion.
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
ICM426xxComponent = icm426xx_ns.class_(
    "ICM426xxComponent", MotionComponent, i2c.I2CDevice
)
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
            cv.GenerateID(): cv.use_id(ICM426xxComponent),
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
