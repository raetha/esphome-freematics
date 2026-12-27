"""Write the device's log to a file, normally on an SD card (sd_card), so what
happened away from Wi-Fi can be read later from the card, or by another
component that sends it on (file_size(), read()). The file_logger.clear action
empties it."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import esp32, logger
from esphome.const import CONF_ID, CONF_LEVEL, CONF_PATH

CODEOWNERS = ["@raetha"]
DEPENDENCIES = ["logger"]
DOMAIN = "file_logger"
MULTI_CONF = True

CONF_MAX_SIZE = "max_size"
CONF_BUFFER_SIZE = "buffer_size"
CONF_FLUSH_INTERVAL = "flush_interval"
CONF_ONLY_TAG = "only_tag"
CONF_SKIP_TAG = "skip_tag"


file_logger_ns = cg.esphome_ns.namespace("file_logger")
FileLogger = file_logger_ns.class_("FileLogger", cg.Component)
ClearAction = file_logger_ns.class_("ClearAction", automation.Action)


def _path(value):
    value = cv.string_strict(value)
    if not value.startswith("/") or value.endswith("/") or len(value) > 60:
        raise cv.Invalid("Use a full file path such as /sdcard/esphome.log")
    return value


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(FileLogger),
        cv.Required(CONF_PATH): _path,
        cv.Optional(CONF_LEVEL, default="DEBUG"): logger.is_log_level,
        cv.Optional(CONF_MAX_SIZE, default="512kB"): cv.All(
            cv.validate_bytes, cv.Range(min=4096)
        ),
        cv.Optional(CONF_BUFFER_SIZE, default=4096): cv.int_range(min=1024, max=65536),
        cv.Optional(
            CONF_FLUSH_INTERVAL, default="10s"
        ): cv.positive_time_period_milliseconds,
        # One component's lines (by log tag) in a file of their own, or left out
        cv.Exclusive(CONF_ONLY_TAG, "tag"): cv.string_strict,
        cv.Exclusive(CONF_SKIP_TAG, "tag"): cv.string_strict,
    }
).extend(cv.COMPONENT_SCHEMA)
# The writer is a FreeRTOS task of its own.
CONFIG_SCHEMA = cv.All(CONFIG_SCHEMA, cv.only_on_esp32)


async def to_code(config):
    logger.request_log_listener()
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add_define("USE_FILE_LOGGER")
    # ESPHome builds ESP-IDF without the file system's directory calls unless
    # a component asks: stat(), rename() and remove() then fail, so the files
    # would never rotate or clear, and their sizes would read as 0.
    esp32.require_vfs_dir()
    cg.add(var.set_path(config[CONF_PATH]))
    cg.add(var.set_level(logger.LOG_LEVELS[config[CONF_LEVEL]]))
    cg.add(var.set_max_size(config[CONF_MAX_SIZE]))
    if (tag := config.get(CONF_ONLY_TAG)) is not None:
        cg.add(var.set_only_tag(tag))
    if (tag := config.get(CONF_SKIP_TAG)) is not None:
        cg.add(var.set_skip_tag(tag))
    cg.add(var.set_buffer_size(config[CONF_BUFFER_SIZE]))
    cg.add(var.set_flush_interval(config[CONF_FLUSH_INTERVAL]))


@automation.register_action(
    "file_logger.clear",
    ClearAction,
    cv.maybe_simple_value({cv.GenerateID(): cv.use_id(FileLogger)}, key=CONF_ID),
    synchronous=True,
)
async def clear_to_code(config, action_id, template_arg, args):
    """Empty the log files (both of them)."""
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var
