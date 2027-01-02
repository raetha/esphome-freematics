# Changelog

All notable changes to this project are documented here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added

- With `obd-read.yaml`, the outside temperature, in cars that report it: sent with each trip's stop, to Home Assistant (Compact GPS Tracker 0.2.0 or later) and to a tracking server (Traccar shows it as `temp2`; `temp1` is still the dongle's own). It's one more standard, read-only request per reading.
- **Listening to the car (being tested):** with `obd-read.yaml` and a file that says what your car broadcasts (`packages/cars/`; the first is for the 2023 Volvo XC60 Recharge), the dongle hears the odometer, the hybrid battery's charge, the VIN, the car's own speed and whether it's on without asking, and asks only for the rest, every 10 minutes. It can then also sleep while the car charges. `obd_ask: "false"` sends the car nothing at all, without the fuel level, outside temperature, check engine light and fault codes. Many cars broadcast nothing on that port.
- With `obd-read.yaml`, fault codes come from every module of the car, not only two (seen on a Volvo, where eight answer). If the car doesn't answer that way, they're read as before.
- **Adding your car:** `examples/car-capture.yaml` records, in one drive, what a car broadcasts and answers on its OBD port. Attach the file to a "Car support" issue, and a comment says what was found, usually with settings to try at once; the car's file then comes with the next release. [How it works](https://github.com/raetha/esphome-freematics/blob/main/docs/adding-a-car.md), and what it leaves out of the file.
- `ha-integration.yaml` lists the optional WireGuard tunnel home (`wireguard.yaml`) with its settings. It hasn't run on a dongle yet.
- `obd_settle` (`obd-read.yaml`): how long the car has to be on before anything is asked, 180 s unless set.

### Changed

- Reports still waiting on the SD card when this version is installed are dropped, as their format changed. Update while the dongle has been connected for a few minutes and none are waiting.
- `obd-read.yaml` now warns about Volvo plug-in hybrids from model year 2022: reading the car's values can bring up a brief ESC warning and take the car out of Pure mode. It has happened several times on a 2023 XC60 Recharge, always at the first reading after a start; most drives bring nothing. The cause isn't known yet. The package is off unless you added it.
- With `obd-read.yaml`, the dongle resets its co-processor after each reading. From the first request on, it kept sending requests of its own, about 38 a minute, until the trip ended. The GPS misses a few seconds each time, so a reading comes every 2 minutes instead of every minute (`obd_read_interval`).

### Removed

