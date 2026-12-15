# Configurations

The board package (`packages/freematics-oneplus-b.yaml`) is the same for every dongle; what differs is where the data goes. Other tracker protocols, and what each would add, are compared in [protocols.md](protocols.md). Each choice is an uplink package: `examples/car.yaml` loads Traccar's, the integration's or both, and `examples/car-home-assistant.yaml` the native API's. Cellular data is the deciding cost, so each has an estimate (approximate; check against the carrier's usage page).

| | Traccar ([example](https://github.com/raetha/esphome-freematics/blob/main/examples/car.yaml)) | Home Assistant, native API ([example](https://github.com/raetha/esphome-freematics/blob/main/examples/car-home-assistant.yaml)) | Home Assistant integration ([example](https://github.com/raetha/esphome-freematics/blob/main/examples/car.yaml), with `uplink-ha-webhook.yaml` uncommented) |
| --- | --- | --- | --- |
| Package | `uplink-tracking-server.yaml` + the `teltonika_uplink` component | `uplink-home-assistant.yaml` | `uplink-ha-webhook.yaml` + the `compact_gps_uplink` component, and the [Compact GPS Tracker integration](https://github.com/raetha/ha-compact-gps-tracker) |
| Transport | UDP to Traccar's Teltonika port, no tunnel | Native API dialled from the device, through WireGuard | HTTPS POST to a Home Assistant webhook (Home Assistant Link or HA's own address), no tunnel |
| Wire format | Teltonika GH3000 (codec 7): 19 bytes per fix with altitude (17 without), batched, acknowledged | Protobuf state updates, batched every 2 s; HA pings every 20 s when idle | Compact batches: about 11 bytes a record while driving, sent every 5 minutes, acknowledged |
| Driving, one hour (defaults) | about 12 KB | about 200 KB | estimated 25 to 50 KB, mostly HTTPS overhead per batch (to be measured) |
| Parked away from Wi-Fi | about 0.4 KB an hour (a heartbeat every 15 min); with `packages/standby.yaml` asleep after 13 minutes, a few hundred bytes per 6-hourly report (estimated, not yet measured) | about 55 KB an hour while connected over LTE (no parked mode yet) | a batch per heartbeat (15 min), about 1 to 2 KB each (estimated); with `standby.yaml` as for Traccar |
| A workday: one hour of driving, 8 hours parked at work, the rest at home on Wi-Fi | about 15 KB | about 650 KB | estimated 60 to 110 KB |
| Offline (no signal) | Fixes queue in memory (300 by default, about 50 minutes of driving) and go out when Traccar answers; lost on reboot unless `sd-tracking-server.yaml` keeps them on the SD card (50,000) | Nothing kept: HA shows unavailable | Records queue in memory (300) and go out when Home Assistant answers; lost on reboot unless `sd-ha-webhook.yaml` keeps them on the SD card (50,000) |
| Track timestamps | Each fix carries its GNSS time | HA's arrival time | Each record carries its GNSS time; Home Assistant shows the newest as the current state (it keeps no back-dated history) |
| In Home Assistant | Through Traccar (Traccar Server integration): device tracker and attributes | Native entities; a template device tracker over latitude/longitude ([home-assistant.md](home-assistant.md)) | The integration's device tracker, sensors, a moving sensor and trip events |
| Needs at home | Traccar reachable on UDP 5027 | Home Assistant 2026.10+, a WireGuard server | Home Assistant reachable over HTTPS (Home Assistant Link, or its own external address) |
| Diagnostics | Logs in Device Builder over Wi-Fi, or on the SD card (`sd-logs.yaml`); battery voltage with each start, stop and heartbeat | Cellular signal, heap, uptime, reset reason, battery voltage, probe buttons | As Traccar's |

The stock telelogger used a few hundred KB on a busy day and 10 to 15 KB on a typical one, logging GPS only, so the Traccar configuration is in the same range with every fix delivered and acknowledged.

The Traccar figures come from a simulation through the real tracking filter and encoder (`tests/test_simulation.py`; IP and UDP headers and Traccar's answers included): an hour of town and highway driving makes about 385 records in 64 packets, 12.3 KB with altitude (11.5 KB without, `tracking_altitude: "false"`); 8 hours parked on LTE makes 32 heartbeats, 3.3 KB. Most of a packet's cost is fixed (about 80 bytes of headers and answer), so fewer, fuller packets save the most:

| Setting (substitution) | Driving, one hour | Parked on LTE, 8 hours |
| --- | --- | --- | --- |
| Defaults: send every 60 s, heartbeat every 15 min | 12.3 KB | 3.3 KB |
| `tracking_send_interval: 120s` | 9.9 KB | |
| `tracking_send_interval: 300s` | 8.4 KB | |
| `tracking_heartbeat_interval: 30min` | | 1.6 KB |
| `tracking_heartbeat_interval: 1h` | | 0.8 KB |

A longer send interval delays what Traccar shows by that much while driving; nothing is lost, and stops and heartbeats still go out at once.

Both have Wi-Fi first (the board package): on a known Wi-Fi network LTE is switched off and everything goes over Wi-Fi.

## Traccar

The board package's trip tracker (`trip_tracker`) decides once per car when a trip starts and stops, so Traccar and Home Assistant always agree; each uplink (`teltonika_uplink`, `compact_gps_uplink`, on the shared `tracker_uplink` core) then decides which fixes become its records:

- **Moving** (speed at or above 6 km/h): a record every `tracking_moving_interval` (10 s), plus one early when the course turns by `tracking_turn_angle` (30°), so corners stay sharp without recording every second. For Home Assistant the same settings are `ha_moving_interval` and `ha_turn_angle`; `ha_moving_interval: 0s` sends only each trip's start and stop (and the heartbeats while parked), so beside Traccar, Home Assistant gets where each trip began and ended while Traccar has the track.
- **Trip start**: once 3 fixes in a row are fast and the car is 50 m from where it was parked, with battery voltage, temperature, cellular signal and a motion flag. A still receiver with a weak fix (indoors, few satellites) reports a fast fix now and then and drifts tens of metres, which would otherwise start trips while parked and keep the device from sleeping. And only within 5 minutes of the motion sensor feeling the car move (getting in, a door, the road; `motion_threshold`, 100 mg between samples at 100 Hz), so a garage, a house or a desk never starts one however far the fix wanders, whether the dongle is powered from the OBD port or over USB. Without a supported motion sensor (the Model B's ICM-42627 is), the GPS rule decides alone. GPS decides whether there's a trip; the start is dated when it began: at the first of those fast fixes, or earlier, when the motion sensor had been feeling movement without a pause since before that fix (the receiver still finding its first fix as the car drives off), at most 5 minutes earlier, so loading the car just before driving off isn't counted. A start dated before GPS saw the car has no position (Traccar and Home Assistant keep where the car was parked), and the first fast fix follows it as part of the trip. The stock telelogger avoids the same drift differently: it switches GPS off 3 minutes after it last saw 2 km/h or a jolt, and wakes only on a 0.4 g jolt, so a parked car sends no positions at all; awake, it sends every fix, and Traccar makes trips from their speed.
- **Trip stop**: after `trip_stop_delay` (300 s; the telelogger's was 180 s) standing still, dated when the car stopped; creeping at 2 km/h or more while the motion sensor feels the car move counts as moving (stop-and-go traffic); nothing is recorded while a trip stands still; sent at once, with the same extras as a start.
- **Parked**: a heartbeat every `tracking_heartbeat_interval` (15 min, the telelogger's), with the same extras; `0s` turns it off. Without a fix it carries no position and Traccar keeps the last one.
- **Crash or rollover** (optional, `crash-detection.yaml`): during a trip, a change of speed of 8 km/h or more within 150 ms (the trigger of cars' own crash recorders) or the dongle tilting 60 degrees from upright sends a record at once, with the crash's change of speed and peak. Not an emergency call system: [crash-detection.md](crash-detection.md).

The extras are a few bytes on records that are rare anyway (starts, stops, heartbeats); a stop also carries the trip's distance, counted from every GPS fix. In GH3000 (the default), Traccar's decoder names only battery and motion; the rest arrive as `io` attributes, with Traccar's unsigned values:

| Attribute | Value |
| --- | --- |
| `io72` | The dongle's temperature in °C (its motion sensor's chip); above 127 is below zero: subtract 256 |
| `io205` | The cellular signal as −dBm (85 is −85 dBm); absent on Wi-Fi |
| `io247` | A crash's peak acceleration in tenths of a g (64 is 6.4 g), with `crash-detection.yaml` |
| `io248` | A crash's change of speed in km/h |
| `io249` | 1: the car rolled over |
| `io199` | On a trip's stop: the trip's distance in metres |

A Traccar computed attribute can turn them into named ones, or raise an alarm on a crash or a rollover (Settings → Computed attributes: `io247 || io249 ? "accident" : null` for `alarm`). With `tracking_codec: codec8` and the device's model set to FMB003 (below), Traccar names them itself: `power` (battery voltage), `temp1`, `rssi` (0 to 5 bars), `tripOdometer`, `motion`, `sleepMode` (2 when the dongle goes to sleep) and an `accident` alarm on a crash or a rollover.

Records wait in memory and go out together every `tracking_send_interval` (60 s), sooner on a stop, a heartbeat, or a full batch of 40. Traccar answers each packet with the number of records it took; until it does, the records stay queued and are sent again (after 30 s, the transport's `ack_timeout`; after three tries the server's name is looked up again). An answer that arrives late, after the records went again, still counts for the records both packets carried, so a slow network doesn't send them a third time. A lost answer can mean Traccar stores a fix twice.

Why Teltonika's formats: GH3000 is the densest location record Traccar decodes (4-byte time, 8 bytes of position, a byte each for course, speed and satellites), and Traccar acknowledges UDP packets, which the Freematics protocol it uses for the stock firmware doesn't do for positions. Codec 8, what Teltonika's current trackers send, is read by nearly every tracking platform, at 30 bytes a fix (an 8-byte time in milliseconds, 4-byte coordinates, 2-byte altitude, course and speed, and the value counts). A server reads the codec from each packet (Traccar's single Teltonika port takes them all), so the default, `tracking_codec: auto`, sends GH3000 and switches a packet to codec 8 or 8E only when a record carries what GH3000 can't (nothing yet; vehicle values such as the VIN will). `tracking_codec: codec8` sends codec 8 always (8E for a packet that needs it), for platforms that don't read GH3000, at about 50% more data while driving ([protocols.md](protocols.md)). The Freematics protocol is text, about 60 bytes per fix, and unacknowledged UDP is how data went missing. In Traccar the device is the same: by default the dongle sends the 8-character ID Freematics' firmware gave it (the "Device ID" entity), or set `tracking_device_id` to the identifier it has; it just arrives on port 5027 (Teltonika) instead of 5170 (Freematics). Open UDP 5027 on the server if it isn't.

The `tracking_*` settings are substitutions in `packages/uplink-tracking-server.yaml`, `trip_stop_delay` and `motion_threshold` in the board package; a device config overrides any of them.

### Traccar server settings

- **Teltonika protocol on port 5027 with UDP**: in Traccar 6, **Settings → Protocols** decides each protocol's port and transport (Disabled, TCP, UDP or All), stored in Traccar's database; `traccar.xml` (`protocols.enable`, `teltonika.port`) only seeds those settings the first time Traccar starts, so editing it later changes nothing. Set Teltonika to UDP or All. Behind Docker or a firewall, publish `5027/udp` explicitly (a plain `-p 5027:5027` is TCP only).
- **The device**: its identifier is the dongle's own 8-character ID by default (the "Device ID" entity: the one Freematics' firmware showed and sent), so a dongle that ran that firmware keeps its Traccar device; `tracking_device_id` sends another with every packet. With `tracking_codec: codec8`, set the device's **Model** to `FMB003` (Teltonika's OBD dongle; any `FMB` model with three digits works), so Traccar names the values instead of numbering them; on another platform, add the device as a Teltonika FMB003.
- **`status.timeout`** (default 600 s): longer than the parked heartbeat, or a parked car flips to "unknown" between heartbeats. With the 15 minute heartbeat, 1200 or more; with `packages/standby.yaml`, the device reports every 6 hours while asleep, so expect "offline" between reports (Traccar keeps the last position) or raise it past 21600.
- **Leave `filter.outdated` off** (its default): parked heartbeats without a fix carry no position and would be dropped.
- **`filter.duplicate`** only catches a repeat of the latest position, so it doesn't help with the rare batch Traccar stores twice (when its acknowledgement is lost). Leave it as you have it.
- **Trips**: the defaults suit this (motion from speed; a trip ends after `report.trip.minimalParkingDuration`, 300 s, parked).
- **A name that isn't proxied**: Cloudflare's proxy (the orange cloud) and Cloudflare Tunnel carry web traffic only, not UDP, so a proxied name gives the dongle Cloudflare's address and its packets go nowhere. Use a DNS-only record (grey cloud) for the dongle, pointing at the home address, even if the web interface stays proxied under another name.
- **Checking**: `tracker-server.log` shows the Teltonika packets and "Unknown device" if the identifier doesn't match (Traccar doesn't answer unknown devices). From any computer outside the home network (a phone's hotspot), `python3 scripts/traccar_check.py <host> <device id>` sends one time-only record the way the dongle does and says whether Traccar answered.
- **Verified**: the encoder's packets (a time-only record, a fix, a full batch of 40) were checked against Traccar 6.17.0 itself, which decoded them and answered with the acknowledgement the uplink expects (`tests/test_traccar_server.py`).

## Home Assistant integration

The Traccar configuration's tracking, sent to Home Assistant instead (or as well: `uplink-ha-webhook.yaml` works beside `uplink-tracking-server.yaml`). Add the device in Home Assistant's [Compact GPS Tracker integration](https://github.com/raetha/ha-compact-gps-tracker): it creates a webhook and shows its URL (Home Assistant Link address when Home Assistant Link is on, otherwise Home Assistant's own external address), which goes into Device Builder's secrets as `ha_webhook_url`. Nothing at home is opened to the internet beyond what Home Assistant already serves.

Each batch is one HTTPS request: the records in a compact binary form (`components/compact_gps_uplink/compact.h`: the first record in full, then only what changed, about 11 bytes a record while driving against GH3000's 19, sent as base64 text, about 15, because Home Assistant Link relays a webhook's body as a UTF-8 string that binary wouldn't survive), posted every `ha_send_interval` (5 minutes) and at once on a trip start, stop or heartbeat, and before the dongle sleeps, so a trip's last records don't wait for the next interval. Home Assistant's answer acknowledges the batch; until then the records stay queued. Most of the cost is the request itself (TCP, TLS and HTTP headers, roughly 1 to 2 KB): the client keeps the connection open between batches while the server allows, and resumes the TLS session with a ticket when it doesn't. The posting runs in a task of its own, so the main loop never waits for the network. The webhook URL is the only key, so it never appears in the logs. Each acknowledged batch says in the log whether it went over the kept connection, a new one, or was sent twice because the kept one had closed while idle (the counts since boot are in the configuration dump), to measure what keeping the connection saves.

The same extras ride along (temperature, cellular signal, a crash's change of speed and peak, a rollover), in a block of tagged values a reader skips when it doesn't know them, so newer dongles keep working with older versions of the integration. Before sleeping, the dongle adds when it will report again (its next heartbeat wake), so the integration's Reporting sensor knows a quiet night from a dongle that's gone.

Firmware updates through the integration are optional (`uplink-ha-firmware.yaml`), for a dongle that rarely sees Device Builder on Wi-Fi: an image uploaded in the integration's options is installed from its Firmware update entity. Each answer carries one letter while the install waits; the dongle asks for the image's link only once it can download (parked, on Wi-Fi, or on cellular if the integration allows it, with a usable signal, the car battery not low and enough memory), then downloads it deflated and inflates it as it comes with ESPHome's own OTA inflater (the native OTA's, for compressed uploads) straight into the spare app partition, checks the MD5 and restarts into it (an image that doesn't start properly rolls back). It needs Home Assistant at an external HTTPS address (Home Assistant Link's remote access counts; its webhook relay can't carry the download), adds 3.7 KB of flash and 0.3 KB of RAM held from boot (about 7 KB more only while it downloads), and costs about 0.8 MB of data each try for a 1.2 MB image, so cellular is off by default.

Home Assistant can't store states with past timestamps: records sent late (after a coverage gap) update the device to the newest one, and their trip starts and stops still arrive as events with their real times, but there's no track history as in Traccar. The integration adds up each trip from its points (distance, duration, top and average speed) and reports it with the trip's stop. For a track history, run both.

## Home Assistant

**Untested, and may be removed:** this configuration builds but has never run on a dongle, and it may not earn its place next to the integration. Compared with the integration it is live only (records made without a signal never reach Home Assistant, where the integration gets the whole trip once the dongle reconnects), needs a template device tracker, and has no heading, altitude, HDOP, moving state, trip start and stop events, trip statistics, or last and next report times.

The native API with `outgoing_connection`: the device dials Home Assistant, so HA never needs to reach it behind the carrier's NAT, and no MQTT broker is involved. Simple and live, but every update is its own small exchange and HA keeps the connection alive with pings, so it costs far more data than the Traccar configuration, and it has no timestamps, so nothing can be replayed. Fine on Wi-Fi or with a generous data plan; details in [networking.md](networking.md).

## Later

- **Traccar and Home Assistant together without extra data:** Home Assistant's Traccar Server integration already shows Traccar's devices, so the Traccar configuration reaches HA at no extra cellular cost.
- **Back-dated statistics in the Home Assistant integration:** values from late batches (battery voltage, distance) as long-term statistics ([backlog.md](backlog.md)).
- **MQTT:** not built; it would sit between the Traccar and native API configurations in data use and adds a broker ([backlog.md](backlog.md)).
