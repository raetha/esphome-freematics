# Bench tests

One thing per test, in order: each one either passes or narrows down the next. For each, the config change, what to look for, and what to send back. Logs come from Device Builder over Wi-Fi (open the logs, wait two minutes, save them); where a test needs logs from away from Wi-Fi, the SD card holds them (test 6).

Results so far are in [plan.md](plan.md) → Log.

**Still to do before 0.1.0:** test 7f (the second modem fix, by Claude Code); test 7h (a new SIM's first registration, with a SIM made to look new); a drive in each car on the current `dev` (update the integration first): every trip in Traccar or Home Assistant, "Woke: …, the car is on" and the "Asleep … checks read …" line in the card's log, and on Emily's dongle a drive that ends with the USB power cut, whose stop should land a few minutes after parking, not at the next drive. Then tell Claude the release is ready.

The log is at INFO unless set otherwise: trips, sends, networks and sleep, with warnings. While testing, set `logger_level: DEBUG` in the device config's substitutions: the live log, the card's log and the co-processor's all follow it.

## 0. Bring the pasted config up to date

In Device Builder, edit the device and make these changes (everything else stays):

```yaml
ota:
  - platform: esphome
    encryption:                       # uses the API key; the OTA password secret can go

external_components:
  - source: github://raetha/esphome-freematics@dev
    refresh: 0s
    components: [freematics_link, icm426xx, trip_tracker, modem_supervisor, tracker_uplink, sd_card, file_queue, file_logger]
```

Under `packages: freematics: files:`, add these lines (commented out for now; later tests switch them on):

```yaml
      # - packages/sd-card.yaml
      # - packages/sd-traccar.yaml
      # - packages/sd-logs.yaml
```

Install. In the log's opening lines, check: `Co-processor version: 1.4`, a GNSS fix, `Reset Reason`.

## 1. Can Traccar be reached from outside?

No firmware involved. Traccar ignores devices it doesn't know, and Cloudflare's proxy (orange cloud) and Cloudflare Tunnel carry no UDP, so:

1. In Cloudflare, the name the dongle uses must be **DNS only** (grey cloud) and point at the home address. If the web interface needs the proxy, give the dongle its own DNS-only name, for example `traccar-udp.<domain>`, and put that in `traccar_host`.
2. From a computer on a phone's hotspot (outside the home network): `python3 scripts/traccar_check.py <traccar_host> test` (the script needs only Python 3).

**Pass:** "Traccar acknowledged 1 record(s)". **Send back:** the script's output, and whether the name was proxied.

## 2. Does the device get answers from Traccar over Wi-Fi?

The normal config, after test 1 passes (with the new `traccar_host` if it changed).

**Look for:** `Sent 1 records in ... bytes`, then within a second `Traccar acknowledged 1 records`. The opening log lines show `acknowledged since boot` and `Last answer from Traccar`. A `Reply that isn't the acknowledgement expected` warning means something answered, with its bytes in the line.

**Send back:** two minutes of log from boot. In Traccar, the device should show a position.

**If nothing answers**, check Traccar's **Settings → Protocols**: Teltonika on port 5027 with transport UDP or All (Traccar 6 keeps these in its database; the config file only sets them the first time). Then, to tell Traccar from the network, switch to the protocol the stock firmware used:

```yaml
  traccar_protocol: freematics
  traccar_port: "5170"
```

and look for `Traccar answered the login: the server is reachable`. From a computer, `python3 scripts/traccar_check.py <host> test --protocol freematics` does the same. Switch back once Teltonika answers: Freematics positions get no acknowledgement and use about four times the data.

## 3. Does the cellular module answer at all?

Paste [examples/bench-modem-probe.yaml](https://github.com/raetha/esphome-freematics/blob/dev/examples/bench-modem-probe.yaml) over the config (it uses the same name and secrets), install, and leave the logs open for three minutes. It presses the power key and sends `AT` the way Freematics' library does: tries 1 to 12 with a 200 ms press, 13 to 24 with 1 s, 25 to 36 with 1.5 s. Uses no cellular data.

**Look for:** lines starting `<<<` (the module talking) and "The module answered after N tries", followed by its answers to `ATI` (model), `AT+CPIN?` (SIM ready), `AT+CSQ` (signal), `AT+CPSI?` (network).

**Send back:** the whole log. Then paste the normal config back.

If nothing answers at all, the next step is hardware: run test 3 again with the dongle in the car (powered from the OBD port), and if still nothing, test 8.

## 3b. ESPHome's modem component on its own (done)

Done on 2026-11-20 with a bench config since removed: on its own ESPHome's modem component reached the module, which showed the two problems the board package now handles (the SIM left off after the APN is set, and a module that goes silent if the component talks to it while it boots). Test 4 covers the full config.

## 4. Does ESPHome's modem component bring LTE up?

Only after test 3 got answers. In the normal config (the car config from this repository, with test build 0.1.0-dev.16 or later), under `substitutions:` add:

```yaml
  lte_on_wifi: "true"           # LTE stays on beside Wi-Fi, so its logs reach Device Builder
```

Then two starts, with the logs open over Wi-Fi in Device Builder ("Wirelessly"; they reconnect a few seconds after a start):

1. Cold: unplug the dongle for 10 seconds and plug it back in.
2. Warm: install the same config again over Wi-Fi.

**Look for:** "Cellular: pressing PWRKEY", the modem component starting 8 s later, "Restarting the module (first answer since a restart it may have stayed on through)" at its first answer only after an update or a restart that kept the module on (not after plugging in or a wake), a second sync about 10 s later in that case, then `Cellular: PPP up`, after both starts. "holding PWRKEY 2.5 s" means the module didn't answer and is being switched off and on again. Traffic still goes over Wi-Fi (it's preferred whenever both are up), so this uses almost no cellular data.

**Send back:** both logs. Then remove the line.

## 5. Everything over LTE

After test 4. Take the device out of Wi-Fi range (or switch its Wi-Fi network off for a few minutes), with the SD card logging (test 6) so there's a log to read afterwards. After `lte_back_after` (30 s), LTE comes up and records go to Traccar over it.

**Look for:** new positions in Traccar while the device is off Wi-Fi. In the SD card's log: `Cellular: PPP up`, `Sent`, `Traccar acknowledged`.

**Send back:** `esphome.log` from the card, and Hologram's usage for the day.

## 6. The SD card

Needs a microSD card formatted FAT32 (any size; the files stay small), ideally a high-endurance one (docs/hardware.md → "The microSD card"). Switch the three package lines from test 0 on (remove the `#`):

```yaml
      - packages/sd-card.yaml
      - packages/sd-traccar.yaml
      - packages/sd-logs.yaml
```

**Look for** in the opening log lines: `SD card:` with the card's name and size; `File queue: ... Path: /sdcard/traccar.bin`; `Records kept on file until acknowledged (ready)`; `File logger: ... (open)`. Then restart the device (unplug it) while a record is waiting (right after a `Sent` line, before the acknowledgement): the next boot should log `records from before the restart to send`.

**Send back:** the opening log lines, and after a while, `esphome.log` from the card (the computer can read it directly).

## 7. A drive

With tests 2 to 6 passing: the dongle in the car on OBD power, with the SD packages on. Drive somewhere, park for a while, drive back.

**Look for:** in Traccar, the trip with its corners, a stop, heartbeats while parked; at home, LTE off once Wi-Fi is back. Afterwards, Hologram's usage (compare with [configurations.md](configurations.md): about 11.5 KB per hour of driving and 3.3 KB per 8 hours parked) and the card's log.

**Send back:** what Traccar showed, the data used, the card's log.

## 7b. Sleep while parked

With `packages/standby.yaml` uncommented in the car config, in the car (on USB power it sleeps once still for 10 minutes too; `standby_on_usb: "false"` keeps a bench device awake). Drive, park, and leave it: 3 minutes after stopping Traccar gets the stop record; 10 minutes after that the device logs "Standby: parked; sending what's waiting, then sleeping" and "Standby: sleeping", and goes quiet (the logs disconnect). Start the car: within a minute it wakes ("Woke: 14.x V, the car is on"), presses the modem's power key and tracks again. Left parked, it reports one record every 6 hours.

**Look for:** the standby lines in the SD card's log, including the motion sensor's "Model: ICM-42627" in the config dump at start and "Motion wake set (150 mg)" before sleeping; in Traccar, the 6-hourly records while parked and the first record of the next trip. To try motion wake: once it's asleep, open and close a door, or rock the car: within a minute the log says "Woke: ... the car moved".

**Send back:** the SD card's log after a night or a weekend, and the 12 V battery's behaviour if anything seems off. To update it while it sleeps, start the car (or unplug and plug it back in): it stays awake for 10 minutes.

## 7d. Impact, temperature and GNSS restart (on the bench)

On USB power with the logs open, after updating (the trips now come from the board package's trip tracker, so check a short drive still makes one trip in each server).

- **Impact**: set `impact_threshold: 1.5g` for the test, then give the dongle a sharp knock on the desk (not a drop). The log says "Impact: x.x g" and "Impact of x.x g: reporting it now"; in Home Assistant the Impact event fires with the peak, in Traccar the record has `io247`. A plain shake or turning the dongle over shouldn't count. Set it back to `4g` afterwards.
- **Temperature**: the Temperature sensor in Home Assistant (or `io72` in Traccar) after the next heartbeat; roughly the room's, a few degrees warmer.
- **GNSS restart**: indoors without a fix, every 10 minutes the log says "No GNSS fix for 10 min: switching the GNSS off and on again"; outdoors the fix comes back as before.
- **Motion**: "Moved" in the log when the dongle is handled, and nothing at start-up.

**Send back:** the log around the knock, and the peaks of a few knocks and of a normal drive's bumps, to choose the threshold.

## 7e. Downloading the log over Wi-Fi

Add `packages/sd-logs-download.yaml` (after `sd-logs.yaml`) and `sd_log_password: !secret <car>_log_password` to the device config, with the password in your secrets.

- While the dongle is awake on Wi-Fi, open `http://freematics-eli.local/log` in a browser: it asks for the username (`logs`) and password, then downloads the log. `/log.1` is the file before it (404 until the log has rotated once). The log says "Sent /sdcard/esphome.log over HTTP (N bytes)".
- In Home Assistant, turn on the dongle's "Stay awake" switch: it stays awake on USB or in a parked car past the usual 10 minutes, and the switch turns itself off after 30 minutes (the log says "Standby: staying awake").
- Queued update: with the dongle asleep, install to it from Device Builder ("Update queued"). After the next wake on Wi-Fi (move or tap it, or wait for a heartbeat) the update installs; the log says "Standby: an update is under way; not sleeping until it ends", and the dongle doesn't sleep in the middle of it.

**Send back:** how long a 1 MB log takes to download, and whether the dongle kept logging during it.

## 7f. The upstream modem fixes (on the bench)

esphome/esphome#23163 (a SIM7070's SIM powered up with `AT+CFUN=1` when it stays unready at CFUN=4) is merged for ESPHome 2026.12. #23166 (restart a module whose SIM stays unready) passed this bench test on 2026-11-25, then ESPHome's reviewer changed it (a resync before the restart, a 10 s wait after it, a restart when SIM queries keep timing out, a log line when a restart is refused), so it gets tested again. Claude Code does it on your computer with the dongle on USB, using ESPHome's own `hardware-test` skill (in ESPHome's checkout), and runs the same flow on ESPHome's `dev` as the control. Nobody touches the SIM: restarted with `AT+CFUN=1,1` a few seconds after a PWRKEY press has started it, the module reports the SIM missing until its next restart, as on the drive that lost it.

1. The dongle on USB at the desk, not in a car. Claude Code installed ([quickstart](https://docs.claude.com/en/docs/claude-code/quickstart)).
2. In a terminal:

   ```
   git clone https://github.com/raetha/esphome.git esphome-pr-test
   cd esphome-pr-test
   git checkout modem-sim-restart
   python3 -m venv venv && source venv/bin/activate && pip install -e .
   claude
   ```

3. Paste this prompt, then approve its commands as it asks, and unplug and replug the dongle when it asks:

   ```
   Use the hardware-test skill to test PR esphome/esphome#23166 (this checkout, branch modem-sim-restart) on a Freematics ONE+ Model B connected over USB. Build from this checkout; the control is the same flow on upstream dev at the PR's merge base, with a different name:.

   Board: ESP32 (esp32dev, 16 MB flash, ESP-IDF). SIM7070G modem: model SIM7070, rx_pin GPIO35, tx_pin GPIO2, 115200 baud, APN hologram, enable_on_boot: false, reboot_timeout: 0s. It is powered on by a PWRKEY pulse on GPIO27: drive it high for 200 ms, wait, and repeat until the module answers, then modem.enable. Reference for the board: https://github.com/raetha/esphome-freematics/blob/dev/packages/freematics-oneplus-b.yaml and docs/hardware.md there. logger level DEBUG. Never drive GPIO12, and never send anything to the vehicle-bus co-processor on GPIO13/14 (it isn't needed for this test).

   Reproduce the fault without touching the SIM: a few seconds after the PWRKEY press starts the module, send AT+CFUN=1,1 once (in an on_sync automation, guarded by a global so it happens only once per boot). Restarted while reading its SIM, the module reports the SIM missing (+CPIN: NOT INSERTED or SIM failure) until its next restart. Run each build at least twice from a full power cycle of the dongle (ask me to unplug and replug it), for 10 minutes each.

   Show for each run: whether and when the PR restarted the module, the wait after the restart, whether the SIM became READY and the modem attached and got an IP, and what dev did with the same fault. Keep cellular data to a minimum: no traffic beyond attaching.

   Ask me for Wi-Fi credentials and put them in a secrets.yaml in a scratch directory outside the checkout. Commit nothing and post nothing: write the results comment in the skill's format to a file and show it to me.
   ```

**Send back:** the results comment the session writes, to check before posting it on the pull request.

## 7c. Listening to the OBD port (vehicle data, step one)

Not part of any configuration. With the car parked and on (or ignition on), paste [examples/bench-obd-listen.yaml](https://github.com/raetha/esphome-freematics/blob/dev/examples/bench-obd-listen.yaml) over the config, install, and watch the logs: 30 s after it starts, it sets the co-processor up (fixed 500 kbit/s, silent mode if supported), listens for 60 s, stops, and resets the co-processor. Nothing is sent to the car.

**Look for:** the co-processor's answers to `ATCSM1` (`OK` or `?`) and `ATSP6`, then any lines starting `<<<` while listening, and "done, N lines received while listening". Any dash message on the car during or after the test.

**Send back:** the whole log, and whether the car showed anything. Then paste the normal config back.

## 7g. A new SIM that won't register (only if the firmware's own wait fails)

After a power-on the firmware gives the SIM up to 20 minutes for its first registration (`modem_new_sim_wait`), with no module restarts or sleep and LTE on beside Wi-Fi meanwhile; whether that's enough for a brand-new SIM is untested (the G3 SIMs never registered under the firmware before it, and registered at once under this bench config). If a SIM doesn't register within a drive in good coverage: paste [examples/bench-sim-setup.yaml](https://github.com/raetha/esphome-freematics/blob/dev/examples/bench-sim-setup.yaml) over the config, install, and leave the car outside for up to 75 minutes. It reads the module and SIM (ICCID, IMSI, mode, bands, forbidden networks), sets the network modes and LTE-M bands you choose (by default the board package's: LTE-M only, every LTE-M band; `cell_mode`, `catm_mode` and `catm_bands` change it), clears the SIM's forbidden-network list, waits 20 minutes, then scans, tries AT&T, T-Mobile and Verizon by hand, then wider modes, and once registered restarts the module to time the next registration. Every command and answer is logged (`>>>` sent, `<<<` received), to `/sdcard/sim-setup.log` too, with a summary every minute at the end. The settings it ends with stay in the module until the normal config's next start sets the configured ones.

**Send back:** the log (the summary at least, and the first minute: the module and SIM details). The ICCID and IMSI are in it: blank them before posting it anywhere public. Then paste the normal config back.

## 7h. A new SIM's first registration, without a new SIM

Whether the normal firmware, now LTE-M only by default, registers a never-registered SIM by itself (the G3 SIMs registered only under `bench-sim-setup.yaml`, LTE-M only). [examples/bench-sim-reset.yaml](https://github.com/raetha/esphome-freematics/blob/dev/examples/bench-sim-reset.yaml) makes a SIM look as if it had never registered: it clears the three files where the SIM keeps its last network (2G, packet and LTE location) to their "never updated" values, then powers the module off. The module may still remember recent cells on its own, so this is close to a new SIM, not the same.

1. At home (no coverage, so the module can't register again before the test), dongle on USB or in the car: paste `bench-sim-reset.yaml` over the config (set `name:` to the dongle's), install, and wait for "SIM reset done" (about two minutes). The summary shows each file before, after the reset and after a restart of the module; all three should say "(reset)" and "(still reset)".
2. Paste the normal config back and install it there, then unplug the dongle and plug it back in: a new SIM always comes with a power-on, which is what gives it the firmware's new-SIM wait.
3. Drive somewhere with good coverage, the card log on.

**Look for in the card log:** "Sending the module's settings" once after the install (then `AT+CNMP=38`, `AT+CMNB=1` and `AT+CBANDCFG` answered `OK`), then the time from "Not connected yet since the last power-on" to "Cellular: PPP up" (about a minute on the bench), and the CSQ in the "Modem not attached yet" lines meanwhile: 99 means no cell found yet. Then the same for the other dongle if the first one registered quickly.

**Send back:** the bench config's log (or its summary) and the drive's card log.

## 8. The stock firmware, for comparison (optional)

If the cellular module never answers in test 3: plug a computer into the other dongle (still on the stock firmware), open a serial monitor at 115200 baud, and power it up. The first lines show `TYPE:` (the co-processor version), `GNSS:` and the cellular module's start. That shows whether the same hardware's cellular works on that power, and how the stock firmware starts it.

**Send back:** the first minute of that log.