- The native API example (`native-api.yaml`) and its package (`uplink-home-assistant.yaml`), because it isn't that useful by itself: it only shows live values while Home Assistant can reach the dongle, and nothing recorded offline ever arrives. Home Assistant's integration covers the same job and gets every trip whole, so use [`ha-integration.yaml`](https://github.com/raetha/esphome-freematics/blob/main/examples/ha-integration.yaml) instead. A dongle already running the example keeps working, but its next build from `main` fails. To keep building it, set `ref: 0.1.0` under `packages:` and `@0.1.0` in place of `@main` under `external_components:`; that version shows the battery voltage 11 times too high.

### Fixed

- Movement felt without a pause for over a minute counted as none, so a trip could end while creeping in traffic for five minutes, or in a tunnel after a restart.
- With `obd-read.yaml`, a trip could end while the car was still driving: a stop at a light where the car said it stood still held for the rest of the drive if the motion sensor then felt nothing (a smooth road, or the dongle hanging from a cable). Steady driving at 30 km/h or more now ends that.
- A trip the motion sensor doesn't feel now starts once GPS shows steady driving at 30 km/h or more, 300 m or more from where the car was parked.
- In a garage, GPS noise could make a parked car look like it was driving: with `obd-read.yaml`, a trip then ended minutes late, with a wrong distance and top speed. Once the car says it stands still or is off, only a fix from enough satellites counts against it, and the noise no longer adds to the trip.
- With `obd-read.yaml`, the fuel level after filling up showed the old level for several readings if the trip hadn't ended at the pump.
- After more than about 10 km without GPS (a long tunnel, a ferry), or when the first position was a wrong one, the dongle could refuse every later position until it restarted or slept. It now takes the new place as soon as a second position agrees with it.
- With `obd-read.yaml`, a list of more than five fault codes reached Home Assistant cut short, its last code broken off. All eight the dongle reads arrive whole.
- With `obd-read.yaml`, the permanent fault codes read on a trip are sent even when the dongle loses power as the car is switched off, as the other codes already were.
- With records kept on the SD card, the card's queue could stop with "read failed" when a server took several batches quickly after a drive without signal. Records then stayed in memory only until the next restart, and the oldest were dropped when it filled up.

- Reports sent while Home Assistant was starting were lost: until the Compact GPS Tracker integration has loaded, Home Assistant answers as if it had taken them. With Compact GPS Tracker 0.3.0 or later, the dongle keeps them and sends them again. It costs no extra cellular data. Older versions of the integration still work, with that gap.
- With 40 or more reports waiting, a server that refused them got the same batch again and again without a pause, each time at the cost of its cellular data. The dongle now waits for the next send interval (`ha_send_interval`, `tracking_send_interval`), a trip's stop or a new connection.

### Internal

- With the Volvo's file, the log says when its gas engine starts and stops, and the car's speed, hybrid battery and engine before each reading.
- `packages/bench-obd-opening.yaml`, for testing only: at each start, the co-processor's reset, a single `0100` while the car does 5 to 20 km/h, and the first reading go a minute or more apart, to find what brings up the Volvo's ESC warning.
- `file_logger` can be used more than once, and keep one component's lines in a file of their own (`only_tag`, `skip_tag`).
- `packages/bench-obd.yaml`, for testing only: runs an OBD bench test (listening, or listening and asking in turns) inside a normal configuration, over the air and into the normal log. It replaces the stand-alone test configurations.
- Five more changes are ready to offer to ESPHome, for its Wi-Fi and modem components (`docs/esphome-requests/10-14-pr.md`), and `packages/esphome-pending.yaml` runs them on a dongle while ESPHome reviews them. It's for testing only.
- The firmware download and `modem_supervisor` are ready for those changes to ship.
- The motion sensor and compressed HTTP updates are ready to offer to ESPHome (`docs/esphome-requests/07-09-pr.md`), and the plan says what moving to ESPHome 2027.1's own SD card support takes.
- README: Release, Build and License badges.
- A full review, recorded in `docs/audits.md`. The hardware, protocol, vehicle data and development pages say what's built today, and CI builds with ESPHome 2026.12.3.
- The development log and the finished bench tests are out of the docs; what still applies moved to the pages for each subject.
- After a release, `dev` is reset only if nobody pushed to it in the meantime.

## [0.1.0] - 2026-12-21

First release of ESPHome for Freematics: open firmware for the [Freematics ONE+ Model B](https://freematics.com/pages/products/freematics-one-plus) OBD-II dongle, built with [ESPHome](https://esphome.io), in place of Freematics' stock firmware. Plugged into a car, it tracks each trip by GPS and reports it over cellular (LTE-M) or Wi-Fi to a tracking server such as [Traccar](https://www.traccar.org), to Home Assistant through the [Compact GPS Tracker integration](https://github.com/raetha/ha-compact-gps-tracker), or to both, using as little cellular data as it can for a pay-as-you-go SIM.

By default the dongle only draws power from the OBD port and sends nothing to the car. Reading the car's own values is an option you turn on; it then sends only standard, read-only OBD-II requests, as a scan tool does, and only during trips. It's in daily use in two cars, a 2023 Volvo XC60 and a Subaru Forester. To start, pick the example configuration for how you want to report, paste it into ESPHome Device Builder and follow the [README](https://github.com/raetha/esphome-freematics/blob/main/README.md).

It needs ESPHome 2026.12.0 or later, and, for Home Assistant, Compact GPS Tracker 0.1.0 or later.

### Added

- **Trip tracking:** trips are told from GPS and the dongle's motion sensor, and dated when the car really started and stopped. Stop-and-go traffic stays one trip, a trip survives the dongle restarting, and each stop carries the trip's distance and top speed.
- **A tracking server:** Teltonika records over UDP, acknowledged so nothing is lost, about 12 KB per hour of driving. Tested with Traccar, trip reports included; a script checks that your server answers the dongle.
- **Home Assistant:** compact batches to the Compact GPS Tracker integration's webhook, through Home Assistant Link or your own HTTPS address, and at home to Home Assistant's local address (reports, log uploads and firmware downloads alike). After an update, however it was installed, the dongle reports at once on any network, so Home Assistant shows the new version within a minute or so instead of at the next trip or heartbeat. Home Assistant gets the car's location, trips and sensors, and can ask the dongle to stay awake, upload or clear its log, or restart, even while it sleeps: the request goes with the dongle's next report. Firmware updates through the integration are optional, and need the dongle's firmware key, which the integration shows for each dongle (`ha_firmware_key`): the dongle proves it has the key when it asks for an image, without sending it, so the webhook URL alone never gets the image, which holds the build's secrets (Wi-Fi passwords, keys, the webhook URL).
- **Wi-Fi, cellular or both:** each network is a package of its own, so a dongle without a SIM can ride on Wi-Fi alone (a phone's hotspot on the road), or one on cellular alone needs no Wi-Fi set up (it's then updated over USB or through the integration, as Device Builder can't reach it). On Wi-Fi alone, the dongle looks for a lost hotspot while driving too: at once, then for a minute every 5 minutes (`wifi_drive_search`).
- **Coming from the stock firmware:** the README says what changes for a Traccar server (Teltonika on UDP 5027 instead of Freematics' protocol on 5170, the port forward, a DNS-only name) and what doesn't (the device ID, so the Traccar device and its history stay).
- **Four example configurations**, each complete on its own: a tracking server, Home Assistant's integration, both together (Home Assistant told only of trip starts and stops), and the native API (untested).
- **Low cellular data:** Wi-Fi first, with the cellular module off while a known Wi-Fi network is connected; the clock set from GPS at the first fix, and no time server asked over cellular after a wake when GPS has the time; while the car is parked, Home Assistant hears from the dongle over cellular only at its check-in every 6 hours. The dongle counts its own cellular data, in its logs and as a Cellular data sensor.
- **Sleep while parked:** 10 minutes after the car is switched off and still, the dongle sleeps, waking when the car is started or moved, and every 6 hours to check in.
- **Optional vehicle data:** fuel level, odometer, a hybrid's or an EV's battery, the check engine light, stored, pending and permanent fault codes and the VIN, asked only once the car's 12 V has shown its engine running for 3 minutes, so its modules have started up (a towed car is tracked but never asked), one request every 2 seconds. When a trip ends, the dongle resets its OBD chip, so it isn't connected to the car's bus while parked. Tested on both cars.
- **Optional crash and rollover detection** during trips, reported to both servers. It isn't an emergency call system.
- **Optional SD card:** every record kept on the card until the server has it, and a log on the card that Home Assistant's integration can ask for over Wi-Fi.
- **The board:** the SIM7070G cellular module on LTE-M (tested with Hologram SIMs), recovering by itself from a stuck module and waiting out a new SIM's first registration; the internal GPS through the dongle's co-processor; the motion sensor; a corrected battery voltage; beeps as in the stock firmware; the Model B's 8 MB of PSRAM, holding network and TLS buffers so the dongle's own memory stays free.
- **Logs safe to share:** no GPS coordinates, webhook addresses or Wi-Fi network names, and an issue form that says what else to check before posting.

### Internal

- A bench configuration that logs the CAN frames another scan tool exchanges with the car, through an OBD splitter (`examples/bench-can-listen.yaml`), to learn how it reaches each module.
- Checks on ruff 0.17.8, clang-format 23.1.5 and clang-tidy 23.1.7 (ESPHome's own); PyYAML stays at ESPHome's exact pin (6.0.4), and Dependabot leaves it to ESPHome's updates.
- CI builds with ESPHome 2026.12.2.
- CI also builds the uplinks on cellular alone, without Wi-Fi, and the owner's configuration with each network alone; it validates every example but compiles only the four that cover the rest.
- A Home Assistant connection kept open is closed when Wi-Fi comes or goes or the network drops, so the next report opens a new one without error lines in the log.
- The examples keep a setting they change in its package's section (`tracking-server-and-ha.yaml`'s `ha_moving_interval`), so every package's settings stay together.
- The webhook client, the log upload and the uplink in files of their own (`poster.cpp`, `upload.cpp`), as the local address already was; no change in behaviour.

[Unreleased]: https://github.com/raetha/esphome-freematics/compare/0.1.0...dev
[0.1.0]: https://github.com/raetha/esphome-freematics/releases/tag/0.1.0
