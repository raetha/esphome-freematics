# Vehicle data: listening and asking

**Where it stands (2026-12-31):** `obd-read.yaml` reads both cars' values with standard read-only requests, and each trip's stop carries them to both servers ("Asking" below). On the Volvo it also listens to what the car broadcasts, which gives the VIN, time, odometer and more without asking ("What the Volvo's port carries"): an earlier try (12-07 and 12-08) heard nothing and listening was removed, then a scan tool beside the dongle showed on 12-23 that the port does carry frames. One open question is the Volvo's brief ESC warning when the first request comes while moving off ("Volvo's own warning"; the test under way is in [bench-tests.md](bench-tests.md)). What follows from here to the Volvo's section is the research from before anything was built.

The research below came first, done before any code because nothing was to be sent to the vehicle bus. It found that the one listening mode the co-processor offers can't be shown to be silent (a CAN node that isn't silent does put bits on the bus), which led to the owner's decision (2026-12-06) to allow standard read-only requests instead, as an option users turn on: by default the dongle still sends nothing to the car.

## What the co-processor offers

The CAN and K-line transceivers sit behind the STM32 co-processor, whose firmware is closed. Freematics' library (`FreematicsOBD.cpp`) drives it with ELM327-style commands:

| Command | Library function | What it does |
| --- | --- | --- |
| `ATZ`, `ATE0`, `ATH0`... | `COBD::init()` | Reset and set up the co-processor's OBD side (local) |
| `ATSP <n>` | `COBD::init(protocol)` | Pick the protocol and bit rate (local, until something is sent) |
| `ATCF <id>`, `ATCM <mask>` | `setHeaderFilter()`, `setHeaderMask()` | Which CAN IDs to pass on (local) |
| `ATM1` / `ATM0` | `COBD::sniff()` | Start and stop "sniffing": every matching frame comes back as a line of hex |
| `ATSH <id>` | `setCANID()` | Header for frames it sends: **transmits** with the next request |
| PID requests (`010D`...), `sendCANMessage()` | `readPID()` etc. | **Transmit** |

`COBD::init()` without a fixed protocol leaves the search to the co-processor and sends a PID request (speed); the telelogger repeats it on every pass while the car doesn't answer. Passive listening fixes the protocol with `ATSP` and never asks; asking finds it its own way ("Which bus", below).

## Why `ATM1` isn't enough on its own

A CAN controller in its normal mode is an active node even when it never sends a frame of its own:

- It **acknowledges** every frame it receives correctly (a dominant bit in the ACK slot). Harmless on a healthy bus, but it is a transmission.
- At the **wrong bit rate** it sees every frame as an error and sends **error frames**, which corrupt other nodes' traffic and can raise fault codes and dash warnings. Picking the bit rate by trial on a live bus is exactly how a "listening" device upsets a car.

Listen-only (silent, bus-monitoring) mode avoids both: the controller receives but drives no bit at all. The STM32F103's bxCAN has such a mode, and ELM327 v1.4b and later expose it as `AT CSM1`, but Freematics doesn't document whether its firmware uses it for `ATM1` or accepts `ATCSM`. Until that's known, sniffing doesn't meet the rule.

## Would there be anything to hear?

Probably little on these two cars. Many recent cars connect the OBD port's CAN pins only to a gateway that answers diagnostic requests and passes no broadcast traffic; Volvo's central gateway module works that way, and newer Subarus have a security gateway on the diagnostic port. A silent listener there hears nothing until something asks, and asking is what's ruled out. This needs checking on each car, which itself needs a silent listener.

## What listening would need

1. **Confirm a silent mode**: ask Freematics whether the co-processor's `ATM1` sniffing runs the CAN controller in silent (listen-only) mode, or whether `ATCSM1` is supported. This is the owner's call to make.
2. **Know each car's OBD CAN bit rate** (almost always 500 kbit/s, 11-bit IDs, for 2008-and-later cars) and fix it with `ATSP 6`, never auto-detect.
3. Only then a bench probe: `ATSP 6`, `ATCSM1` if supported, `ATM1`, log what arrives for a few minutes with the engine running, `ATM0`.

