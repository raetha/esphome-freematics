"""The core of an uplink that reports one car's trips (trip_tracker) to a
server: it samples the trips for its server (how often to record while moving,
heartbeats while parked), keeps the records until the server has them (in
memory and in a file_queue on the card), and sends them in batches through a
transport. The transports are components of their own, each an uplink:
teltonika_uplink (a tracking server such as Traccar, over UDP) and
compact_gps_uplink (Home Assistant's Compact GPS Tracker integration, through a
webhook). This one has no configuration: they load it.

A transport component extends UPLINK_SCHEMA with its own settings, makes its
Transport (transport.h) in to_code and passes it to new_uplink().
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.const import CONF_ID

DOMAIN = "tracker_uplink"
CODEOWNERS = ["@raetha"]
DEPENDENCIES = ["network", "trip_tracker"]

tracker_uplink_ns = cg.esphome_ns.namespace("tracker_uplink")
Transport = tracker_uplink_ns.class_("Transport")
CONF_TRANSPORT_ID = "transport_id"
CONF_SEND_INTERVAL = "send_interval"
CONF_MAX_QUEUE = "max_queue"
CONF_BATCH_MAX = "batch_max"
CONF_MOVING_INTERVAL = "moving_interval"
CONF_TURN_ANGLE = "turn_angle"
CONF_MIN_TURN_INTERVAL = "min_turn_interval"
CONF_HEARTBEAT_INTERVAL = "heartbeat_interval"
CONF_ALTITUDE = "altitude"
CONF_NEXT_REPORT_ON_STOP = "next_report_on_stop"
CONF_REPORT_ON_WIFI = "report_on_wifi"
CONF_FILE_QUEUE_ID = "file_queue_id"
CONF_TRIP_TRACKER_ID = "trip_tracker_id"
CONF_ON_KEEP_AWAKE_REQUEST = "on_keep_awake_request"
CONF_ON_LOG_UPLOAD = "on_log_upload"

# Bump when trackcodec::Record's layout changes, so stored files start afresh.
RECORD_FORMAT = 8

TrackerUplink = tracker_uplink_ns.class_("TrackerUplink", cg.Component)
FlushAction = tracker_uplink_ns.class_("FlushAction", automation.Action)
SampleConfig = cg.global_ns.namespace("trackcodec").struct("SampleConfig")
FileQueue = cg.esphome_ns.namespace("file_queue").class_("FileQueue", cg.Component)
TripTracker = cg.esphome_ns.namespace("trip_tracker").class_(
    "TripTracker", cg.Component
)


def _seconds(value):
    return cv.positive_time_period_seconds(value)


UPLINK_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(TrackerUplink),
        cv.GenerateID(CONF_TRIP_TRACKER_ID): cv.use_id(TripTracker),
        cv.Optional(CONF_SEND_INTERVAL, default="60s"): cv.All(
            cv.positive_time_period_milliseconds,
            cv.Range(min=cv.TimePeriod(seconds=5)),
        ),
        cv.Optional(CONF_MAX_QUEUE, default=300): cv.int_range(min=10, max=2000),
        cv.Optional(CONF_BATCH_MAX, default=40): cv.int_range(min=1, max=80),
        cv.Optional(CONF_FILE_QUEUE_ID): cv.use_id(FileQueue),
        cv.Optional(CONF_MOVING_INTERVAL, default="10s"): _seconds,
        # 0: no records on turns
        cv.Optional(CONF_TURN_ANGLE, default=30.0): cv.Any(
            cv.float_range(min=0, max=0), cv.float_range(min=5, max=180)
        ),
        cv.Optional(CONF_MIN_TURN_INTERVAL, default="3s"): _seconds,
        cv.Optional(CONF_HEARTBEAT_INTERVAL, default="15min"): _seconds,
        # Altitude: a byte or two per located record
        cv.Optional(CONF_ALTITUDE, default=True): cv.boolean,
        # The stop says when the next report comes (the device sleeps after
        # it), instead of a report of its own before sleeping
        cv.Optional(CONF_NEXT_REPORT_ON_STOP, default=False): cv.boolean,
        # A report each time Wi-Fi connects (a wake or an arrival at home)
        cv.Optional(CONF_REPORT_ON_WIFI, default=False): cv.boolean,
        # The server's answer to a batch asked the device to stay awake (Home
        # Assistant's integration can: the device can't be reached otherwise)
        cv.Optional(CONF_ON_KEEP_AWAKE_REQUEST): automation.validate_automation({}),
        # An upload the server asked for started (x: true) or ended (false)
        cv.Optional(CONF_ON_LOG_UPLOAD): automation.validate_automation({}),
    }
).extend(cv.COMPONENT_SCHEMA)


async def new_uplink(config, transport) -> cg.MockObj:
    """The uplink for a transport component's config (UPLINK_SCHEMA extended),
    sending through transport. Not registered: the transport component
    registers it, so its logs and timing warnings carry that component's name."""
    var = cg.new_Pvariable(config[CONF_ID])
    parent = await cg.get_variable(config[CONF_TRIP_TRACKER_ID])
    cg.add(var.set_parent(parent))
    cg.add(parent.add_listener(var))
    cg.add(var.set_transport(transport))
    cg.add(var.set_altitude(config[CONF_ALTITUDE]))
    if config[CONF_NEXT_REPORT_ON_STOP]:
        cg.add(var.set_next_report_on_stop(True))
    if config[CONF_REPORT_ON_WIFI]:
        cg.add(var.set_report_on_wifi(True))
    cg.add(var.set_send_interval(config[CONF_SEND_INTERVAL]))
    cg.add(var.set_max_queue(config[CONF_MAX_QUEUE]))
    cg.add(var.set_batch_max(config[CONF_BATCH_MAX]))
    for conf in config.get(CONF_ON_KEEP_AWAKE_REQUEST, []):
        await automation.build_automation(var.get_keep_awake_trigger(), [], conf)
    for conf in config.get(CONF_ON_LOG_UPLOAD, []):
        await automation.build_automation(
            var.get_log_upload_trigger(), [(cg.bool_, "x")], conf
        )
    cg.add(
        var.set_sample_config(
            cg.StructInitializer(
                SampleConfig,
                ("moving_interval_s", config[CONF_MOVING_INTERVAL].total_seconds),
                ("turn_angle_deg", config[CONF_TURN_ANGLE]),
                ("min_turn_interval_s", config[CONF_MIN_TURN_INTERVAL].total_seconds),
                ("heartbeat_s", config[CONF_HEARTBEAT_INTERVAL].total_seconds),
            )
        )
    )
    if CONF_FILE_QUEUE_ID in config:
        queue = await cg.get_variable(config[CONF_FILE_QUEUE_ID])
        record_size = cg.RawExpression("sizeof(::trackcodec::Record)")
        cg.add(queue.set_record_layout(record_size, RECORD_FORMAT))
        cg.add(var.set_file_queue(queue))
    return var


@automation.register_action(
    "tracker_uplink.flush",
    FlushAction,
    cv.maybe_simple_value({cv.GenerateID(): cv.use_id(TrackerUplink)}, key=CONF_ID),
    synchronous=True,
)
async def flush_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var
