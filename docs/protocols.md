# Tracker protocols compared

What the dongle could speak beyond what it does today, and why one would pick each. Traccar is the reference: it decodes over 200 tracker protocols, so it's where a protocol is tested here, but nothing in a transport should be Traccar's own: the same bytes reach Wialon, flespi, Navixy, OwnTracks Recorder or Home Assistant where those speak the protocol. Built today: Teltonika GH3000 and Freematics over UDP (`tracker_uplink`), the compact webhook batches for Home Assistant's Freematics integration, and ESPHome's native API. The rest is analysis only (backlog.md).

Sizes are estimates for the records this dongle sends (time, position, speed, course, altitude, satellites, and a few values such as battery voltage), checked against each protocol's decoder in Traccar (`src/main/java/org/traccar/protocol`, 2026-12-03). "On the wire" adds what the carrier bills: IP and UDP or TCP headers (28 or 40 bytes a packet), acknowledgements, and for HTTP its headers and the TLS records around them. The figure per 1,000 fixes is roughly 2.8 hours of driving at a fix every 10 s.

## The comparison

| Protocol | Encoding, transport | Bytes per fix (on the wire, per 1,000 fixes) | Past fixes kept and replayed | Acknowledged | Extra values (fuel, OBD, voltage) | Who reads it | Why pick it |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **Teltonika GH3000 (codec 7)**, built | Binary, UDP (TCP possible) | 17, 19 with altitude (about 21 KB) | Yes: each record carries its time; batches of up to 40 | Yes, per packet | Numbered IO elements, any ID; Traccar names a few (battery level, battery voltage 67, HDOP, motion 240) and keeps the rest as `io<N>` | Traccar; Teltonika's own GH3000 trackers are old, so other platforms may not read codec 7 | The least data of any protocol Traccar reads, acknowledged |
| **Teltonika codec 8 / 8E** | Binary, UDP or TCP | About 30 with a few IO values (about 33 KB) | Yes, as GH3000 | Yes, per packet | IO elements; Traccar names fuel level (89), fuel used, RPM, coolant, OBD speed and odometer (81 to 89) when the Traccar device's model is set to an FMB, and power (66), battery (67), odometer (16) for any model | Nearly every tracking platform (Teltonika is among the most common tracker makers): Traccar, Wialon, flespi, Navixy, GPS-Trace | The most widely read binary format, and the one to use for vehicle values once OBD is read: FMB-style IO IDs get names without a server-side mapping |
| **Freematics** (UDP 5170), built | Text, UDP | About 60 to 70 (about 70 KB) | Yes, timestamped; several per packet | No: only events get an answer | Hex keys: Traccar names VIN, battery voltage (0x24), RPM, coolant, engine load, throttle, OBD speed, signal, temperature; others (fuel level, PID 0x2F as 0x12F) stay `io<key>` | Traccar; Freematics Hub | What the stock firmware sent: for checking a server, not everyday use |
| **Wialon IPS 2.0** | Text, TCP (UDP in 2.0) | About 90 (about 95 KB; less with blackbox batches) | Yes: blackbox packets (`#B#`) carry many timestamped fixes, marked as archive | Yes: login, each data packet, each blackbox | Named parameters of any name and type (`fuel_level:2:43.5`), kept under that name; `bat`, `temp`, `accuracy` mapped | Wialon, flespi, Traccar, and many fleet platforms that took up Gurtam's open protocol | The most portable text protocol: any value under any name, readable in a log, and history built in |
| **GT06 / Concox** | Binary, TCP | About 36 a packet, one fix each (about 100 KB with TCP and the answers) | Partly: timestamped, but one fix a packet | Yes | Few: a status byte, voltage level, signal; fuel only in some variants | Almost every platform (the cheapest trackers speak it) | Compatibility with cheap-tracker platforms; nothing more than ours carries |
| **OsmAnd** (Traccar Client's) | HTTP query or JSON, TCP (HTTPS optional) | 150 of data, 400 to 600 with HTTP (about 500 KB) | One fix a request; Traccar Client queues and replays | Yes, HTTP status | Any extra parameter becomes an attribute under its name (`fuel=43`) | Traccar, phone apps, simple servers | The simplest to write a server for; far too much data on a metered SIM |
| **OwnTracks** | JSON, MQTT or HTTP | 150 to 250 of JSON, plus MQTT or HTTP overhead (300 KB or more) | One fix a message; `tst` carries its time | MQTT QoS 1, or HTTP status | A few named fields (battery, velocity, course, altitude); others ignored by Traccar | Home Assistant's built-in OwnTracks integration, OwnTracks Recorder, Traccar | Home Assistant without a custom integration (but live only: Home Assistant drops past timestamps) |
| **Home Assistant webhook batches**, built | Binary, base64 over HTTPS, kept connection | About 11 (15 as base64), plus HTTP and TLS per batch (about 20 to 25 KB) | Yes, batched with times; the integration replays them as events and the latest state | Yes, HTTP status | Whatever the integration and the dongle agree on (`compact.h`); versioned | Home Assistant's Freematics integration only | Home Assistant at Traccar-like data use |
| **ESPHome native API**, built (untested) | Protobuf over TCP, WireGuard | Each changed state; about 650 KB a working day (configurations.md) | No | TCP | Any ESPHome entity | Home Assistant | Live entities, at many times the data |

## What each carries

The vehicle values matter once OBD is read (phase 4); today's records carry position, speed, course, altitude, satellites, HDOP, battery voltage, the dongle's temperature, cellular signal and impacts.

- **Named in Traccar without setup:** Wialon IPS (any name the device chooses; Traccar's standard names such as `fuelLevel`, `rpm`, `coolantTemp` if the device uses them), OsmAnd (the same), Freematics (a fixed list without fuel level), Teltonika codec 8 (power, battery, odometer, and with an FMB model set on the device, the OBD values including fuel level).
- **Numbers only (`io<N>`):** GH3000's IO elements apart from the few above, and Freematics' unlisted keys. Traccar's computed attributes can name them, but that's setup on every server.
- **Nothing beyond the basics:** GT06, OwnTracks.

So the Freematics protocol doesn't carry fuel level better than Teltonika: in Traccar it arrives as an unnamed key. Codec 8 with Teltonika's OBD IO IDs (fuel level 89, RPM 85, coolant 32...) and the device's model set to an FMB in Traccar is the compact way to send named vehicle values; Wialon IPS is the portable one.

## How to pick

- Least data, to Traccar: GH3000 (today's default).
- Vehicle values, to Traccar or a fleet platform: Teltonika codec 8E, with FMB IO IDs.
- A server other than Traccar, or values under names you choose: Wialon IPS 2.0, with blackbox batches.
- Home Assistant: the Freematics integration (batches, little data); OwnTracks only where a custom integration isn't wanted and live positions are enough.

## For the code, when it's built

- Transports are named by protocol, not by server: `tracker_uplink`'s `server()` says "Traccar" for the UDP transports today, and the package and its settings are `uplink-traccar.yaml` and `traccar_*`. A protocol-named package (`uplink-teltonika.yaml`, `uplink-wialon.yaml`) with a `server_name` for the log would fit other servers; `uplink-traccar.yaml` can stay as the tested default.
- Each new protocol gets what the current ones have: a plain-C++ encoder tested on the host against a mirror of Traccar's decoder (`tests/`), acknowledgements matched to packets so nothing is dropped, and a measured size in this table.
- TCP-only protocols (GT06, most Wialon use) need a kept connection and reconnects through coverage gaps; the UDP ones fit the current transport.
