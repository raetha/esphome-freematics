# Bench tests

What's left to test on the hardware, in order. Each test has the config change, what to look for, and what to send back. When a test passes, its result goes in [plan.md](plan.md) → Log and the test comes out of this file; the finished ones are listed at the end.

Logs come from Device Builder over Wi-Fi (open the logs, wait two minutes, save them), or from the SD card for anything away from Wi-Fi (`sd-logs.yaml`; with `sd-logs-upload.yaml`, the integration's "Request log upload" switch fetches it over Wi-Fi). The log is at INFO unless set otherwise: trips, sends, networks and sleep, with warnings. While testing, set `logger_level: DEBUG` in the device config's substitutions: the live log, the card's log and the co-processor's all follow it.

**Before 0.1.0:** tests 1 and 2, which fit into one Subaru drive and one Volvo drive (test 2 can run on the Subaru's dongle just before its drive), then tell Claude the release is ready. Test 3 only if test 2 fails. Test 4 (vehicle data: listening, then asking) and test 5 are optional and not release blockers; test 4 on the Volvo only for now (owner, 2026-12-06), and on the Subaru not before its test 1 drive.

## 1. A drive in each car on the current `dev`

The Volvo's 12-04 to 12-06 card log covered the rest of this test (cellular, sleep and waking, the Wi-Fi search on arrival, the SD card, the log upload through Home Assistant; the GNSS restart showed on 12-01). Left:

- **The Subaru**, its dongle on the OBD port, the config up to date with the Volvo's: a drive with the check engine light and EyeSight watched at the start (the 11-27 light was most likely the car's own EVAP fault, P2404; a scan afterwards settles it). Look for every trip in Traccar with its start and stop where they happened, and the card log (fetched with "Request log upload" if the config has `sd-logs-upload.yaml`, or from the card).
- **The Volvo**, one drive on the current `dev` (most of its logged drives ran on 12-04's build).
- **"Request stay awake (timed)"** in the Volvo's integration, with the dongle asleep at home: at its next wake (open a door, or wait for the 6-hourly heartbeat) the card log should show "Standby: Home Assistant asked it to stay awake", the dongle's "Stay awake for 30min" switch on, and sleep 30 minutes later.

**Send back:** the card's log from each dongle, and anything Traccar or Home Assistant showed that looks wrong.

## 2. A new SIM's first registration, without a new SIM (was 7h)

Whether the normal firmware, LTE-M only by default, registers a never-registered SIM by itself (the G3 SIMs registered only under `bench-sim-setup.yaml`, LTE-M only). [examples/bench-sim-reset.yaml](https://github.com/raetha/esphome-freematics/blob/dev/examples/bench-sim-reset.yaml) makes a SIM look as if it had never registered: it clears the three files where the SIM keeps its last network (2G, packet and LTE location) to their "never updated" values, then powers the module off. The module may still remember recent cells on its own, so this is close to a new SIM, not the same.

1. At home (no coverage, so the module can't register again before the test), dongle on USB or in the car: paste `bench-sim-reset.yaml` over the config (set `name:` to the dongle's), install, and wait for "SIM reset done" (about two minutes). The summary shows each file before, after the reset and after a restart of the module; all three should say "(reset)" and "(still reset)".
2. Paste the normal config back and install it there, then unplug the dongle and plug it back in: a new SIM always comes with a power-on, which is what gives it the firmware's new-SIM wait.
3. Drive somewhere with good coverage, the card log on. On the Subaru's dongle, that drive can be test 1's.

**Look for in the card log:** the time from "Not connected yet since the last power-on" to "Cellular: PPP up" (about a minute on the bench), and the CSQ in the "Modem not attached yet" lines meanwhile: 99 means no cell found yet. Then the same for the other dongle if the first one registered quickly.

**Send back:** the bench config's log (or its summary) and the drive's card log.

## 3. A new SIM that won't register (was 7g; only if test 2 fails)

After a power-on the firmware gives the SIM up to 20 minutes for its first registration (`modem_new_sim_wait`), with no module restarts or sleep and LTE on beside Wi-Fi meanwhile. If a SIM doesn't register within a drive in good coverage: paste [examples/bench-sim-setup.yaml](https://github.com/raetha/esphome-freematics/blob/dev/examples/bench-sim-setup.yaml) over the config, install, and leave the car outside for up to 75 minutes. It reads the module and SIM (ICCID, IMSI, mode, bands, forbidden networks), sets the network modes and LTE-M bands you choose (by default the board package's: LTE-M only, every LTE-M band; `cell_mode`, `catm_mode` and `catm_bands` change it), clears the SIM's forbidden-network list, waits 20 minutes, then scans, tries AT&T, T-Mobile and Verizon by hand, then wider modes, and once registered restarts the module to time the next registration. Every command and answer is logged (`>>>` sent, `<<<` received), to `/sdcard/sim-setup.log` too, with a summary every minute at the end. The settings it ends with stay in the module until the normal config's next start sets the configured ones.

**Send back:** the log (the summary at least, and the first minute: the module and SIM details). The ICCID and IMSI are in it: blank them before posting it anywhere public. Then paste the normal config back.

## 4. Vehicle data on the Volvo (optional; testing, not in the examples)

Two packages, added under `packages:` in the Volvo's config (the Subaru's only after test 1's drive; neither is in the examples yet). On USB power `obd-read.yaml` asks nothing and says so once in the log.

Away from home, Home Assistant's "Read the OBD values" and "Listen to the OBD port" switches (in the integration, with `uplink-ha-webhook.yaml`) do the same as the buttons over cellular: each reaches the dongle with Home Assistant's answer to its next batch (the start of a trip, or up to `ha_send_interval` later), both only during a trip (a listen asked while parked waits for the next trip; on USB power the first listen was wasted before this, 2026-12-07). The results are in the card's log for later.

**4a. Listening, nothing sent:** add `- packages/obd-listen.yaml` and install. With the car parked and on (engine running or "ready"), the dongle on Wi-Fi, press "Listen to the OBD port" in Home Assistant and watch the log in Device Builder (or fetch the card's). The co-processor is set up (fixed 500 kbit/s, silent mode if it has it), listens for 60 s with GNSS readings paused, then is reset and the GNSS starts again. Look for "OBD: reply to ATCSM1" (`OK`, or `?` for no silent mode) and to `ATSP6` (or `ATSP7` once the car has answered on 29-bit IDs); "new CAN ID" lines while it listens; then "OBD listen: done, N frames from M CAN IDs" and a line per ID. Zero frames is a likely answer behind a gateway. **Volvo, 2026-12-06: done** (twice, 60 s each): 0 frames, only the co-processor's `OK` to `ATM1`; `ATCSM1` answered `?` (co-processor V1.4: no silent mode); nothing on the dash reported. Whether the car was on both times is to confirm. 2026-12-07, with `ATZ` first, the car on at 13.5 V: 0 frames again; expected behind the gateway.

**4b. Asking, once, parked:** add `- packages/obd-read.yaml` too, set `logger_level: DEBUG` for this test, install. With the car parked and its ignition on with the key in it (ready to drive; not a remote start from the app, which on 12-06 answered "NO DATA" to everything, `0100` included), press "Read the OBD values". Expect, about a second apart: "OBD: reading the car's values (13.x V)"; replies to `ATE0`, `ATSP6` (`OK`); on a 29-bit car "no answer on 11-bit IDs, 500 kbit/s; trying 29-bit IDs, 500 kbit/s", `ATSP7`, then "OBD: the car answers on 29-bit IDs, 500 kbit/s" (once per boot); "OBD: VIN ..." (after a power-on; a reflash isn't one, so the first press reads the VIN only if the dongle was unplugged and plugged back in, or has never read it); "the car answers fuel level yes/no, hybrid/EV battery ..., odometer ..." with the raw lists (once per car); then "check engine light off, 0 stored fault codes", "pending fault codes: none", "fuel level N %", "hybrid/EV battery N %", "odometer N km" for what the car has, and "OBD: values read". The new entities in Home Assistant show the same. A warning "no more requests until the next restart" means something answered with an error: send the log. Press it twice more a minute apart; nothing on the dash, and no new fault codes, is the result that matters. **Volvo, 2026-12-07:** twice with `ATZ` first, the car on at 13.5 V: `0902` and `0100` answered `NO DATA` on 11-bit IDs. The BlueDriver read it the same morning, finding the bus itself, and nothing showed on the dash (Pure mode and warnings fine). Next: install the build that finds the bus (`obd_protocol: auto`, the default) and press it again; expect the 29-bit line above.

**4c. Asking, during drives:** leave both packages in and drive as usual. A minute into each trip and every 5 minutes after, the same pass (without the VIN and lists) shows in the log at INFO. Check the dash, the car's own trip computer and fuel gauge against the entities, and scan the car afterwards if anything shows.

**Send back:** the logs of 4a and 4b from the button press to the summary, a card log of a drive for 4c, and whether the car showed anything at any point. To stop asking, take `obd-read.yaml` out and install.

## 5. ESPHome 2026.11.2 restarting a module whose SIM stays unready

Whether ESPHome's own restart for the SIM (esphome/esphome#23166, in 2026.11.2) and `modem_supervisor` work together on this board. The supervisor can't tell that restart from a refused connection, so the expected log has a second restart right after ESPHome's ([plan.md](plan.md) → "Adopting 2026.11.2", step 4). At home, no coverage needed: it's about the SIM, not the network, and uses no data.

1. On the test dongle, the normal config on the current `dev` built with ESPHome 2026.11.2, `logger_level: DEBUG` and `modem_test_lose_sim: "true"` in the substitutions. Install, then unplug it and plug it back in (the test acts after a power-on).
2. Leave it 10 minutes, then set `modem_test_lose_sim` back to `"false"` and install again.

**Look for:** "Restarting the module (first answer since a restart it may have stayed on through)" right after the power-on (the test's own restart), then "SIM not ready" warnings; about 60 s later "SIM not ready after 60 s; restarting the modem (AT+CFUN=1,1)", the modem's next sync, and whether "Restarting the module (stuck)" follows about a second later. If it does: whether the SIM comes back ready, or ESPHome restarts it again about 2 minutes later ("SIM not ready after 120 s") with no "stuck" restart after that one, and the SIM ready after it.

**Send back:** the log from the power-on (the card's, or Device Builder's if Wi-Fi is up).

## Done

Results in [plan.md](plan.md) → Log; each test's full steps are in this file's history (`git log -p docs/bench-tests.md`).

- Traccar reachable from outside, and answering the device over Wi-Fi (was 1, 2).
- The cellular module answering (was 3, with a probe config since removed: the module answers on the pins `hardware.md` gives), ESPHome's modem component on its own (3b) and bringing LTE up (4), everything over LTE (5).
- The SD card (6), drives (7), sleep while parked (7b), impact, temperature and motion (7d: seen in the cars' logs; the GNSS restart moves to test 1), downloading the log over Wi-Fi (7e; the download is gone, replaced by the upload in test 1).
- ESPHome's modem fixes: esphome/esphome#23163 and #23166 (passed on 2026-11-30, results on the pull request; both merged) (7f).
- The stock firmware for comparison (8) was never needed: the module answered.
- ESPHome's modem pressing the power key itself (was 5, run 1 on 2026-12-01; results on esphome/esphome#23697). Its run 2, a press too short to start the module so the switch-off hold runs, was left out: a 50 ms press still started this SIM7070G, and the board package doesn't use the option yet. The config is in this file's history.
- The GNSS restart (from test 1): fired indoors on 2026-12-01, and outdoors on 11-23 it brought a fix back. The log upload through Home Assistant (from test 1): the Volvo's logs came back that way on 12-06.
