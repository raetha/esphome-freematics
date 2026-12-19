# Crash and rollover detection

`packages/crash-detection.yaml` (optional, commented out in the examples) watches the dongle's motion sensor during trips and reports a crash or a rollover at once: to Traccar as an alarm, to Home Assistant's integration as an event an automation can act on (tell the family, say where the car is).

## What it is not

**This is not an emergency call system.** It calls no one. It is no substitute for a car's own crash notification (OnStar, eCall and the like), for a phone's crash detection, or for calling for help yourself. Read everything below before relying on it for anything.

- It can miss a crash. The dongle sits in the OBD port, not bolted to the car's frame as a car's crash sensors are, so what it feels is softened and delayed by the port and the dash around it. A crash that cuts power to the OBD port (or knocks the dongle out of it) ends the dongle's reports, and nothing goes out without a network: a crash where there's no coverage waits until there is. Its sensor measures up to 16 g; a severe crash goes beyond that, and then both the change of speed and the peak read low (the log says so).
- It can report a crash that wasn't: the dongle itself stopped hard from a brisk movement (swung by hand into a leg, it read 8 and 9 km/h on the bench: a real stop from that speed), knocked hard or pulled out during a trip, a very hard impact with a kerb or a pothole, or something no test has found yet.
- Nothing about it has been tested in a real crash. The thresholds come from the car industry's rules for crash recorders; how they behave on this dongle, in this port, has only been tried on a bench.
- The severity it reports (the change of speed) is a rough guide, not a measurement to rely on.

## How it works

**A crash** is a change of the car's speed of 8 km/h or more within 150 ms. That is the trigger of the event data recorders ("black boxes") in modern cars, the same in the US (49 CFR 563.5: 8 km/h within a 150 ms interval) and in the EU and other countries that follow UN Regulation 160 (its section 5.3.1: more than 8 km/h within 150 ms, along the car's length or across it). Hard braking (about 1 g) changes the speed by under 5 km/h in 150 ms; a knock on the dongle, a single jolt of up to 16 g for one 10 ms sample, by under 6 km/h; a bump back and forth (a rattle) by nearly nothing, as its pushes cancel out.

The rules measure along the car's length and across it. The dongle doesn't know which way it faces, so it takes the change of speed along the ground in any direction: a little more sensitive than either rule for a hit at an angle. Up and down are left out, as the rules leave them out: a pothole, a speed bump or the dongle dropped on a desk isn't a crash.

What it reports: the largest change of speed in the 300 ms from the start of the 150 ms window (the recorders' "maximum delta-V"), in km/h, and the peak acceleration beyond gravity, in g. Another crash can follow a second after the last ends (a car pushed into another).

**A rollover** is the dongle tilting 60 degrees or more from how it sat while the car was upright. The gyroscope follows the tilt through the roll, so it's reported as the car passes 60 degrees, about a third of a second into a fast roll; without it (`crash_rollover_angle: "0"` turns rollover detection and the gyroscope off) a tilt would only show once the car came to rest. Cars' own rollover sensing (for side curtain airbags) works the same way, from a roll rate sensor: the rules for crash recorders list rollovers among events but set no trigger for them, so the 60 degrees is this project's choice. Slopes and banked roads are far below it; the upright position follows slow changes (a long climb) over a minute.

**When it's armed:** through each trip, from its start to its stop, so a car hit while it waits at a red light counts. Never while parked, and never in the first 15 seconds after power-up (`crash_startup_delay`), when the dongle is being plugged in. On USB power too. The gyroscope runs only while armed, about 0.6 mA; parked, nothing changes.

## What it costs

- Data: nothing until a crash or a rollover; then one record (about 20 bytes to Home Assistant before the HTTPS overhead, a GH3000 record of about 30 bytes to Traccar).
- Memory: about 470 bytes more in the Traccar example with every optional package on (measured 2026-12-12); the detector keeps 150 ms of samples (about 250 bytes) and nothing else grows.
- Flash: about 5 KB.

## Where it shows

- **Home Assistant's integration:** the Impact event entity, with `peak_g` and now `delta_v_kmh`, and a `rollover` event type. An older dongle sends only `peak_g`.
- **Traccar:** GH3000 records carry `io247` (the peak, tenths of a g), `io248` (the change of speed, km/h) and `io249` (1: a rollover), as numbered attributes; a computed attribute can raise an alarm on them (`configurations.md`). Codec 8 records carry either as Teltonika's crash IO, which Traccar shows as an accident alarm when the device's model is an FMB (FMB003); codec 8 has no room for the change of speed or a rollover of their own.
- **The native API configuration:** "Crash change of speed", "Crash peak acceleration" and "Rollover" entities.
- **The log:** "Crash: speed changed by 32 km/h, peak 8.7 g" or "Rollover: tilted 61 degrees from upright", as warnings.

## Settings

| Substitution | Default | What it does |
| --- | --- | --- |
| `crash_delta_v` | `"8"` | km/h within 150 ms that counts as a crash. Lower it only for a bench test. |
| `crash_rollover_angle` | `"60"` | Degrees from upright that count as a rollover; `"0"`: none, and no gyroscope. |
| `crash_startup_delay` | `15s` | Nothing counts this long after power-up. |
| `crash_test_armed` | `"false"` | `"true"` arms it outside trips too, for a bench test. Never leave it on in a car. |

The component (`components/crash_detection`) works with any vehicle and its own sensor; the logic is plain C++ in `crash.h`, tested on the host (`tests/test_crash_detection.py`).

## Sources

- [49 CFR 563.5](https://www.law.cornell.edu/cfr/text/49/563.5): the US definitions of the trigger threshold, delta-V and the end of an event.
- [UN Regulation No 160](https://eur-lex.europa.eu/eli/reg/2021/1215/oj/eng): event data recorders in the EU and the other countries that apply it; section 5.3.1 sets the trigger.
- Rollover sensing from a roll rate sensor and the roll angle it gives: US patents 6,282,474 and 6,594,570, among many.
