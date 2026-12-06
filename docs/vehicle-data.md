# Vehicle data: what passive listening would take

Research for phase 4, done before writing any code because the owner's rule is that nothing is sent to the vehicle bus. Conclusion first: **nothing is built for phase 4 yet**, because the one listening mode the co-processor offers can't be shown to be silent, and a CAN node that isn't silent does put bits on the bus.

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

`COBD::init()` without a fixed protocol detects it by sending a PID request (speed), so auto-detection is out: a passive probe would have to fix the protocol with `ATSP` and never call `init()`'s detection.

## Why `ATM1` isn't enough on its own

A CAN controller in its normal mode is an active node even when it never sends a frame of its own:

- It **acknowledges** every frame it receives correctly (a dominant bit in the ACK slot). Harmless on a healthy bus, but it is a transmission.
- At the **wrong bit rate** it sees every frame as an error and sends **error frames**, which corrupt other nodes' traffic and can raise fault codes and dash warnings. Picking the bit rate by trial on a live bus is exactly how a "listening" device upsets a car.

Listen-only (silent, bus-monitoring) mode avoids both: the controller receives but drives no bit at all. The STM32F103's bxCAN has such a mode, and ELM327 v1.4b and later expose it as `AT CSM1`, but Freematics doesn't document whether its firmware uses it for `ATM1` or accepts `ATCSM`. Until that's known, sniffing doesn't meet the rule.

## Would there be anything to hear?

Probably little on these two cars. Many recent cars connect the OBD port's CAN pins only to a gateway that answers diagnostic requests and passes no broadcast traffic; Volvo's central gateway module works that way, and newer Subarus have a security gateway on the diagnostic port. A silent listener there hears nothing until something asks, and asking is what's ruled out. This needs checking on each car, which itself needs a silent listener.

## What would make phase 4 possible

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

## Asking: standard OBD-II requests (proposed 2026-12-06, not built)

The owner's decision (2026-12-06): start reading vehicle data for real, with requests if listening hears nothing, limited to standard OBD-II values (not manufacturer-specific) that can go to a tracking server or the Home Assistant integration. His examples: fuel level, odometer, battery level, and engine fault codes as a scan tool like BlueDriver reads them, which has never upset either car.

**Why a scan tool doesn't upset the car and the stock firmware may have.** A scan tool sends the same standard requests this would: the OBD-II diagnostic protocol exists for them, and emissions inspections use it on every car. What the stock firmware did differently: it detected the protocol on every start (`COBD::init()` sends requests until something answers, which on a CAN car can mean requests at the wrong protocol or bit rate first), it started from power-up, while the car's modules were waking or the engine cranking, and it asked about 5 values every second for the whole drive. None of that is proven to be the cause (the firmware is closed, and the Subaru's 11-27 light came with nothing but `ATI` and `ATGPSON` sent), but each is avoidable.

**The rules it would follow:**

- The protocol fixed (`ATSP6`: 500 kbit/s, 11-bit IDs), never detected; requests to the standard functional address (`7DF`), as scan tools send them, one at a time, waiting for the answer or 1 s, at least a second apart.
- Only during a trip (`trip_tracker` has seen the car move) with the 12 V at or above `standby_voltage`, starting a minute after the trip began; never parked, off or about to sleep, so no request wakes a sleeping car. Voltage alone isn't enough: the Volvo's 12 V stays above 13.2 V while it charges with the car off.
- First the supported-PID lists (`0100`, `0120`, ... until a list says no more), once per car, kept in flash: nothing unsupported is ever asked for.
- Read-only modes only: 01 (current values), 03 and 07 (stored and pending fault codes), 09 (VIN). Never mode 04 (clearing codes) or anything that writes; like `freematics_link`'s commands, the requests would be a fixed list with no way to send other text.
- Off unless a package turns it on, and a button for one pass first, before anything automatic.

**When values are read and when they're sent are separate.** The owner (2026-12-06): what goes out, and when (trip start, stop, the parked heartbeat), depends on the value and whether anyone can use it while the car moves; nobody should be looking at Traccar or Home Assistant while driving. A trip's stop is declared 3 minutes after the car stopped, usually with the car already off, so a value can't be asked for then. So the dongle reads at a slow pace during a trip (a minute in, then every few minutes), keeps the latest, and sends it with the records that already go out: the trip start, the stop and heartbeats while parked. Cellular data barely changes (a few bytes per record that carries them), and the bus sees a request every few minutes at most. The start record goes out before the first reading, so it carries the last trip's values, or the values come with the next record after the first reading.

| Value | Request | Read | Sent with | Notes |
| --- | --- | --- | --- | --- |
| Fuel level, % | `012F` | a minute into a trip, then every 5 min | start, stop, heartbeat | Universal |
| Odometer, km | `01A6` | a minute into a trip | stop, heartbeat | Only cars that list it (a recent PID); otherwise none |
| 12 V battery | none: `ATRV` | already | already | The co-processor reads it; no request |
| Hybrid battery remaining, % | `015B` | as fuel | start, stop, heartbeat | The Volvo, if it lists it; that's its plug-in battery's charge |
| Check engine light and fault count | `0101` | a minute into a trip, then every 5 min | start and stop, at once when it changes | |
| Fault codes | `03`, `07` | only when the count isn't 0, once per trip | with the count | Text such as P2404 |
| VIN | `0902` | once per car | the integration's device information | Not per record |

**Where they go.** Home Assistant's integration: new optional fields in the compact records (the wire format is a contract between the two repositories, versioned by its first byte) and sensors for them; a fault-code change could fire an event for an automation. A tracking server: Teltonika codec 8 IO elements, which Traccar names for some ids (fuel, odometer, fault counts); which ids, and whether GH3000 records can carry them, gets checked against Traccar's decoder before anything is built.

**Order:** the listen package first (it may make requests unnecessary for some values). Then the requests on the Volvo, parked and on, with a "Read the OBD values" button for one logged pass; then automatic on the Volvo's drives; the Subaru only after its plug-in drive has settled the 11-27 light.

