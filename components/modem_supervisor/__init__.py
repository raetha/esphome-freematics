"""Keeps a cellular module on ESPHome's modem component working: restarts one
that answers but never connects, leaves a SIM's first registration alone, and
sends the module the settings it needs at every start."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import modem
from esphome.const import CONF_ID

DOMAIN = "modem_supervisor"
CODEOWNERS = ["@raetha"]
DEPENDENCIES = ["modem"]

CONF_MODEM_ID = "modem_id"
CONF_RESTART_COMMAND = "restart_command"
CONF_POWER_DOWN_COMMAND = "power_down_command"
CONF_RESTART_ON_BOOT = "restart_on_boot"
CONF_RESTART_AFTER = "restart_after"
CONF_RESTART_AFTER_SYNCS = "restart_after_syncs"
CONF_FIRST_REGISTRATION_WAIT = "first_registration_wait"
CONF_FIRST_ANSWER_COMMANDS = "first_answer_commands"
CONF_SETTINGS = "settings"
CONF_SETTINGS_DELAY = "settings_delay"
CONF_COUNT_TRAFFIC = "count_traffic"

# AT_COMMAND_SIZE - 1 in the modem component
MAX_AT_COMMAND_LENGTH = 127

modem_supervisor_ns = cg.esphome_ns.namespace("modem_supervisor")
ModemSupervisor = modem_supervisor_ns.class_("ModemSupervisor", cg.Component)
SupervisorConfig = cg.global_ns.namespace("modemsup").struct("Config")


def _off_or_time(value):
    if value in (0, "0", "0s", "off", False):
        return cv.TimePeriod(seconds=0)
    return cv.positive_time_period_milliseconds(value)


_at_command = cv.All(cv.string_strict, cv.Length(min=2, max=MAX_AT_COMMAND_LENGTH))

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ModemSupervisor),
        cv.GenerateID(CONF_MODEM_ID): cv.use_id(modem.ModemComponent),
        # 3GPP's "reset the module" (TS 27.007 AT+CFUN, reset before setting)
        cv.Optional(CONF_RESTART_COMMAND, default="AT+CFUN=1,1"): _at_command,
        # Sent by power_down() before deep sleep (SIM7600: AT+CPOF); not used once
        # the modem component has power_off(), which knows each model's own
        cv.Optional(CONF_POWER_DOWN_COMMAND, default="AT+CPOWD=1"): _at_command,
        cv.Optional(CONF_RESTART_ON_BOOT, default=True): cv.boolean,
        cv.Optional(CONF_RESTART_AFTER, default="15min"): _off_or_time,
        cv.Optional(CONF_RESTART_AFTER_SYNCS, default=3): cv.int_range(min=0, max=50),
        cv.Optional(CONF_FIRST_REGISTRATION_WAIT, default="20min"): _off_or_time,
        cv.Optional(CONF_FIRST_ANSWER_COMMANDS, default=[]): cv.ensure_list(
            _at_command
        ),
        cv.Optional(CONF_SETTINGS, default=[]): cv.All(
            cv.ensure_list(_at_command), cv.Length(max=12)
        ),
        cv.Optional(
            CONF_SETTINGS_DELAY, default="8s"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_COUNT_TRAFFIC, default=True): cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    # The modem component builds send_at() only when something uses it
    cg.add_define("USE_MODEM_SEND_AT")
    # ESPHome's own way to switch the module off, once the modem component has it
    # (docs/esphome-requests/10-14-pr.md, 14); until then, power_down_command
    if "modem.power_off" in automation.ACTION_REGISTRY:
        cg.add_define("USE_MODEM_POWER_OFF")
    # For packages that work with or without cellular (global_modem_supervisor)
    cg.add_define("USE_MODEM_SUPERVISOR")
    cg.add(var.set_modem(await cg.get_variable(config[CONF_MODEM_ID])))
    cg.add(
        var.set_config(
            cg.StructInitializer(
                SupervisorConfig,
                ("restart_after_ms", config[CONF_RESTART_AFTER].total_milliseconds),
                ("restart_after_syncs", config[CONF_RESTART_AFTER_SYNCS]),
                (
                    "first_registration_ms",
                    config[CONF_FIRST_REGISTRATION_WAIT].total_milliseconds,
                ),
                ("restart_on_boot", config[CONF_RESTART_ON_BOOT]),
            )
        )
    )
    cg.add(var.set_restart_command(config[CONF_RESTART_COMMAND]))
    cg.add(var.set_power_down_command(config[CONF_POWER_DOWN_COMMAND]))
    for command in config[CONF_FIRST_ANSWER_COMMANDS]:
        cg.add(var.add_first_answer_command(command))
    for command in config[CONF_SETTINGS]:
        cg.add(var.add_setting(command))
    cg.add(var.set_settings_delay(config[CONF_SETTINGS_DELAY].total_milliseconds))
    if config[CONF_COUNT_TRAFFIC]:
        # Each cellular session's bytes and TCP resends, logged when it ends
        cg.add_define("USE_MODEM_TRAFFIC")
        cg.add_build_flag("-Wl,--wrap=ip4_input")