Meanwhile the battery voltage (the ESP32's own ADC) is vehicle data that needs no bus at all, and a voltage above about 13.2 V is a good sign the engine is running.

## The owner's Volvo (2023 XC60 Recharge, plug-in hybrid)

The owner's wish list (2026-11-20): the device tracker first, then VIN, fuel level, the hybrid battery's charge, and as much of what Volvo's cloud integration in Home Assistant shows as the car gives directly, without upsetting the bus. A listening test is allowed if it's careful.

What's realistic, in order:

1. **Listen** (`packages/obd-listen.yaml`, since 2026-12-06: a button that listens on demand, added to the normal config; it was a bench file replacing the config before): one minute with the bus fixed to 500 kbit/s, 11-bit IDs (`ATSP6`, no detection), silent mode tried (`ATCSM1`), car parked and on. Expected: little or nothing behind Volvo's gateway. If frames do arrive, they can be decoded without ever sending.
2. **Ask with standard OBD-II requests**, only if the owner decides to allow sending (not built): while the car is on (12 V at 13.2 V or more) and only at the start and end of a trip, one request at a time, a second apart, to the engine controller's physical address rather than the broadcast one. Once, the supported-PID lists (`0100`, `0120`... `01A0`); then VIN (`0902`), fuel level (`012F`), hybrid battery remaining (`015B`, if supported), odometer (`01A6`, if supported). The stock firmware asked every second while driving and detected the protocol on the live bus, the likely causes of its dash alerts.
3. **Volvo's own data** (doors, locks, windows, tyre pressures, charging state, service) uses manufacturer diagnostic identifiers that aren't publicly documented, and newer Volvos secure some of them: out of reach for now. The cloud integration stays the source for those.

## What the Volvo's port carries (heard beside the BlueDriver, 2026-12-23)

Four minutes of listening through an OBD splitter while the owner's BlueDriver ran every scan it has, the car parked, then started about 123 s in. About 3 lines in 10 came damaged: the bench file's reader took 50 bytes a loop, too slow for the bus (fixed since). So a missing request or answer below may only be lost.

**The BlueDriver's requests heard are all standard ones,** sent to every module at once (`18DB33F1`): 01 (values), 02 (freeze frame), 03, 07 and 0A (codes), 06 (test results) and 09 02 (the VIN). It repeats 03, 07 and 0A several times over. No manufacturer request (UDS `19`, `22`) and no request to a single module, other than the "go on" of a long answer. A scan on 11-bit IDs may not have been heard on this setting.

**At least eight modules answer** on `18DAF1xx`, where our dongle has only ever logged two (`10` and `11`):

| Module | Answers heard | Notes |
| --- | --- | --- |
| `10` | everything | The engine's: the VIN, all the values below, the test results |
| `11`, `14`, `30` | 01, 02, 03, 07, 0A | Values: status and module voltage (`0142`) only |
| `CA` | 01, 02, 03, 07, 0A | Also lists hybrid battery remaining (`015B`) |
| `CB` | 01, 02, 03, 07, 0A | **Keeps the U0100**: `03` answers `43 01 C1 00` every time, `0101` one stored code with the light off (from one damaged line); none pending, none permanent; it has a freeze frame |
| `18`, `2A` | 01 01, 03, 07, 0A | Not heard answering the supported lists |

So the U0100 needs no manufacturer request: a plain `03` reads it, and our dongle sends that already but doesn't get module `CB`'s answer. In this capture `10` answered among the last, so it isn't that the co-processor stops after two answers; a filter in the co-processor that passes only the first addresses is the likely cause, not proven. Tested 2026-12-23 (`examples/bench-obd-modules.yaml`): `ATCF` and `ATCM` are accepted (`OK`) and change nothing for requests, still `10` and `11` only, so it looked as if only Freematics could widen it (but see the second run of 2026-12-24, below) ([freematics-question.md](freematics-question.md)). If they do, our side needs work too: `ObdMessages` holds 4 answers and the receive buffer 256 characters, and values must then come from module `10` only (six modules answer `0142`, two list `015B`; today the first answer is taken).

**The engine module's values** (from its supported lists): 01 03-07 0B-11 13 15 16 1C 1F 21 2E 2F 30 31 33 34 3C 41-47 49 4A 4C 51 54 56 59 5B 5E 62 63 8E 9A 9D 9E A6. Of "More standard values" below it has readiness (`0101`), distance and warm-ups since codes were cleared (`0131`, `0130`), distance with the light on (`0121`), outside temperature (`0146`), barometric pressure (`0133`), coolant temperature (`0105`), run time (`011F`), fuel rate (`015E`), fuel type (`0151`) and hybrid system data (`019A`); not oil temperature, total engine run time, or times since clearing or with the light on. The same test read `0146` as 3 °C and `019A` as `0F 03 5D 60 00 5F`: by the standard's scaling, to be confirmed, 373.5 V and 9.5 A for the hybrid battery. The co-processor stopped answering twice in it, without even "NO DATA": `03` after the filters were opened (`ATZ` brought it back), and `011F` and `015E` after the two-part answer to `019A`. Read that day: 5,481 km since codes were cleared, 298 km driven with the light on, every emissions test complete.

**The car's own broadcasts** (`1FFF....`, no request needed). The earlier listens (12-06 to 12-08) heard "0 frames" at least partly through our own fault: their parser took ELM327's lines of hex, and this co-processor prints `$MON,<4 ID bytes>,<length>,<data>`.

| ID | What it carries | How sure |
| --- | --- | --- |
| `1FFF0300` | The VIN, in three parts (first byte 1 to 3) | Certain: matches the `0902` answer |
| `1FFF0155` | UTC time: byte 3 hours, 4 minutes, 6 seconds. Bytes 0 and 1: the heading in hundredths of a degree, 0 when standing still. The date too: the low half of byte 2 the month, byte 5 the day less one, byte 7 the year less 1950 | Certain: the time within half a second for the whole drive; the heading agrees with the position's movement (within 5° most of the time) |
| `1FFF0120` | Odometer in km: the low 17 bits or more of bytes 0 to 2. Byte 4: speed in mph; bytes 5 and 6 minus `C000`: speed in 1/256 m/s | Certain: 102,044 km is the 63,407 miles on the dash that day (the owner); on the drive home the speed adds up to 24.9 km and the odometer went up 25 |
| `1FFF014B` | Bytes 0 to 3: a count of tenths of a second, 3.7 years' worth | Certain that it counts; that it's since the car was built is a guess |
| `1FFF0154` | The position: longitude in bytes 0 to 3 (the top bit is a flag), latitude in 4 to 7; one unit of latitude is about 0.032 m | Certain: its movement matches the speed (within 6 %) and the heading |
| `1FFF0148` | The hybrid battery's charge in tenths of a percent, the dash's own figure: the low 10 bits of bytes 5 and 6 | Certain: 100.0 % and 56.7 % at the two ends of the 2026-12-24 drive, the dash about 100 % and 56 % (the owner). `015B` answers another scale: 85 % while this said 92 % |
| `1FFF0090` | Bytes 2 and 3: 0 with the engine off, otherwise something like its speed | Certain for on and off: on 2026-12-24 it came on at 09:19:17 and 09:23:06 and went off at 09:21:33 and 09:25:11, the minutes the owner chose AWD and Power, then Hybrid and Pure. The scale is unknown (about 2,400 idling warm) |
| `1FFF00B0` | Byte 1 is `80` while the bus is awake | Not the lock, as first guessed: locking on 2026-12-24 didn't change byte 0 |
| `1FFF0144`, `0200`, `0205`, `0075`, `0220`, `0130`, `00A0`, `0140` | Change while driving | Not decoded; `00A0` only comes to life with the engine |

**The broadcasts tell the car is on, and off.** Fifteen of the eighteen IDs only come while the car is on. On the drive home of 2026-12-23 (listening only, nothing asked) they began at 17:20:01, 39 s before the car moved, and stopped at 17:49:41, 37 s after it last did. The other three (`1FFF00B0`, `0148`, `014B`) came before the start and went on at full rate for the 52 minutes until the dongle was unplugged, so they say nothing about on or off. The car was charging all that time (the owner). **Not charging, the port goes quiet, listener or not** (2026-12-24): switched off at 09:42:38, locked about 09:44, the last of the three stopped at 09:46:54, came back for 48 s at 09:49, and then nothing until the car was unlocked at 10:18, with the listening dongle plugged in all along.

**The co-processor sends requests of its own** (two dongles on the splitter, 2026-12-24: one reading as usual, one listening). From our first request to the reset at the trip's end, `0100` went out to every module whenever 1.5 s passed without a request: 493 of the 573 requests heard in 13 minutes, a few of them our own set-up, and all eight modules answered each one. No BlueDriver capture shows anything like it, and nothing in Freematics' library mentions it. It's the clearest difference from a scan tool found so far, so a candidate for the ESC warnings, but no more than that: this drive had it for 13 minutes, in every drive mode, without a warning. The reset at a trip's end does stop it. Nothing gentler has been tried.

**Our requests as the car sees them:** 8 bytes, filled up with `00`; ours goes out about 0.6 s after the co-processor's own; the "go on" for a long answer is `30 00 04`, to module `10` only. The bus set-up sent `0100` twice within 80 ms at the start, and two modules answered `7F 01 21` (busy). All eight modules' answers were on the port each time, `CB`'s U0100 among them, while the reading dongle's co-processor passed on two (all eight once since: the second run, below).

**The listener misprints a byte now and then:** `27` or `34` in place of another (`41`, `80`, `01`), in about 130 of the 21,982 lines logged. Four "requests" for service `27` in that log are such misprints: every module answered them as the `0100` they were. So one odd line proves nothing, and anything built on listening must see a value twice.

**Not in the broadcasts:** outside temperature and fuel level (searched for on the 2026-12-24 drive, the dash going from 43 to 54 °F). `0146` answered 12 to 13 °C, in step with the dash's 54 °F at the end.

**No warning on that drive,** 30 minutes with the co-processor listening all along and no request sent. That fits requests being the trigger but doesn't show it: most drives with requests are quiet too.

**Why this heard what earlier builds didn't** (the same hardware). The normal build never listens (`ATM1`): it asks, and then the co-processor hands over only the answers to its own request, and of those only modules `10` and `11`. Listening, it hands over everything on the port, the answers of all eight modules to the BlueDriver included. The listens of 12-06 to 12-08 did use `ATM1`, but never set the filter, and without `ATCF` and `ATCM` this co-processor hands over nothing at all (10 s of silence on a busy port, then 180 frames a second once both were set to 0; 2026-12-24). They also began on 11-bit IDs, with a parser that threw away every `$MON` line.

**Listening and asking on one co-processor** (`bench-listen-and-ask.yaml` beside a listener, parked, 2026-12-24; its first run):

- Set to one ID, the filter hands over that ID alone (71 frames of `1FFF0120` in 5 s), so listening needn't flood the serial line.
- Switching is quick: `ATM0`, `ATGPS` and `ATM1` are each answered within 20 ms, and frames come again at once. `ATGPS` and `ATRV` are answered with listening on too, though no frames were coming in then.
- A request sent while listening reaches the car, and all eight modules answered it, but the co-processor says `NO DATA` and hands over none of the answers. So this doesn't bring module `CB`'s U0100 either (`43 01 C1` on the port both times).
- A request sent while listening isn't followed by the co-processor's own `0100`: none in the 5 and 7 s after the two sent that way. After one sent with listening off they come, listening or not (second run, below).
- **Asking with the filter wide open silences it.** `03` after `ATCF 0`, `ATCM 0` and `ATM0` got no answer (the modules did answer), nor did anything after it, `ATZ` included. The same `03` did the same on 2026-12-23, when `ATZ` still brought it back. So the filter goes back to answers only before a request, and a co-processor that stops answering needs its reset pin.

**The second run, on the evening drive of 2026-12-24** (`bench_while_driving`, parts 1 to 3, the other dongle listening):

- **Listening, the GNSS position and the voltage all work at once.** With all 17 broadcasts coming in, about 187 frames a second, `ATGPS` was answered in 14 to 21 ms and `ATRV` in 19 ms, and the frames went on without a gap. No request was on the bus in all that time.
- **One request starts the co-processor's own, and listening doesn't stop them.** After the first `0101` it sent `0100` every 1.5 s, with `ATM1` on too, until its reset. (The 5 and 7 s without any in the first run followed requests sent with listening already on.) Its reset ended them each time; `ATZ`, `ATSP` and `ATPC` (parts 4 to 6) weren't tried, and aren't needed for that.
- **Switching back and forth without a reset loses answers.** `0101`, the first request, brought all eight modules' answers. `03` and `012F`, after a round of listening, got `NO DATA`, though the other dongle heard the car answer both.
- **All eight modules' answers reached our own dongle once:** to that first `0101`, `CB`'s among them (`06 41 01 01 04 00 00`: one stored code, the U0100). It's the only time; every other request brought modules `10` and `11` only. What was different: a fresh reset without `ATZ`, and the filter for answers (`ATCF 18DAF100`, `ATCM 1FFFFF00`) set after a round of listening and before any request, so before the co-processor's own `0100`s began. So `03` sent that way, as the first request after a reset, may bring `CB`'s codes. Not tried yet.

**Three more drives with one dongle reading and one listening** (2026-12-24 evening and 2026-12-25 morning): 1,220 of the 1,353 requests heard were the co-processor's own `0100`, about 38 a minute against six of ours. They also went on after the car was switched off, until the trip ended: 4 minutes on the 24th, 11 on the 25th, with the car charging and no module answering. Since then the co-processor is reset as soon as the car says it's off.

**Listening and asking in the firmware** (`obd-read.yaml` with a car's file, built 2026-12-25, not yet driven; the owner: everything the car gives, as long as it's without trouble). `obd_ask: "false"` leaves listening only.

- **Heard:** the odometer, the battery's charge, the VIN, the car's own speed, and whether it's on. What a car broadcasts is data, not code: a file per car in `packages/cars/` gives the bus, a broadcast that comes only while the car is on, and for each value the ID, bytes, mask, scale and the largest step between two in a row. The VIN's broadcast is taken as the Volvo has it: the part first (1 to 3), then 7, 7 and 3 characters.
- A value counts once the next one agrees with it, and a part of the VIN once heard twice the same (the misprints above). A 0 is taken only as a speed: the Volvo sends 0 % for a second or two as its modules wake. Replayed through three recorded drives, the odometer never went back or jumped and the charge followed the dash.
- The car is off once that broadcast has been silent for 10 s. The co-processor is reset five minutes after the last movement felt, so it isn't on the bus while the car is parked, and a door opening starts it listening again. 15 GNSS reads in a row without an answer reset it too.
- **Asked:** fuel level, outside temperature, the check engine light and the car's own voltage, every 10 minutes (a car without a file: everything, every 2 minutes). Listening stops with a reset, the requests go out as before, and another reset ends the co-processor's own `0100`s: 14 in the simulation for a trip's first two readings, against 38 a minute before.
- **Fault codes from every module:** `03`, `07` and `0A` once a trip, after its first reading (`03` again when the count changes), each as the first request after a reset: `ATE0`, `ATH1`, `ATSP`, `ATCF 0`, `ATCM 0`, `ATM1`, 5 s of listening, `ATM0`, the filter for answers (`18DAF100`/`1FFFFF00`, or `7E8`/`7F8` on 11-bit IDs), then the request. The log has a line for each module's answer. About 27 s in all, with GNSS on for most of it. If none answers, the next reading asks the usual way, and the next trip tries again. Seen to work once, with `0101`, on the Volvo; never tried on the Subaru.
- The sequence runs on the host against a simulated co-processor and car (`tests/test_link_sim.py`), which knows only what the logs showed.

**No line was damaged.** The 2,044 lines counted so on the drive are whole frames joined in one line, as the co-processor prints them when the bus is busy (some cut by our own 127-character buffer). The bench file splits them since. Part of the BlueDriver capture's "damaged" lines may be the same.

A log of these carries the VIN and probably the position: never publish one.

## Asking: standard OBD-II requests (built 2026-12-06, testing on the Volvo)

**Which bus (2026-12-07).** With `ATZ` added, the Volvo still answered `NO DATA` to `0902` and `0100` on 11-bit IDs, the car on at 13.5 V. Freematics' telelogger never fixes a protocol (`COBD::init()` detects it), so it never said which bus this car uses. A forum report on Volvo's SPA cars (XC60 from 2018) has their diagnostics on 29-bit IDs (functional address `0x1FFF`-style, where the V40 used 11-bit `7DF`); ISO 15765-4 allows either at 500 kbit/s. The owner's BlueDriver read the Volvo the same morning without being told its year or bus, so it finds the bus itself; the owner asked for the same ("as long as we don't flood the bus"). How it's done: `obd_protocol: auto` (the default) asks `0100` once on 11-bit IDs and, if nothing answers, once on 29-bit IDs, both at 500 kbit/s, the formats ISO 15765-4 gives every car since 2008 in the US; the first to answer is used, and the next boot asks it first (kept in flash with the car's lists), so most times it's one request. It runs on the first reading after each boot (a wake may be in another car), at the same moments as any reading (a trip or the button), at most two requests. Not the co-processor's own search (`ATSP0`, which the stock firmware used: it tries every protocol in turn, the older K-line ones and 250 kbit/s included), and never 250 kbit/s unless set: at the wrong bit rate a request is noise to every module, which flag errors on their bus, where an 11-bit request on a 29-bit car (or the reverse) is a valid frame they ignore. `obd_protocol` can still be set: `can_11bit_500k`, `can_29bit_500k`, `can_11bit_250k`, `can_29bit_250k` (for a car the search can't find). Listening uses the bus last found (11-bit before any) and never asks. The listen hearing nothing is expected either way: the port sits behind Volvo's gateway.

**Volvo's own warning.** Volvo's Technical Journal TJ 36559 (2024-05, on NHTSA's site) tells US and Canadian dealers that a third-party device on the diagnostic port, an insurance dongle or a GPS tracker named as examples, can cause warning lights and chimes or the check engine light, ESC and anti-skid warnings, and a lost or missing Pure (electric) drive mode, with a `BCM2-U029600` fault code, on its plug-in hybrids (types 246 and 256, H6 PHEV) from model year 2022. The owner's car is a 2023 XC60 Recharge. It gives no mechanism, and doesn't separate listening from asking; the dongle draws power and sits on the bus either way. Whatever shows on the dash during test 4 is the answer for this car. Volvo repeated the warning in 2026 for more serious symptoms: a propulsion warning or the reduced-power ("turtle") light, with `P06B800` in the inverter module (TJ 37725 and 37738, NHTSA MC-11029177 and MC-11032669). Its workshop bulletin for these cars (SMB 00-337, also there) has no warning against generic scan tools, whatever a forum says.

**It happens on the owner's car (settled 2026-12-23).** Three warnings, each at the moment of our requests, and a fourth on 12-24 or 12-25, its time not noted, about 2 to 4 minutes after the car was started or the dongles plugged in (the owner); our first request goes out 3 minutes after the car comes on, so it fits too:

| When (ET) | What the dash did | What the dongle was sending |
| --- | --- | --- |
| 12-18, about 10:19 | "Lost ESC communication", briefly | The trip's first reading, from 10:19:50 |
| 12-20, 17:08 | ESC warning flashed, Pure to Hybrid | The trip's first reading, 17:07:52 to 17:08:09 |
| 12-23, 16:01 | ESC Off warning flashed, Pure to Hybrid; **parked on flat ground** | `bench-obd-modules.yaml`'s requests, about 3 to 4 minutes after power-up |
| 12-24, 17:56 | Not known; **the gas engine started** (raw log of the second dongle) | The bench test's first request, `0101`, at 17:56:42: engine off 0.6 s before it, running 4.5 s after |
| 12-25, 08:17 | Not known, the same (perhaps the fourth warning above) | A stop's check, the first request of that start, `010D`, at 08:17:27: engine off 0.5 s before it, running 4.5 s after, for about 90 s |
| 12-26, 13:09 | ESC Off warning, a second or two | The first reading after the car was started: 13:09:19 (started 13:04:51) |
| 12-26, 17:55 | ESC Off warning, a second or two | The first reading after the car was started, 17:55:07 to 17:55:37 (`0142` to `0A`) |
| 12-28, 16:35 | ESC Off warning, Pure to Hybrid | The first reading after the car was started (about 16:25:10), 16:35:09 to 16:35:41; the gas engine first heard running at 16:35:22 |
| 12-29, 17:51 | ESC warning, Pure to Hybrid; back in Pure at 17:54, nothing more | One `0100` on its own, the first request of that start, 17:51:54; the gas engine running at 17:51:56 |

**2026-12-26, a day of listening and short bursts of asking:** 21 bursts in about four hours of driving, two warnings. Only three of the 21 were the first after the car was started (11:20:27, 13:09:19, 17:55:07), and the warnings came with two of those (the third may have gone unseen: a warning lasts a second, and what else tells is the car leaving Pure for Hybrid, which it may have been in already); the other 18, most of them on the motorway, brought none. So the co-processor's own `0100`s aren't the cause (they're gone), and it looks like something about the first minutes after a start. Two readings of that are left: the first request after a start does it, or the car does it by itself 3 to 4 minutes after a start with the dongle merely plugged in, and our first request happens to go out then. Every warning whose time is known came with our first request after a start, whenever that was, which speaks for the first. The owner's idea: a request reaches something that isn't up until the gas engine has first run. The engine's own computer isn't it: on 2026-12-24, parked with the engine off, module `10` answered the first request like the other seven. Whether the engine had run before each warning isn't known, so the log says since 2026-12-27 when it starts and stops (`1FFF0090`). `obd_settle` tells them apart: at `"600"`, a warning that moves to 10 minutes after a start is the request's, and one that stays at 3 to 4 is not.

**2026-12-27, the first day with `obd_settle: "600"`** (firmware `99159d2`): four drives, no warning seen, and Pure never lost with battery left (the owner; a warning may have gone unseen). ET:

| Car on | Gas engine first runs | First request | Later |
| --- | --- | --- | --- |
| about 13:33 to 13:41, 5 km | Never | None | |
| 14:08 to 14:29, 33 km | 14:17:03 | 14:18:52, 10 min 35 s after | 14:28:51 |
| 17:46 to 18:15, 30 km | 17:53:44 | 17:55:48, 10 min after | 18:05:46 |
| 19:12 to 19:20, 5 km | 19:14:17 | None | |

No drive had a warning seen at 3 to 4 minutes, when nothing was being sent, which speaks against the car doing it by itself. Two first requests without one say little yet (one of three brought none on 12-26). And both went out about two minutes after the gas engine first ran, so they don't separate "wait longer" from the owner's idea, "wait for the engine". What would: a drive of more than 10 minutes on a full battery, the engine never running, so the first request comes before it has. The engine started before the requests both times, so they didn't start it.

**2026-12-28: what differs between a start with a warning and one without** (`0598e17`, `obd_settle: "600"`). Three drives in Pure, each long enough for a first request, 10 minutes after the start: 09:20:28 and 15:23:29 ET brought nothing, 16:35:09 the warning. The engine hadn't run before any of them, so neither waiting 10 minutes nor "the engine hasn't run yet" is the answer. A drop out of Pure shows in the broadcasts as the engine starting, if it wasn't already in use. Compared over every log since 12-18:

- **Not the requests:** the day's three first readings had the same commands in the same order, a second apart at most, with the same answers. Nor the voltage, the hybrid battery's charge, the time parked before, the network, or which modules answered.
- **The very first request, not a later one:** in the two raw captures (12-24 and 12-25 above) the engine started within 4.5 s of it (the most the log can tell, as a broadcast is logged every 5 s at most). Or the co-processor's reset and set-up just before it. No later request of the same start has ever brought a warning, though one with the engine already in use wouldn't show.
- **Perhaps the speed:** parked, backing up, twice just moved off, and at about 19 (12-28 16:35) and 22 km/h with an engine start or a warning; 29 (12-28 15:23), 53, 63, 74 and 76 km/h (12-28 09:20) without. 12-28's are from the positions either side in Traccar (the owner). On 12-26 (11:20 and 13:09) it isn't known.
- **Perhaps slowing down on regeneration** (the owner's idea: he drives in B, one pedal). 12-28 16:35 was slowing by about 1.6 km/h a second, the two quiet ones by about 0.7. On 12-25 08:17 the car had just braked from 54 to 21 km/h, with `1FFF0130` (probably the drive torque, negative while slowing) back from -998 to about 0 at the request. But 12-23 was parked and 12-24 17:56 backing up with that value positive, so it can't be all of it either. The test build logs the speed every second for 5 s before the opening request.
- **Perhaps which request is first:** every one since 12-20 began with something other than `0100`, which ISO 15765-4 has a scan tool begin with, and the five starts that began with `0100` with the engine's state telling something were quiet. It wasn't dropped on purpose: `obd_protocol: auto` asks it once a boot, to find the bus, so later starts of the same boot never had it; and since 12-25 (`bd63969`) the Volvo's file names the bus, so it's never asked. But 12-18's began with `0100` (a minute after a wake with the car on), and six starts without it were quiet too, so it can't be all of it.

Few cases, so both are guesses to test: `packages/bench-obd-opening.yaml` ([bench-tests.md](bench-tests.md), test 3) sends a single `0100` first, on its own, a minute before the reading, and the log now has the speed, battery and engine before each. If neither holds, what's left is inside the co-processor, whose firmware is closed.

**2026-12-29: one `0100` is enough, and it looks like the speed** (`0ceef4c`, `packages/bench-obd-opening.yaml`, `obd_settle` back at 180). Every start's opening request since the build went in (ET):

| Opening `0100` | Speed over the 5 s before it | Hybrid battery | What came |
| --- | --- | --- | --- |
| 12-28, 17:45:12 | 69 to 70 km/h, steady | 16 % | Nothing (the engine first ran 10 minutes later, on the motorway) |
| 12-29, 09:11:17 | 45 to 62 km/h, accelerating | 77 % | Nothing |
| 12-29, 17:30:45 | 0 km/h, standing | 48 % | Nothing |
| 12-29, 17:51:54 | 0 to 15 km/h, moving off, 19 two seconds later | 40 % | The warning; the engine running within 2 s |

- **`0100` first doesn't prevent it.** A single standard request does it, so it isn't the set-up of a reading, `ATZ`, the co-processor's own repeats or the requests that follow. The reset before it probably isn't it either: the engine was still off through 5 s of listening after it (more below).
- **Regeneration isn't needed:** the car was accelerating.
- **Speed is what's left.** Every warning (or engine start at a first request) whose speed is known came below 25 km/h: 12-24, 12-25, 12-28, 12-29, and 12-23 parked; 12-20 and 12-26 17:55 came within seconds of moving off, so very likely too. 12-18 and 12-26 13:09 are not known. No first request at 29 km/h or more has brought one, in seven captured, logged or looked up. Below 25 isn't enough by itself: 17:30 on 12-29 stood still and was quiet. A few cases, and why speed would matter isn't known.
- Later requests at low speed bring nothing (17 km/h at 09:22 on 12-29): it's still only the first of a start.
- At the warning module `11` was the only one that gave no answer, where it said busy (`7F 01 21`) at the three quiet ones. It did answer at the 12-24 event, so this may be chance.

**Is it the co-processor's reset?** (the owner's question, 2026-12-29.) A reset by its pin isn't needed: at the 12-20 warning the last one was over 4 hours earlier, and at 12-25's engine start 43 minutes, before the car was started. `ATZ`, a reset of its OBD side by command, went out within a second of the request both times, but not on 12-29. So each time its bus side had been set up afresh just before its first request. In the raw captures of 12-24 and 12-25 nothing unknown is on the port before the request, no other sender or ID, and the first frame out is the request, sent twice 80 to 100 ms apart. Those can't show errors on the bus, and no capture has a reset by the pin with the car on right before a first request. Resets later in a start, 41 with no request in the next 20 s from 12-26 to 12-29, brought nothing. But a start's first reset has always had a request within 10 s, so a slow effect of it, or one of the first transmission after it, isn't ruled out.

So the package then did the two apart: the reset at any speed, then at least a minute later, without another reset, the `0100` once the car does 40 km/h (`opening_speed`), checked again just before it goes out ([bench-tests.md](bench-tests.md), test 3).

**2026-12-30 to 2027-01-01: eight starts with a first request, no warning** (the owner, and the engine never ran within minutes of one; it ran on one drive only, 9 minutes later with the battery nearly empty). Speeds are at the opening request (ET):

| Build | First requests | Resets with nothing asked after them |
| --- | --- | --- |
| `4b8aa6a` (the reset and the request 7 s apart, both from 40 km/h) | 12-30 08:44 (80 km/h), 17:45 (45 km/h) | 12-30 17:39 twice and 17:41, slowed below 40 before the request (30 to 38 km/h) |
| `ea2771a` (the reset at any speed, the request at least a minute later from 40 km/h) | 12-31 09:54 (83), 10:11 (72), 16:13 (79), 17:21 (52); 01-01 11:36 (56), 13:50 (60) | One each, and 01-01 12:45 standing, the car switched off 5 s later |

- **The reset alone brought nothing** in those ten, two of them while moving off: 0 to 19 km/h on 12-31 at 10:10, as at the 12-29 warning, and 18 to 27 at 16:11. So the reset by itself is unlikely to be it.
- **Speed explains all of it, the settling time isn't needed for it:** first requests at 29 km/h or more are now 15 of 15 quiet, 9 of them within seconds of the co-processor's set-up. That a settled co-processor may ask at low speed without a warning hasn't been tried: every one since 12-29 waited for 40 km/h.
- **So that's next** (2027-01-02, the owner's idea that the time to settle is the fix): the package now waits the same minute or more after the reset, then sends the `0100` only at 5 to 20 km/h (`opening_speed`, `opening_below`).

The third rules out the explanations left open before: no wheel slipped, and the car had been on for 3 minutes, so waiting that long doesn't prevent it. Most readings bring nothing (nine trips on 12-20, one warning). The BlueDriver asking the same questions has never been seen to cause one. So the questions themselves are unlikely to be it; how the co-processor puts them on the bus (its set-up with `ATZ` and `ATSP7`, timing, how it fills or acknowledges frames) is what's left, and its firmware is closed. The owner's decision (2026-12-23): he keeps using and testing it (it's rare, and Pure can be chosen again almost at once), with a documented warning for Volvos (`obd-read.yaml`, the examples and the changelog). Each new one is noted here with its time.

The owner's decision (2026-12-06): start reading vehicle data for real, the Volvo first (if anything goes wrong, it's his car), with requests if listening hears nothing, limited to standard OBD-II values (not manufacturer-specific) that can go to a tracking server or the Home Assistant integration. His examples: fuel level, odometer, battery level, and engine fault codes as a scan tool like BlueDriver reads them, which has never upset either car.

