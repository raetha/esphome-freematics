# Bench tests

What's left to test on the hardware, in order. Each test has the config change, what to look for, and what to send back. When a test passes, its result goes in [plan.md](plan.md) → Log and the test comes out of this file; the finished ones are listed at the end.

Logs come from Device Builder over Wi-Fi (open the logs, wait two minutes, save them), or from the SD card for anything away from Wi-Fi (`sd-logs.yaml`; with `sd-logs-upload.yaml`, the integration's "Request log upload" switch fetches it over Wi-Fi). The log is at INFO unless set otherwise: trips, sends, networks and sleep, with warnings. While testing, set `logger_level: DEBUG` in the device config's substitutions: the live log, the card's log and the co-processor's all follow it.

**Before 0.1.0:** tests 1 and 2, then tell Claude the release is ready. Test 3 only if test 2 fails; test 4 is for after the release. Test 5 passed on 2026-12-01; its run 2 is left over (below). Test 6 is quick, at home, whenever the test dongle is free.

## 1. A drive in each car on the current `dev`

First bring each car's config up to date: in Device Builder, add `modem_supervisor` to the `components:` list under `external_components` (the examples list `[freematics_link, icm426xx, trip_tracker, modem_supervisor, tracker_uplink, sd_card, file_queue, file_logger]`), and update the Home Assistant integration to its newest test build. Install, then drive as usual for a day or two, card log on.

**Look for:**

- Every trip in Traccar or Home Assistant, with its start and stop where they happened.
- In the card's log, the cellular module: its first answer, "Sending the module's settings" at each start (then `AT+CNMP=38`, `AT+CMNB=1` and `AT+CBANDCFG` answered `OK`), "Not connected yet since the last power-on" once after the update (the new-SIM flag is new too), then `Cellular: PPP up`; no repeating "dropped; the previous one is not sent yet".
- Sleep and waking: "Woke: …, the car is on" and the "Asleep … checks read …" line.
- The GNSS restart, not seen in a log yet: awake somewhere without a fix (a garage, or the bench indoors) for over 10 minutes, "No GNSS fix for 10 min: switching the GNSS off and on again", and outdoors the fix coming back.
- The SD card: no `file_queue` or `file_logger` errors; after a stretch without coverage, the records it kept going out once the connection is back.
- On the Subaru's dongle, back on its OBD port (both dongles are on their cars' OBD ports now; USB power only for bench tests): a drive on the current `dev`, with the check engine light and EyeSight watched at the start (the 11-27 light was most likely the car's own EVAP fault, P2404; a scan afterwards settles it), then the card log.
- The requests, installed over the air the first time (no bench boot: the delayed update is part of the test). Add `- packages/sd-logs-upload.yaml` under `packages:` (and drop `sd-logs-download.yaml` and its `sd_log_*` settings), update the integration, and install. Then, with the dongle asleep at home, turn on the integration's "Request log upload": at its next wake (open a door, or wait for the 6-hourly heartbeat) the card log should show "Home Assistant asks: L", "Uploading the log to Home Assistant over Wi-Fi", "Log upload done" a few minutes later, and no "Standby: sleeping" until then; Home Assistant should show a "log uploaded" notification whose links download both files, and the switch should be off. Then "Request stay awake (timed)": "Standby: Home Assistant asked it to stay awake", the dongle's "Stay awake for 30min" switch on, and sleep 30 minutes later.

**Send back:** the card's log from each dongle, and anything Traccar or Home Assistant showed that looks wrong.

## 2. A new SIM's first registration, without a new SIM (was 7h)

Whether the normal firmware, LTE-M only by default, registers a never-registered SIM by itself (the G3 SIMs registered only under `bench-sim-setup.yaml`, LTE-M only). [examples/bench-sim-reset.yaml](https://github.com/raetha/esphome-freematics/blob/dev/examples/bench-sim-reset.yaml) makes a SIM look as if it had never registered: it clears the three files where the SIM keeps its last network (2G, packet and LTE location) to their "never updated" values, then powers the module off. The module may still remember recent cells on its own, so this is close to a new SIM, not the same.

1. At home (no coverage, so the module can't register again before the test), dongle on USB or in the car: paste `bench-sim-reset.yaml` over the config (set `name:` to the dongle's), install, and wait for "SIM reset done" (about two minutes). The summary shows each file before, after the reset and after a restart of the module; all three should say "(reset)" and "(still reset)".
2. Paste the normal config back and install it there, then unplug the dongle and plug it back in: a new SIM always comes with a power-on, which is what gives it the firmware's new-SIM wait.
3. Drive somewhere with good coverage, the card log on.

**Look for in the card log:** the time from "Not connected yet since the last power-on" to "Cellular: PPP up" (about a minute on the bench), and the CSQ in the "Modem not attached yet" lines meanwhile: 99 means no cell found yet. Then the same for the other dongle if the first one registered quickly.

**Send back:** the bench config's log (or its summary) and the drive's card log.

## 3. A new SIM that won't register (was 7g; only if test 2 fails)

After a power-on the firmware gives the SIM up to 20 minutes for its first registration (`modem_new_sim_wait`), with no module restarts or sleep and LTE on beside Wi-Fi meanwhile. If a SIM doesn't register within a drive in good coverage: paste [examples/bench-sim-setup.yaml](https://github.com/raetha/esphome-freematics/blob/dev/examples/bench-sim-setup.yaml) over the config, install, and leave the car outside for up to 75 minutes. It reads the module and SIM (ICCID, IMSI, mode, bands, forbidden networks), sets the network modes and LTE-M bands you choose (by default the board package's: LTE-M only, every LTE-M band; `cell_mode`, `catm_mode` and `catm_bands` change it), clears the SIM's forbidden-network list, waits 20 minutes, then scans, tries AT&T, T-Mobile and Verizon by hand, then wider modes, and once registered restarts the module to time the next registration. Every command and answer is logged (`>>>` sent, `<<<` received), to `/sdcard/sim-setup.log` too, with a summary every minute at the end. The settings it ends with stay in the module until the normal config's next start sets the configured ones.

**Send back:** the log (the summary at least, and the first minute: the module and SIM details). The ICCID and IMSI are in it: blank them before posting it anywhere public. Then paste the normal config back.

## 4. Listening to the OBD port (was 7c; vehicle data, step one, after 0.1.0)

Not part of any configuration. With the car parked and on (or ignition on), paste [examples/bench-obd-listen.yaml](https://github.com/raetha/esphome-freematics/blob/dev/examples/bench-obd-listen.yaml) over the config, install, and watch the logs: 30 s after it starts, it sets the co-processor up (fixed 500 kbit/s, silent mode if supported), listens for 60 s, stops, and resets the co-processor. Nothing is sent to the car.

**Look for:** the co-processor's answers to `ATCSM1` (`OK` or `?`) and `ATSP6`, then any lines starting `<<<` while listening, and "done, N lines received while listening". Any dash message on the car during or after the test.

**Send back:** the whole log, and whether the car showed anything. Then paste the normal config back.

## 5. ESPHome's modem pressing the power key itself (before the pull request)

The power key option built on the owner's ESPHome fork ([docs/esphome-requests/01-power-key.md](https://github.com/raetha/esphome-freematics/blob/dev/docs/esphome-requests/01-power-key.md)): ESPHome's own modem component presses PWRKEY, instead of the board package's script. The defaults under test are the SIM7070's from SIMCom's guide: a 1 s press (the board package uses 200 ms), a 2 s hold to switch off, 5 s before anything is sent (the board package waits 8 s). At home, with no coverage, it uses no data. It builds from the fork's `modem-power-key-bench` branch: the pull request's modem component (ESPHome's `dev`, so with #23163 and #23166) plus one bench-only commit that lets it build on ESPHome 2026.11.1, whose logging helper needs an argument `dev`'s doesn't.

The config runs the test by itself and logs each boot to the microSD card from early on (the logger starts before Wi-Fi and the modem): `power-key-1s.log` for the first run, `power-key-50ms.log` for the second. Nothing needs Wi-Fi or Home Assistant. Each step starts with a "Bench step …" log line:

1. 30 s after a power-on, the modem starts with the module switched off: expect "Pressing the power key (1000 ms); waiting 5000 ms for the modem to boot" once, then the module answering and its SIM checks. If it instead stays silent until "holding the power key 2000 ms to switch it off", the 5 s wait was too short for this module.
2. 3 minutes later it restarts the ESP32. The module keeps its power, so it should answer with no press at all.
3. 90 s after that it switches the module off (`AT+CPOWD=1`, answered `NORMAL POWER DOWN`): expect a press after the next probe pass, then the module answering again.

Then "Bench test done". Two runs:

- **Run 1:** paste the config over the test dongle's (set `name:` to the dongle's), install, then unplug the dongle and plug it back in (the test starts only after a power-on), and leave it powered for 10 minutes.
- **Run 2,** the hold that switches a hung module off. On 2026-12-01 a 50 ms press still started this SIM7070G, so the hold went untested; optional, with `10ms` (the shortest the option takes) instead: set `bench_switch_on_time: 10ms`, install, unplug and plug it back in, and leave it powered for 5 minutes. A 50 ms press doesn't start this module, so step 1 should show two presses with no answer (the second 10 s after its probe pass, the third 20 s after), then "holding the power key 2000 ms to switch it off" (which starts a module that is off), then the module answering. Steps 2 and 3 can run on or be cut short.

**Send back:** `power-key-1s.log` and `power-key-50ms.log` from the card. Then paste the normal config back.

```yaml
# Bench test 5: ESPHome's modem pressing the power key itself. Install, then unplug the dongle and plug it back in:
# it runs every step by itself and logs "Bench step ..." before each one, to the microSD card from early in each boot
# (power-key-1s.log, or power-key-50ms.log for the second run).
substitutions:
  name: freematics-test
  # 1s: the SIM7070's own press. 50ms (the second run): too short to start it, so the third press's 2 s hold does
  bench_switch_on_time: 1s

esphome:
  name: ${name}
  on_boot:
    priority: -100
    then:
      - if:
          condition:
            lambda: return esp_reset_reason() == ESP_RST_POWERON;
          then:
            - script.execute: bench_after_power_on
          else:
            - if:
                condition:
                  lambda: return id(bench_step) == 1;
                then:
                  - script.execute: bench_after_restart
                else:
                  - logger.log: "Bench: not started by a power-on; unplug the dongle and plug it back in to run the test"
                  - modem.enable: cell

esp32:
  board: esp32dev
  flash_size: 16MB
  framework:
    type: esp-idf

external_components:
  - source: github://raetha/esphome@modem-power-key-bench
    refresh: 0s
    components: [modem]
  - source: github://raetha/esphome-freematics@dev
    refresh: 0s
    components: [sd_card, file_logger]

spi:
  id: sd_bus
  clk_pin: GPIO18
  mosi_pin: GPIO23
  miso_pin: GPIO19

sd_card:
  id: sd
  spi_id: sd_bus
  cs_pin: GPIO5

file_logger:
  path: /sdcard/power-key-${bench_switch_on_time}.log
  level: DEBUG
  max_size: 1MB

logger:
  level: DEBUG

wifi:
  networks:
    - ssid: !secret wifi_ssid
      password: !secret wifi_password
  power_save_mode: none

# Optional: Device Builder's log view, when the dongle is on Wi-Fi; nothing here needs Home Assistant
api:
  encryption:
    key: !secret freematics_api_key
  reboot_timeout: 0s

ota:
  - platform: esphome

modem:
  id: cell
  model: SIM7070
  apn: hologram
  rx_pin: GPIO35
  tx_pin: GPIO2
  power_key:
    pin: GPIO27
    switch_on_time: ${bench_switch_on_time}
  reboot_timeout: 0s
  # Started by the bench script, 30 s after boot
  enable_on_boot: false

globals:
  - id: bench_step
    type: int
    restore_value: true
    initial_value: "0"

script:
  - id: bench_after_power_on
    then:
      - lambda: |-
          id(bench_step) = 0;
          global_preferences->sync();
      - delay: 30s
      - logger.log: "Bench step 1 of 3: the module starts switched off; expect a power key press, then its answer"
      - modem.enable: cell
      - delay: 180s
      - logger.log: "Bench step 2 of 3: restarting the ESP32; the module stays on, so expect no press"
      - lambda: |-
          id(bench_step) = 1;
          global_preferences->sync();
          App.safe_reboot();
  - id: bench_after_restart
    then:
      - lambda: |-
          id(bench_step) = 2;
          global_preferences->sync();
      - delay: 30s
      - modem.enable: cell
      - delay: 60s
      - logger.log: "Bench step 3 of 3: switching the module off (AT+CPOWD=1); expect a press, then its answer"
      - modem.send_at:
          id: cell
          command: "AT+CPOWD=1"
      - delay: 180s
      - logger.log: "Bench test done: send the log from the install to here"
```

## 6. ESPHome 2026.11.2 restarting a module whose SIM stays unready

Whether ESPHome's own restart for the SIM (esphome/esphome#23166, in 2026.11.2) and `modem_supervisor` work together on this board. The supervisor can't tell that restart from a refused connection, so the expected log has a second restart right after ESPHome's ([plan.md](plan.md) → "Adopting 2026.11.2", step 4). At home, no coverage needed: it's about the SIM, not the network, and uses no data.

1. On the test dongle, the normal config on the current `dev` built with ESPHome 2026.11.2, `logger_level: DEBUG` and `modem_test_lose_sim: "true"` in the substitutions. Install, then unplug it and plug it back in (the test acts after a power-on).
2. Leave it 10 minutes, then set `modem_test_lose_sim` back to `"false"` and install again.

**Look for:** "Restarting the module (first answer since a restart it may have stayed on through)" right after the power-on (the test's own restart), then "SIM not ready" warnings; about 60 s later "SIM not ready after 60 s; restarting the modem (AT+CFUN=1,1)", the modem's next sync, and whether "Restarting the module (stuck)" follows about a second later. If it does: whether the SIM comes back ready, or ESPHome restarts it again about 2 minutes later ("SIM not ready after 120 s") with no "stuck" restart after that one, and the SIM ready after it.

**Send back:** the log from the power-on (the card's, or Device Builder's if Wi-Fi is up).

## Done

Results in [plan.md](plan.md) → Log; each test's full steps are in this file's history (`git log -p docs/bench-tests.md`).

- Traccar reachable from outside, and answering the device over Wi-Fi (was 1, 2).
- The cellular module answering (was 3, with `examples/bench-modem-probe.yaml`, still there for a module that doesn't), ESPHome's modem component on its own (3b) and bringing LTE up (4), everything over LTE (5).
- The SD card (6), drives (7), sleep while parked (7b), impact, temperature and motion (7d: seen in the cars' logs; the GNSS restart moves to test 1), downloading the log over Wi-Fi (7e; the download is gone, replaced by the upload in test 1).
- ESPHome's modem fixes: esphome/esphome#23163 and #23166 (passed on 2026-11-30, results on the pull request; both merged) (7f).
- The stock firmware for comparison (8) was never needed: the module answered.
