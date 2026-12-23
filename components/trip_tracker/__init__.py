"""One car's trips: when one starts and stops, decided once from GNSS fixes and
the motion sensor, for every uplink (tracker_uplink) that reports them."""

import subprocess
from pathlib import Path

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import binary_sensor, sensor, text_sensor, time
from esphome.const import CONF_ID, CONF_MODEL, CONF_TEMPERATURE, CONF_TIME_ID
from esphome.core import CORE
from esphome.helpers import cpp_string_escape

DOMAIN = "trip_tracker"
CODEOWNERS = ["@raetha"]

CONF_TRIP_TRACKER_ID = "trip_tracker_id"
CONF_MOVING_SPEED = "moving_speed"
CONF_STOP_DELAY = "stop_delay"
CONF_START_FIXES = "start_fixes"
CONF_START_DISTANCE = "start_distance"
CONF_START_MOTION = "start_motion"
CONF_MOTION = "motion"
CONF_BATTERY_VOLTAGE = "battery_voltage"
CONF_BATTERY_MIN_VOLTAGE = "battery_min_voltage"
CONF_SIGNAL = "signal"
CONF_CRASH_DETECTION = "crash_detection"
CONF_ON_TRIP_START = "on_trip_start"
CONF_ON_TRIP_STOP = "on_trip_stop"
CONF_ON_FIX = "on_fix"
CONF_FIRMWARE_VERSION = "firmware_version"
# Before the version in the image: "firmware-version:0.1.0+ff6a429"
FIRMWARE_MARKER = "firmware-version:"
CONF_VEHICLE = "vehicle"
CONF_FUEL_LEVEL = "fuel_level"
CONF_EV_BATTERY = "ev_battery"
CONF_ODOMETER = "odometer"
CONF_FAULT_COUNT = "fault_count"
CONF_CHECK_ENGINE = "check_engine"
CONF_OUTSIDE_TEMPERATURE = "outside_temperature"
CONF_VIN = "vin"
CONF_FAULT_CODES = "fault_codes"
CONF_PENDING_FAULT_CODES = "pending_fault_codes"
CONF_PERMANENT_FAULT_CODES = "permanent_fault_codes"

# The vehicle's values (OBD or any other source), sent with each trip's stop:
# the latest of each, as the uplinks' protocols carry them.
VEHICLE_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_FUEL_LEVEL): cv.use_id(sensor.Sensor),  # %
        cv.Optional(CONF_EV_BATTERY): cv.use_id(sensor.Sensor),  # % (hybrid or EV)
        cv.Optional(CONF_ODOMETER): cv.use_id(sensor.Sensor),  # km
        cv.Optional(CONF_FAULT_COUNT): cv.use_id(sensor.Sensor),  # stored fault codes
        cv.Optional(CONF_OUTSIDE_TEMPERATURE): cv.use_id(sensor.Sensor),  # deg C
        cv.Optional(CONF_CHECK_ENGINE): cv.use_id(binary_sensor.BinarySensor),
        cv.Optional(CONF_VIN): cv.use_id(text_sensor.TextSensor),
        # Space-separated; pending and permanent: empty when none
        cv.Optional(CONF_FAULT_CODES): cv.use_id(text_sensor.TextSensor),
        cv.Optional(CONF_PENDING_FAULT_CODES): cv.use_id(text_sensor.TextSensor),
        cv.Optional(CONF_PERMANENT_FAULT_CODES): cv.use_id(text_sensor.TextSensor),
    }
)

trip_tracker_ns = cg.esphome_ns.namespace("trip_tracker")
TripTracker = trip_tracker_ns.class_("TripTracker", cg.Component)
# Named here, not imported: crash_detection is optional
CrashDetection = cg.esphome_ns.namespace("crash_detection").class_("CrashDetection")
Fix = trip_tracker_ns.struct("Fix")
TripConfig = cg.global_ns.namespace("trackcodec").struct("TripConfig")
TripMovingCondition = trip_tracker_ns.class_(
    "TripMovingCondition", automation.Condition
)


