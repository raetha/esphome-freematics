# Bench tests

What's left to test on the hardware, in order. Each test has the config change, what to look for, and what to send back. When a test passes, its result goes in [plan.md](plan.md) → Log and the test comes out of this file; the finished ones are listed at the end.

Logs come from Device Builder over Wi-Fi (open the logs, wait two minutes, save them), or from the SD card for anything away from Wi-Fi (`sd-logs.yaml`; with `sd-logs-upload.yaml`, the integration's "Request log upload" switch fetches it over Wi-Fi). The log is at INFO unless set otherwise: trips, sends, networks and sleep, with warnings. While testing, set `logger_level: DEBUG` in the device config's substitutions: the live log, the card's log and the co-processor's all follow it.

**Before 0.1.0:** test 1, then tell Claude the release is ready.

## 1. A drive in each car on the current `dev`

The Volvo's 12-04 to 12-06 card log covered the rest of this test (cellular, sleep and waking, the Wi-Fi search on arrival, the SD card, the log upload through Home Assistant; the GNSS restart showed on 12-01). Left:

- **The Subaru**, its dongle on the OBD port, the config up to date with the Volvo's (with `obd-read.yaml` if you want its values; the Volvo's passed test 4): a drive with the check engine light and EyeSight watched at the start (the 11-27 light was most likely the car's own EVAP fault, P2404; a scan afterwards settles it). Look for every trip in Traccar with its start and stop where they happened, and the card log (fetched with "Request log upload" if the config has `sd-logs-upload.yaml`, or from the card).
- **The Volvo**, one drive on the current `dev`: done 12-08 (the drive home on the consolidated packages; plan.md → Log). One drive more after 3b0749d, to see a stop keep the values read on the move.
- **"Request stay awake (timed)"** in the Volvo's integration, with the dongle asleep at home: at its next wake (open a door, or wait for the 6-hourly heartbeat) the card log should show "Standby: Home Assistant asked it to stay awake", the dongle's "Stay awake for 30min" switch on, and sleep 30 minutes later.

**Send back:** the card's log from each dongle, and anything Traccar or Home Assistant showed that looks wrong.

## 2. Firmware updates through the integration

Install the integration's newest test build, uncomment `packages/uplink-ha-firmware.yaml` in the device config, and install that once with Device Builder. After the dongle's next batch, its device has a Firmware update entity.

1. Build the same config again in Device Builder (any change shows, a new build time is enough), Download → "OTA format", and upload it in the integration's options (Configure), cellular off.
2. Install from the update entity while the car is parked somewhere with Wi-Fi the dongle knows (the office's). Look for "Home Assistant asks for a firmware update, over Wi-Fi", "Downloading the firmware update over Wi-Fi", "Firmware update installed: ... bytes from ... downloaded", the restart, and the entity no longer in progress with the new build time as installed.
3. Roll back: upload the build from before step 1 and install it the same way.
4. On cellular only, with the option off: the dongle logs that it's asked, and downloads nothing until it's on Wi-Fi.
5. A cut download: start an install, and switch the Wi-Fi off (or move out of range) partway. Look for "Firmware update failed: the download was cut short" and the dongle running its old image; it tries again 30 minutes later.

**Send back:** the log from the request to the restart, how long the download took, the update entity's states, and whether `config/compact_gps_tracker/<entry ID>/firmware.deflate` is gone once the dongle runs the new build.

## 3. Trips refined by OBD (the Volvo)

With `obd-read.yaml` on, as now. Park somewhere GPS drifts (a parking garage, the hospital's), switch the car off and leave it.

1. Look for "OBD check: speed 0 km/h, fuel level 0 %: switched off" (or the hybrid battery) a minute or two after parking, then "The car says it stands still", and the trip's stop about 5 minutes after the car stopped, dated when it stopped, even with fixes at 6 km/h or more in between.
2. At a long light or in a queue (a minute or more), the check says "on" at 0 km/h, and the trip goes on once the car drives off (felt moving).
3. On a long smooth road, no check at all, or one every 5 minutes at most if the motion sensor feels nothing.

**Send back:** the log of the drive, and Traccar's and Home Assistant's trips for it.

## 4. Crash and rollover detection, on USB power

On the bench, with `packages/crash-detection.yaml` uncommented, on the current `dev`. The motion sensor's reading changed for every configuration with it (the FIFO now carries gyroscope packets when asked), so a drive on this `dev`, with or without the package, should also show movement, wake-on-motion and trips as before. Use the Subaru's dongle or a spare, on USB, near Wi-Fi so its reports reach the servers. The detector learns "upright" from the first second after it's armed, so keep the dongle still, the way it sits in the car, until the log says "Armed". **Turn off any Home Assistant automation on the Impact event first** (and tell the family if one texts them), as these reports are real.

In the device config's substitutions: `crash_test_armed: "true"` (armed without a trip), `logger_level: DEBUG`, and `standby_on_usb: "false"` (it stays awake).

1. **Start-up:** plug it in and handle it for the first 15 seconds. Nothing is reported; at 15 s "Armed" and "Gyroscope on" show.
2. **What isn't a crash (8 km/h, the setting it runs with in a car):** tap and knock the dongle hard on the desk, drop it flat onto a cushion from 30 cm, wiggle the USB plug, slide it around. None of these should log "Crash". Any that does: note what you did.
3. **A crash it can see on a bench:** set `crash_delta_v: "3"` and install. Slide the dongle sharply along the desk into a heavy book, or swing it in your hand and stop it hard against your other palm (about 1 m/s, a brisk push). Look for "Crash: speed changed by N km/h, peak N g", then a record at once: the Impact event in Home Assistant with `delta_v_kmh` and `peak_g`, or `io247` and `io248` in Traccar. Set it back to `"8"` afterwards.
4. **Rollover:** from upright, tilt it 30 to 45 degrees and hold (no rollover); turn it onto its side (90 degrees), quickly, then slowly over a few seconds: "Rollover: tilted N degrees from upright" each time it passes 60, a rollover event in Home Assistant (`io249` in Traccar). Back upright, then over again: a second one. Upside down counts once, at 60.
5. **Off again:** `crash_test_armed: "false"` (and `standby_on_usb` as it was). On USB without a trip it stays disarmed: tilting or knocking it reports nothing.

**Send back:** the log of each step, what Home Assistant's Impact event (or Traccar) showed, and anything reported that shouldn't have been.


Results in [plan.md](plan.md) → Log; each test's full steps are in this file's history (`git log -p docs/bench-tests.md`).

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
