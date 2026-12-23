# Bench tests

What's left to test on the hardware, in order. Each test has the config change, what to look for, and what to send back. When a test passes, its result goes in [plan.md](plan.md) → Log and the test comes out of this file; the finished ones are listed at the end.

Logs come from Device Builder over Wi-Fi (open the logs, wait two minutes, save them), or from the SD card for anything away from Wi-Fi (`sd-logs.yaml`; with `sd-logs-upload.yaml`, the integration's "Request log upload" switch fetches it over Wi-Fi). The log is at INFO unless set otherwise: trips, sends, networks and sleep, with warnings. While testing, set `logger_level: DEBUG` in the device config's substitutions: the live log, the card's log and the co-processor's all follow it.

**Before 0.1.0:**

1. **The latest `dev` in both cars** (both ran b7f80d2 from 2026-12-17's evening; the checks below changed after it). Rebuild both from `dev`, upload the image through the integration to see its version, and drive as usual with the integration's latest test build. Send back each dongle's card log. Look for: right after the update, Home Assistant showing the new version within a minute or so, on any network; at home, `Home Assistant's local address answers on this Wi-Fi connection` at each connection, and `doesn't answer` on the hotspot or any other network (no 5 s waits there); no `esp_tls session context cannot be NULL`; the Subaru's cellular attaching anywhere (it didn't all of 12-17). From 12-18 (the Volvo's ESC warning): the first OBD reading at least 3 minutes after the car came on (`OBD: not asking yet` before it), requests 2 s apart, no dash warning at the start of a drive, and no `poll_write select error` after Wi-Fi comes or goes. After each wake: `Co-processor awake: ATI answered at try N, without a reset`, then `ATGPSON` answered and a GNSS fix as usual, and the OBD reading working (if not, the reset goes back); `Clock set from GPS: no SNTP this wake` when a fix came within 25 s, `No GPS fix yet: setting the clock by SNTP` otherwise. From 12-19 (Wi-Fi and cellular as packages of their own): after a build with both, `Wi-Fi up: turning LTE off` within 5 s of joining home Wi-Fi, `Wi-Fi gone: turning LTE on` 30 s after leaving it, and the module powered down before sleep (no `PPP up` after `Standby: parked`); the examples need the two new package lines (`network-wifi.yaml`, `network-cellular.yaml`) after the board package.

**Reading the cars: on hold (2026-12-23).** An ESC warning came on in the Volvo during test 2, parked ([vehicle-data.md](vehicle-data.md) → "Volvo's own warning"). Nothing that asks or listens on a car's bus is tested until it's understood.

2. **The Volvo without OBD.** Drive as usual with `obd-read.yaml` commented out, for two weeks or so. Look for: any ESC warning, or Pure mode dropping out by itself; note the time. None says the OBD side does it; one says the dongle does it just by being plugged in, or the car by itself.

Set aside: the Volvo's broadcasts on a drive, and listening beside the BlueDriver on the Subaru (steps in this file's history).

## Done

Results in [plan.md](plan.md) → Log; each test's full steps are in this file's history (`git log -p docs/bench-tests.md`).

- Why only two of the Volvo's modules are heard (was 2, 2026-12-23): the co-processor's filter commands don't apply to requests; the test brought up an ESC warning ([vehicle-data.md](vehicle-data.md)).
- Listening beside the BlueDriver on the Volvo (was 2, 2026-12-23): its requests, eight modules and the U0100 heard ([vehicle-data.md](vehicle-data.md)).
- Traccar reachable from outside, and answering the device over Wi-Fi (was 1, 2).
- The cellular module answering (was 3, with a probe config since removed: the module answers on the pins `hardware.md` gives), ESPHome's modem component on its own (3b) and bringing LTE up (4), everything over LTE (5).
- The SD card (6), drives (7), sleep while parked (7b), impact, temperature and motion (7d: seen in the cars' logs; the GNSS restart moves to test 1), downloading the log over Wi-Fi (7e; the download is gone, replaced by the upload in test 1).
- ESPHome's modem fixes: esphome/esphome#23163 and #23166 (passed on 2026-11-30, results on the pull request; both merged) (7f).
- The stock firmware for comparison (8) was never needed: the module answered.
- ESPHome's modem pressing the power key itself (was 5, run 1 on 2026-12-01; results on esphome/esphome#23697). Its run 2, a press too short to start the module so the switch-off hold runs, was left out: a 50 ms press still started this SIM7070G, and the board package doesn't use the option yet. The config is in this file's history.
- The GNSS restart (from test 1): fired indoors on 2026-12-01, and outdoors on 11-23 it brought a fix back. The log upload through Home Assistant (from test 1): the Volvo's logs came back that way on 12-06.
- ESPHome 2026.11.2 and the supervisor with a SIM the module didn't read (was 5, 2026-12-08): four power-ons with the module restarted at its first answer, 9 s after the press, as in the two losses of 11-22; each time the SIM read "SIM failure", ESPHome powered it up with CFUN=1 within 3 to 4 s (#23163), and PPP came up about 10 s after the restart. ESPHome's restart for a SIM still unready after 60 s (#23166) was never needed, so the double restart plan.md describes can't be brought on this way.
- A new SIM's first registration (was 2, 2026-11-30 to 12-01): `bench-sim-reset.yaml` made the Volvo's dongle's SIM look never-registered, and on the next drive the normal firmware, LTE-M only, registered it and connected by itself (the drive's PPP drops on 12-01 came after it had). How long the first registration took wasn't recorded. So the fallback (was 3, `bench-sim-setup.yaml` for a SIM that won't register) wasn't needed; the config stays in `examples/` for that case.
- Vehicle data on the Volvo (was 4, 2026-12-06 to 12-08): the button's pass parked, then readings during drives; the values reached Home Assistant and Traccar with each stop, with no dash alert (the owner, 12-08). `obd-read.yaml` is in the examples, commented out.
- Firmware updates through the integration (was 2, 2026-12-09 to 12-12): installed over Wi-Fi from the update entity and rolled back; the same image isn't downloaded twice (the owner, 12-12).
- Trips refined by OBD on the Volvo (was 3, seen in its card log of 12-11 and 12-12): "switched off" made the car stand still and the trip stopped 300 s after it stopped; "on" at 0 km/h at lights kept the trip going once it drove off; checks came minutes apart on the move.
- Crash and rollover detection on USB power (was 4, 2026-12-12): armed 15 s after power-up with the gyroscope on; drops onto a bed and taps reported nothing at 8 km/h; the dongle swung by hand into the owner's leg read 8 and 9 km/h (9.8 and 11.2 g), a real stop at that speed; rollovers reported at 60 to 62 degrees, again each time it came back upright; Home Assistant got each as an Impact event of the right type.
- A drive in each car on the current `dev`, with the timed stay-awake request (was 1; drives last on 12-14, the request on 12-06 and 12-09).