def _seconds_or_off(value):
    if value in (0, "0", "0s", "off", False):
        return cv.TimePeriod(seconds=0)
    return cv.positive_time_period_seconds(value)


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(TripTracker),
        cv.Optional(CONF_MOVING_SPEED, default=6.0): cv.float_range(min=1, max=50),
        cv.Optional(CONF_STOP_DELAY, default="300s"): cv.positive_time_period_seconds,
        cv.Optional(CONF_START_FIXES, default=3): cv.int_range(min=1, max=30),
        cv.Optional(CONF_START_DISTANCE, default="50m"): cv.All(
            cv.distance, cv.Range(min=0, max=1000)
        ),
        # A trip starts only this soon after the motion sensor felt the car
        # move; 0s: GPS alone
        cv.Optional(CONF_START_MOTION, default="300s"): _seconds_or_off,
        cv.Optional(CONF_MOTION): cv.use_id(binary_sensor.BinarySensor),
        cv.Optional(CONF_BATTERY_VOLTAGE): cv.use_id(sensor.Sensor),
        # A lower reading isn't the vehicle's battery (USB power): not sent
        cv.Optional(CONF_BATTERY_MIN_VOLTAGE, default=0.0): cv.All(
            cv.voltage, cv.Range(min=0.0, max=60.0)
        ),
        cv.Optional(CONF_TEMPERATURE): cv.use_id(sensor.Sensor),
        cv.Optional(CONF_SIGNAL): cv.use_id(sensor.Sensor),
        # Crashes and rollovers reported at once; armed during trips
        cv.Optional(CONF_CRASH_DETECTION): cv.use_id(CrashDetection),
        cv.Optional(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
        cv.Optional(CONF_VEHICLE): VEHICLE_SCHEMA,
        # Who the device is, for uplinks whose protocol carries it (the
        # webhook's, once per boot). The version defaults to the project's
        # (esphome: project: version) and the commit it was built from.
        cv.Optional(CONF_MODEL): cv.All(cv.string, cv.Length(max=32)),
        cv.Optional(CONF_FIRMWARE_VERSION): cv.All(cv.string, cv.Length(max=32)),
        cv.Optional(CONF_ON_TRIP_START): automation.validate_automation({}),
        cv.Optional(CONF_ON_TRIP_STOP): automation.validate_automation({}),
        cv.Optional(CONF_ON_FIX): automation.validate_automation({}),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(
        var.set_config(
            cg.StructInitializer(
                TripConfig,
                ("moving_speed_kmh", config[CONF_MOVING_SPEED]),
                ("stop_delay_s", config[CONF_STOP_DELAY].total_seconds),
                ("start_fixes", config[CONF_START_FIXES]),
                ("start_distance_m", config[CONF_START_DISTANCE]),
            )
        )
    )
    cg.add(var.set_start_motion(config[CONF_START_MOTION].total_milliseconds))
    if CONF_MOTION in config:
        cg.add(var.set_motion(await cg.get_variable(config[CONF_MOTION])))
    for key, setter in (
        (CONF_BATTERY_VOLTAGE, var.set_battery),
        (CONF_TEMPERATURE, var.set_temperature),
        (CONF_SIGNAL, var.set_signal),
    ):
        if key in config:
            cg.add(setter(await cg.get_variable(config[key])))
    # Only with a battery reading (and so a sensor build) is there one to limit
    if CONF_BATTERY_VOLTAGE in config:
        cg.add(var.set_battery_min_voltage(config[CONF_BATTERY_MIN_VOLTAGE]))
    if CONF_CRASH_DETECTION in config:
        cg.add(
            var.set_crash_detection(await cg.get_variable(config[CONF_CRASH_DETECTION]))
        )
    if CONF_TIME_ID in config:
        cg.add(var.set_time(await cg.get_variable(config[CONF_TIME_ID])))
    vehicle = config.get(CONF_VEHICLE, {})
    for key in (
        CONF_FUEL_LEVEL,
        CONF_EV_BATTERY,
        CONF_ODOMETER,
        CONF_FAULT_COUNT,
        CONF_OUTSIDE_TEMPERATURE,
        CONF_CHECK_ENGINE,
        CONF_VIN,
        CONF_FAULT_CODES,
        CONF_PENDING_FAULT_CODES,
        CONF_PERMANENT_FAULT_CODES,
    ):
        if key in vehicle:
            setter = getattr(var, f"set_{key}")
            cg.add(setter(await cg.get_variable(vehicle[key])))
    if CONF_MODEL in config:
        cg.add(var.set_model(config[CONF_MODEL]))
    firmware = config.get(CONF_FIRMWARE_VERSION, _firmware_version())
    if firmware:
        # Stored after a marker, so a server holding the image file can read
        # the version from it (the Compact GPS Tracker integration does)
        text = cpp_string_escape(FIRMWARE_MARKER + firmware)
        cg.add_global(
            cg.RawStatement(f"static const char TRIP_TRACKER_FIRMWARE[] = {text};")
        )
        cg.add(
            var.set_firmware(
                cg.RawExpression(f"TRIP_TRACKER_FIRMWARE + {len(FIRMWARE_MARKER)}")
            )
        )
    for conf in config.get(CONF_ON_TRIP_START, []):
        await automation.build_automation(var.get_trip_start_trigger(), [], conf)
    for conf in config.get(CONF_ON_TRIP_STOP, []):
        await automation.build_automation(var.get_trip_stop_trigger(), [], conf)
    for conf in config.get(CONF_ON_FIX, []):
        await automation.build_automation(var.get_fix_trigger(), [(Fix, "fix")], conf)


def _firmware_version() -> str:
    """The project's version, with the commit of this component's checkout as
    semver build metadata ("0.1.0+ff6a429"; "-dirty" with local changes);
    "" without a project version."""
    version = CORE.config.get("esphome", {}).get("project", {}).get("version", "")
    if not version:
        return ""
    here = Path(__file__).resolve().parent
    try:
        commit = subprocess.run(
            ["git", "-C", str(here), "log", "-1", "--format=%h"],
            capture_output=True,
            text=True,
            timeout=10,
            check=True,
        ).stdout.strip()
        dirty = subprocess.run(
            ["git", "-C", str(here), "diff", "--quiet", "HEAD", "--", "."],
            capture_output=True,
            timeout=10,
            check=False,
        ).returncode
    except (OSError, subprocess.SubprocessError):
        return version
    if not commit:
        return version
    return f"{version}+{commit}{'-dirty' if dirty else ''}"[:32]


@automation.register_condition(
    "trip_tracker.is_moving",
    TripMovingCondition,
    cv.maybe_simple_value({cv.GenerateID(): cv.use_id(TripTracker)}, key=CONF_ID),
)
async def is_moving_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var