**Why a scan tool doesn't upset the car and the stock firmware may have.** A scan tool sends the same standard requests this would: the OBD-II diagnostic protocol exists for them, and emissions inspections use it on every car. What the stock firmware did differently: it detected the protocol on every start (`COBD::init()` sends requests until something answers, which on a CAN car can mean requests at the wrong protocol or bit rate first), it started from power-up, while the car's modules were waking or the engine cranking, and it asked about 5 values every second for the whole drive. None of that is proven to be the cause (the firmware is closed, and the Subaru's 11-27 light came with nothing but `ATI` and `ATGPSON` sent), but each is avoidable.

**The rules it would follow:**

- The bus set (`obd_protocol`) or found with one `0100` on each 500 kbit/s format (above); requests to the standard functional address (`7DF`, or `18DB33F1` on 29-bit IDs, which the co-processor picks with the protocol), as scan tools send them, one at a time, waiting for the answer or 1 s, at least 2 s apart, and none until the 12 V has said the car is on for 3 minutes (a brief ESC warning on the Volvo, 2026-12-18, came when the first request went a minute or two after the car was switched on).
- Only during a trip (`trip_tracker` has seen the car move), starting a minute after the trip began; never parked, off or about to sleep, so no request wakes a sleeping car. And only once the 12 V has reached `standby_voltage` (13.2 V, the car's 12 V system charging) at some point in the trip (2026-12-14), so a car towed or pushed while off is tracked but never asked: its modules may be asleep, and a request could wake them. A first 13.2 V check, at the moment of each request, was taken out on 2026-12-06: the dongle read the Volvo running at 12.6 to 13.3 V, but that was before its reading was corrected (it read 0.85 V low); corrected, the Volvo reads 13.4 to 14.3 V while it drives (2026-12-14), and the check now needs only one reading that high in the whole trip. A plug-in hybrid charging while off stays above 13.2 V, but doesn't move, so it's never on a trip. Below 9 V the dongle is on USB, with no car to ask.
- First the supported-PID lists (`0100`, `0120`, ... until a list says no more), once per car, kept in flash: nothing unsupported is ever asked for.
- A Volvo's own fault codes were built 2026-12-15 to 2026-12-17 (UDS ReadDTCInformation, `19 02 FF`, read-only, by VIN; per module on `ATSHDAxxF1`; a survey button over VIDA's module addresses) and taken out of `dev` for the first release (the owner, 2026-12-17): no Volvo module answered on any address the co-processor could set (the functional address, 8-bit module addresses with `ATCP18`; the 4-byte `ATSH` form is refused). The code is kept on the `try/volvo-modules` branch until the BlueDriver, heard through an OBD splitter (bench test 2), shows how a scan tool reaches the modules (heard 2026-12-23: with standard requests, above).
- A reading a minute while moving (`obd_read_interval`, 5 minutes until 2026-12-15, when the owner asked for a stop's values to come from its last minute of driving): five or six single-frame requests a minute of ours (the co-processor adds about 35 of its own, found 2026-12-24, above), against the stock firmware's several a second. A car that answers a check with 0 for its fuel or battery, or with under 6 V for its own module voltage (the Volvo answers 0.19 V while it charges), is taken as switched off and nothing of that reading is kept; driving on again (GPS at 20 km/h or more) after a short stop with the car switched off asks it again.
- Off the bus between trips: when a trip ends, or the car says it's switched off before that (since 2026-12-25), a co-processor that set up its OBD side that trip is reset (after every reading since later that day), so while the car is parked, charging included, the dongle isn't a working node on the bus, which would acknowledge every frame. Added 2026-12-15 while the Volvo's U0100 (lost communication with the engine module) was being traced: the code set with the car parked and charging, when the dongle sent no requests but its co-processor still held the trip's bus set-up. The GNSS restarts with the reset, within seconds.
- Read-only modes only: 01 (current values), 03, 07 and 0A (stored, pending and permanent fault codes; 0A added 2026-12-15, when the owner's scan tool showed the Volvo's U0100 as permanent too), 09 (VIN). Never mode 04 (clearing codes) or anything that writes; like `freematics_link`'s commands, the requests would be a fixed list with no way to send other text.
- Optional for good, even after testing: off unless `packages/obd-read.yaml` is added (commented out in the examples since 2026-12-08; tested on the Volvo, bench tests 4a and 4b, 12-06 to 12-08), with a "Read the OBD values" button for one pass before anything automatic.
- Never on USB power (12 V below the board's `usb_voltage`, 9 V): no car would answer, so nothing is sent and nothing logged but one line saying why.
- Any error answer, or none within 3 s, stops all requests for the rest of that trip (until the dongle restarted, before 2026-12-11; the owner wanted other cars covered: a car that answers an error once switched off would otherwise lose its readings on the next drive if the dongle didn't sleep in between).

**When values are read and when they're sent are separate.** The owner (2026-12-06): what goes out, and when (trip start, stop, the parked heartbeat), depends on the value and whether anyone can use it while the car moves; nobody should be looking at Traccar or Home Assistant while driving. A trip's stop is declared 3 minutes after the car stopped, usually with the car already off, so a value can't be asked for then. So the dongle reads at a slow pace during a trip (a minute in, then every few minutes), keeps the latest, and sends it with the records that already go out: the trip start, the stop and heartbeats while parked. Cellular data barely changes (a few bytes per record that carries them), and the bus sees a request every few minutes at most. The start record goes out before the first reading, so it carries the last trip's values, or the values come with the next record after the first reading.

| Value | Request | Read | Sent with | Notes |
| --- | --- | --- | --- | --- |
| Fuel level, % | `012F` | a minute into a trip, then every minute while moving | start, stop, heartbeat | Universal |
| Odometer, km | `01A6` | a minute into a trip | stop, heartbeat | Only cars that list it (a recent PID); otherwise none |
| 12 V battery | none: `ATRV` | already | already | The co-processor reads it; no request |
| Outside temperature, °C | `0146` | with each reading | stop | Built 2026-12-23 (the owner asked), where the car lists it: compact extra 24 to Home Assistant, FMB id 73 (`temp2`) to Traccar. An answer of -40 °C (byte 0) is a car switched off, not a reading |
| Hybrid/EV battery remaining, % | `015B` | as fuel | start, stop, heartbeat | The standard names it "hybrid/EV battery pack remaining life": a plug-in's or an EV's charge, where the car lists it (the Volvo: to see). Full EVs needn't meet the emissions OBD-II rules, so many answer few standard values or none (their charge is in manufacturer data); those that list `015B` work as they are |
| Check engine light and fault count | `0101` | a minute into a trip, then every minute while moving | start and stop, at once when it changes | |
| Fault codes | `03`, `07`, `0A` | permanent (only the car clears them, once it has seen the fault gone) and pending once a trip, at its first reading; stored (confirmed, usually with the check engine light) at each trip's first reading and whenever the count isn't 0, the fault count then at least the codes read; once a start when the car has stored codes, `0101` and `03` also with headers on (`ATH1`), logged with each answering module's CAN ID (from 2026-12-18 only then: every start before) (a module that keeps a code may not answer the status request: the Volvo's U0100, 2026-12-13, was read by BlueDriver's `03` while both modules answering `0101` counted none); pending (seen in the current or last drive cycle, not yet confirmed: an early warning) once a trip, at its first reading, since no count says whether asking is worth it | both on the stop record, to Home Assistant only (Traccar needs codec 8E for text); pending go even when empty, so Home Assistant clears them | Text such as P2404 |
| VIN | `0902` | the first reading after each power-on | the integration's device information | Moving a dongle to another car takes unplugging it, so a power-on asks again; a new VIN (or none) means the supported-PID lists are read again. A wake from sleep doesn't ask |

**Where they go (built 2026-12-07).** Each trip's stop carries the newest values read: fuel level, hybrid/EV battery, odometer, check engine light and fault count to both servers (Traccar: codec 8's FMB ids 89, 57, 87 and 30, named when the device's model is FMB003), and to Home Assistant also the stored codes (when the count isn't 0) and the VIN (with the identity, again when it changes). The codes and VIN need codec 8E's variable-length values to reach Traccar, so they don't. The ESPHome sensors are internal, for the trip tracker and the log. Before that: For the first test only: ESPHome entities (fuel level, hybrid/EV battery, odometer, fault count, check engine light, fault codes, pending fault codes, VIN), which Home Assistant shows through the native API only while the dongle is on Wi-Fi. They go once the records carry the values (the owner, 2026-12-06: values go through the integration or the tracking server, plan.md → Decisions). Next, in the records: Home Assistant's integration, through the compact format's extras block (the tagged block that already carries temperature, signal and impacts with starts, stops and heartbeats, which readers skip when they don't know a tag; the wire format is a contract between the two repositories) and sensors for them there, the VIN as the device's information; a fault-code change could fire an event for an automation. A tracking server: Teltonika codec 8 IO elements, which Traccar names for some ids (fuel, odometer, fault counts); which ids, and whether GH3000 records can carry them, gets checked against Traccar's decoder before anything is built.

**Order:** the requests on the Volvo, parked and on, with a "Read the OBD values" button for one logged pass (the button was removed on 2026-12-08: readings come with every trip, and a parked car may answer with zeros); then automatic on the Volvo's drives; the Subaru only after its plug-in drive has settled the 11-27 light. The co-processor's answer format is ELM327's as far as Freematics' library shows; the first test's DEBUG log (each raw answer) confirms it, and the parser (`obd_parse.h`, host-tested) adapts if it differs.

## Ignition from OBD: staying awake and whole trips (designed 2026-12-06; set aside 2026-12-08)

The owner (2026-12-06): the dongle shouldn't doze at a long light, in a jam, in construction or idling in a drive-through, but keep GNSS and cellular up; and a trip should run from engine start to engine stop (his trips split today: on 12-05 a drive ended after a stop of just over 3 minutes near home and the next began 24 s later, 0.6 km on). Voltage can't tell whether the Volvo is on (12.6 to 13.3 V while on, above 13.2 V while charging off) and RPM can't either (0 while the hybrid drives on its battery); a car answering standard requests can: it answers whenever its ignition is on, engine running or not.

**Not listening:** a listen each minute while stopped (any frame: on; none: off) would have done the same without asking, but the Volvo's port carried nothing in two listens, `ATZ` or not, and listening was removed (12-08).

**The signal: the car answers.** Once a trip is under way, the dongle asks a cheap request whenever the car has been below moving speed for a minute, and every minute after while it stays below: `0101` (the check engine status it reads anyway). An answer means the ignition is on. The first unanswered request means it's off: the dongle stops asking until a trip starts again. So a parked car is asked once at most, right after it's switched off, while its own modules are still awake; that one request is the only exception to "never ask a parked car" (the owner's go, 2026-12-06).

**Sleep (`standby.yaml`):** while the car answers, it counts as on whatever its voltage: parked time doesn't add up, so the dongle doesn't sleep. After the first silence, the usual rule (still and off for `standby_after`). Without the OBD package, or on USB, nothing changes.

**Trips (`trip_tracker`):** with the OBD package, a trip under way doesn't stop while the car answers, however long it stands; it stops at the first silence (the ignition off), dated then, not 3 minutes later. A dongle without answers (USB, no package, a car that doesn't answer) keeps today's rule, improved as in [plan.md](plan.md) → Decisions → "Trips". Starting stays as it is (GNSS and motion), since nothing is asked before a trip. Ignition could also go to the tracking server as Teltonika's ignition element (239), which Traccar's trip reports can use; to check against its decoder when this is built.

**Order:** bench test 4b showed the car answering (passed 12-08); next: first sleep, then trips; both on the Volvo first.

**Set aside (2026-12-08).** Built on 12-08 with `0101` alone as the question, and undone the same night before a drive tried it: the Volvo answers OBD requests for minutes after it's switched off (3 minutes after parking it answered `0101` as usual, with 0 for its fuel level and battery and nothing for the odometer; on charge at home it answered for 10 minutes and more, then "NO DATA" by 20 minutes). So an answer doesn't mean the ignition is on, and the trip would have run on for as long as the car's modules stay awake. A request whose answer does change with the ignition (engine speed doesn't, on a hybrid driving on its battery) would be needed; none is known yet. What came of it: readings stop once a trip has stood still a minute, so a stop's values are the last ones read on the move, never the zeros of a car just switched off.

## Stopped or off: refining trips with OBD (built 2026-12-09)

The owner (2026-12-09), after the Volvo's stop in a hospital's parking garage came 11 minutes late (GPS drift up to 6 km/h kept the trip going): use the car's own answers to tell a stopped or switched-off car from drift, with a car that stops answering, or answers 0 for its fuel level and battery as the Volvo does once switched off (12-08 above), counting as off. GPS and the motion sensor stay the rule without the package or on USB.

**When:** once a trip has stood still a minute by GPS (below moving speed), or the motion sensor has felt nothing for a minute, a check, then one a minute while that lasts (the owner chose a minute over 30 s: a minute off is no matter, and the first check comes a minute after the car stops anyway). A smooth road may not be felt: once a check finds the car moving, the motion sensor alone asks again only 5 minutes later. Never parked; a car found off isn't asked again that trip. Never while GPS says the car is driving (20 km/h or more, well above drift), and an answer that comes then is ignored: a glitch while driving (no answer, an error) can't make a moving car count as off (added 2026-12-11, after the Volvo's logs showed the motion sensor rarely feels a smooth road, so checks came every 5 minutes on the highway).

**What:** vehicle speed (`010D`), then fuel level (`012F`), or the hybrid's or EV's battery (`015B`) for a car without one, 2 s apart; only PIDs the car lists, and only once a first reading has found the bus (a check never searches for it). Nothing is published: a car just switched off answers 0, which a stop must not carry.

**What it does:** 0 km/h (stopped) or off: the trip tracker no longer counts a fix at moving speed unless the car is felt moving, so drift can't hold the stop back, and the stop comes the usual delay (300 s, which Traccar needs to confirm it) after the car stopped. A fix felt moving at moving speed, or a check finding the car moving, ends that. The trip doesn't end at once when the car is off: the stop delay is what confirms it in Traccar (a stop decided earlier would need a parked record dated 300 s on, in the future). A co-processor that doesn't answer at all still stops OBD requests until the next restart, as for a reading.

## More standard values, for later

Standard service 01 PIDs (SAE J1979) and other read-only services worth having, so they can be added one at a time, or as optional groups users turn on. Each costs a request per reading and a byte or two per record that carries it; whether a car has one shows in its supported-PID lists, which the dongle already reads. Values that only make sense watched while driving (RPM, throttle, speed) aren't here: nobody watches while driving, and GPS gives speed.

| Group | Value | Request | Why | Worth |
| --- | --- | --- | --- | --- |
| Inspection | Readiness monitors (emissions tests complete or not) | `0101`, bytes B to D | Whether the car would pass an emissions inspection now, after a repair or a flat 12 V battery; the same answer the dongle already asks for | High: free with the check engine light |
| Inspection | Distance and warm-ups since codes were cleared | `0131`, `0130` | Tells a recent battery disconnect or code clearing; inspections check it | High |
| Inspection | Permanent fault codes | service `0A` | Codes that stay until the car itself confirms a repair, even after clearing | Medium |
| Faults | Distance and time driven with the light on | `0121`, `014D` | How long a fault has gone unattended | Medium |
| Faults | Time since codes were cleared | `014E` | As above, in minutes | Low |
| Environment | Barometric pressure | `0133` | Weather or altitude | Low |
| Engine | Coolant and oil temperature | `0105`, `015C` | A warm or overheating engine; mostly read while driving | Low |
| Engine | Run time since start, total engine run time | `011F`, `017F` | A hybrid's engine hours (service intervals) | Medium for hybrids |
| Fuel | Fuel rate | `015E` | Fuel used per trip, if sampled often enough: more requests | Low (needs frequent reading) |
| Fuel | Fuel type, ethanol percentage | `0151`, `0152` | Once per car: information | Low |
| Hybrid and EV | Hybrid/EV system data (battery voltage, current) | `019A` | Charging state beyond the percentage, on cars that list it | Medium, untested |
| Car | Which OBD standard it meets, ECU names, calibration IDs | `011C`, service 09 `0A`, `04` | Device information, once per car | Low |
| 12 V | Control module voltage | `0142` | Duplicates the dongle's own voltage reading | None |

High value next: the readiness monitors (no extra request) and the distance since codes were cleared. Manufacturer data (Volvo's door locks, tyre pressures, charging state) stays out: it isn't standard, and it needs reverse engineering per make and model.

