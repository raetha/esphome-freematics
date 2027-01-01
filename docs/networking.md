# Networking: Wi-Fi, LTE, WireGuard and data use

Cellular data is the scarcest resource in this project: every design choice is weighed by the bytes it puts on LTE. Which configuration costs what: [configurations.md](configurations.md). This page covers Wi-Fi and LTE for all of them, and the Home Assistant configuration's tunnel and data use.

## The cellular module: restarts, a new SIM, settings

ESPHome's `modem` component connects and reconnects; `components/modem_supervisor` (in `packages/network-cellular.yaml`) decides when the module needs more than that, and nothing in it names this dongle:

| Option | In `network-cellular.yaml` | What it does |
| --- | --- | --- |
| `restart_on_boot` | on | Restart the module (`restart_command`, 3GPP's `AT+CFUN=1,1`) at its first answer after the ESP32 restarted while the module may have kept power (an update, a crash). Not after a power-on or a wake from deep sleep: the module has just started, and a SIM7070 restarted while it reads its SIM reports it missing until the next restart. |
| `restart_after_syncs` | 1 | Restart a module that answers this many more times without connecting since the last connection or start: in practice, after its first refused PPP start. After a dropped connection a SIM7070 refused every PPP start until it was restarted (all 13 drops on 2026-11-30 and 12-01, each restarted after the third refusal, 2 to 3 minutes after the drop). ESPHome's modem component tries PPP only once the module is attached to a network and resyncs nothing while it searches, so a dead zone or a new SIM's search counts nothing and costs no restart; a refused PPP start means the SIM has registered, so `first_registration_wait` doesn't hold this restart (on 2026-12-01 it held one for minutes after a power-on, the module refusing PPP every 20 s). Nor does Wi-Fi coming and going: the modem switched off starts the count again. Each restart that brings no connection doubles the count for the next (1, 2, 4, 8, then 16), so a fault a restart can't fix isn't restarted every 40 s; only a connection that lasts 5 minutes starts the count from 1 again, so in patchy coverage (the Subaru's highway drives on 12-14: 20 restarts in an hour, each after one refusal, as each brief connection started the count again) the restarts space out too. ESPHome's own restart of a module whose SIM stays unready (below) is followed by an answer the supervisor counts too, as nothing ESPHome makes public tells the two apart: then the module is restarted twice within seconds, which can leave the SIM unread again until ESPHome's next restart two minutes later, which the doubled count lets through. That takes a SIM fault to happen at all; ESPHome restarting the module after refused PPP starts itself (request 03 in [esphome-requests](esphome-requests/README.md)) would end it. |
| `restart_after` | 15 min | A safety net: restart a module that has answered but not connected this long, and again each period after. It catches what nothing else does: a module that keeps searching where it should find a network (the never-registered G3 SIMs searched through whole drives in good coverage, with no resync for `restart_after_syncs` to count). A SIM the module didn't read is ESPHome's job since 2026.11.2 (below). |
| `first_registration_wait` | 20 min | After a power-on (the only way to change the SIM), until the first connection, no watchdog restarts (`restart_after`): a SIM's first registration can take far longer than later ones, and a restart starts the search over. Wi-Fi first keeps LTE on beside Wi-Fi and `standby.yaml` doesn't sleep meanwhile. It counts again at each start or wake until the SIM has connected once (kept in flash). |
| `first_answer_commands` | none | Sent at the module's first answer. It was `AT+IPR=115200` until 2026-12-16; the modem component's `baud_rate` (`modem_baud_rate`, 921600) now sets a fixed rate itself. |
| `settings` | `modem_cnmp`, `modem_cmnb`, `modem_catm_bands` | Sent at every start, at the module's first answer (8 s after it's restarted, when it is), whatever it was sent before: it keeps them, but a bench config or a replaced module may have changed them, and a few local commands cost nothing: LTE-M only on every LTE-M band by default. With every mode (2G, LTE-M, NB-IoT) a never-registered roaming SIM found no cell in whole drives; with LTE-M alone it registered in about a minute. |
| `power_down_command` | `AT+CPOWD=1` (`AT+CPOF` for a SIM7600) | Sent 5 s after the modem component is disabled when `power_down()` is called, before deep sleep (`standby.yaml`), as Freematics' library does. |

ESPHome's modem component (since 2026.11.2) handles the SIM itself: when the SIM7070 leaves it off at `AT+CFUN=4` (after the APN is written with the SIM powered down) it powers it up with `AT+CFUN=1`, and a module whose SIM stays unready for 60 s is restarted with `AT+CFUN=1,1`, the wait doubling up to 32 minutes (esphome/esphome#23163 and #23166, this project's).

None of it costs cellular data: AT commands stay between the ESP32 and the module. The logic (`supervisor.h`) is plain C++, tested on the host (`tests/test_modem_supervisor.py`); its log lines come from `modem_supervisor`.

`modem_supervisor` also counts the cellular data (`count_traffic`, on by default), at the IP level, as the carrier bills it: every packet the PPP link sends or receives, by protocol, and for TCP the connections opened and the segments sent again or received twice (each connection's highest sequence number so far, for the last 8 connections; `traffic.h`, tested on the host). It hooks lwIP where PPP hands packets over: the PPP interface's output function, and `ip4_input` through the linker's `--wrap` (PPP calls it directly). Each session's totals are logged at INFO when the connection ends or the dongle sleeps or restarts (`Cellular session (...) after N s: ...`), the totals since boot are in the configuration dump, and each acknowledged webhook batch adds what the link carried while it was posted (anything else sent meanwhile too). Set it against the carrier's session records to see where the data goes.

## Wi-Fi first, LTE otherwise

With both network packages (`network-wifi.yaml` and `network-cellular.yaml`, separate from the board package from 2026-12-19, so either can be left out), the dongle does what the telelogger does: ESPHome keeps looking for the configured Wi-Fi networks, and when one connects, LTE is switched off (`modem.disable`); when Wi-Fi has been gone 30 s, LTE comes back (`modem.enable`). So nothing goes over LTE while a known network is in range, and the modem isn't attached there either.

While the car is moving (a fresh GNSS fix at 10 km/h or more) and Wi-Fi isn't connected, `network-wifi.yaml` turns Wi-Fi off (`wifi.disable`), since away from home ESPHome otherwise scans every few seconds for the whole drive (seen on the first drive), which is radio noise and power beside the GNSS antenna. Wi-Fi comes back on (`wifi.enable`) once the car has been below that speed for 30 s or GNSS has had no fix for that long, as in a garage. A connection made before driving off (a phone hotspot) is never dropped. With Wi-Fi alone (no `network-cellular.yaml`), Wi-Fi is the only way out, so the search runs while driving too: at once when a network drops, then for 60 s every `wifi_drive_search` (5 minutes), so a phone's hotspot that went away during a long drive (a carrier update, the phone restarting) is found again; the records wait meanwhile. With cellular in the configuration it never searches while driving.

Parked, a search that finds no known network within 2 minutes stops until the car has moved again (at 10 km/h), since a stopped car won't come into range of one: ESPHome would otherwise scan, try each missing network as a hidden one and reset the radio about every 8 seconds for as long as the dongle is awake (a day parked at work logged about 400 failed attempts an hour). Each start or wake of the dongle searches again, and so does a dongle with records waiting and no connection at all (no coverage either): arriving home slowly, the search can start on the way in, fail on the weak signal at the edge of the network and give up just as the car reaches the garage, where there is no cellular coverage; without this the trip's stop waited for the next wake (2026-12-03); it searches in the windows below until the records are sent or it sleeps. A network that was connected where the car is and dropped is different (an access point restarting or updating, a power cut): the search goes on in 2-minute windows spaced 1, 2, 4 and 8 minutes, then every 15, until it's back or the car moves; an access point that disconnects the dongle and takes it back within seconds never reaches the first pause.

`wifi:` and `modem:` validate together in ESPHome 2026.11. ESPHome's `network: priority` can't include the modem yet, so in the moment both are up the default route is ESP-IDF's: the connected interface with the highest route priority (Wi-Fi station 100, PPP 20), which also favours Wi-Fi. The Traccar uplink just sends its next packet over whichever link is up; the API connection reconnects.

**"Auth Expired" in the log, again and again,** most likely means the access point isn't answering the dongle's first handshake: both cars' dongles get it at the edge of a network's range. The dongle hears the access point better than it is heard: once -53 to -62 dBm on its side and -92 dBm on the access point's. A minimum-RSSI setting on the access point then drops it every time. Records wait, and go once it gets closer or has cellular coverage.

## Home Assistant configuration: native API, dialled from the device

ESPHome 2026.11's native API can dial Home Assistant itself (`api: outgoing_connection:`, Home Assistant 2026.10 or later, encryption required). So HA never has to reach the dongle behind the carrier's NAT: add the device to HA once while it's on home Wi-Fi, and from then on it remembers HA's address and connects to it, from Wi-Fi or LTE. No MQTT broker is involved. MQTT was considered and dropped for now (below).

## WireGuard

A WireGuard tunnel lets the dongle reach what's at home with nothing at home open to the internet. Three uses:

- **The native API configuration** (`examples/native-api.yaml`) needs it all the time: the dongle dials Home Assistant through it, on Wi-Fi and LTE alike.
- **The integration's webhook without Home Assistant Link:** the webhook address can be Home Assistant's address at home, reached through the tunnel, instead of a cloudhook or a public HTTPS address.
- **Updates and logs away from home:** ESPHome Device Builder reaches the dongle while it's parked on another Wi-Fi network (an office), so a queued update installs there too.

`packages/wireguard.yaml` is part of the native API configuration (`examples/native-api.yaml`, which turns it on for cellular too); the other configurations can add it under `packages:` the same way, though the other examples don't list it (the owner, 2026-12-08: the webhook goes through Home Assistant Link or its own address, so few would want it). It brings the tunnel up only on chosen networks: on Wi-Fi (any network, or only those in `wireguard_ssids`, comma-separated), on cellular (`wireguard_on_cellular`), or both. The defaults are any Wi-Fi and not cellular, which costs no cellular data. It checks every 5 seconds and logs each change ("Tunnel up on this network"). It never restarts the dongle when the tunnel can't connect (`reboot_timeout: 0s`), so a network that blocks WireGuard costs nothing but the tunnel.

Device side (the package's substitutions):

- `address`: the dongle's tunnel address, one per dongle (for example `10.66.0.11` and `10.66.0.12`).
- `peer_endpoint`: the home WireGuard server's public name or address; `peer_public_key` and an optional `peer_preshared_key` (with the package, add `wireguard: peer_preshared_key: !secret ...` to the device config).
- `peer_allowed_ips`: only what must go through the tunnel: Home Assistant's address (`192.168.1.10/32`), or the home network for Device Builder. Everything else, SNTP and Traccar included, goes direct, so the tunnel doesn't depend on itself for the time it needs to start.
- `peer_persistent_keepalive: 25s`: WireGuard sends it only when nothing else went out in that time, so it costs nothing while traffic flows; it keeps a NAT mapping open so replies get through.

Server side: a WireGuard peer per dongle, its `AllowedIPs` the dongle's `/32`, and a route or NAT from the tunnel to Home Assistant. Any WireGuard server at home works (router, a container, or Home Assistant's WireGuard app). A server on the router (UniFi's built-in WireGuard VPN server, for one) routes the tunnel's addresses to the home network by itself.

When the tunnel is up at home on Wi-Fi, home addresses go into it, so the endpoint must also work from inside the home network: either the router supports NAT loopback (hairpin), or the endpoint's name resolves to the server's LAN address at home (split DNS). Leaving the home network out of `wireguard_ssids` avoids the question, but then Device Builder can't use the tunnel address at home (below).

### Updates from Device Builder through the tunnel

Device Builder finds devices by mDNS, which doesn't cross a tunnel. To update a dongle parked on another network:

- In the device config, `wifi: use_address:` set to the dongle's tunnel address, so Device Builder sends updates there. It then always uses that address, so the tunnel must be up wherever updates should work, home included: list the home network in `wireguard_ssids` too, or leave it empty for any Wi-Fi.
- In the Device Builder app's settings, check devices' status by ping instead of mDNS, so it sees the dongle come online through the tunnel and installs a queued update. This applies to every device it manages.
- The tunnel's `peer_allowed_ips` must include Home Assistant's address (where Device Builder runs), and the server must route the tunnel's addresses back to it.

Not yet tried on the owner's dongles: a network that blocks UDP (some corporate Wi-Fi) leaves the tunnel down, and the dongle reports as usual without it.

## Data use

Approximate, per dongle; check them against the carrier's usage page.

| What | Bytes |
| --- | --- |
| WireGuard per packet | +60 (32 of WireGuard, 28 of outer UDP/IP) on top of the inner packet's own 40 or so of TCP/IP |
| WireGuard handshake | about 300, every 2 minutes while traffic flows |
| One native API state update | about 10 to 20 inside the encrypted frame; updates within `batch_delay` (2 s here) share one packet |
| Home Assistant's keepalive ping | about 250 per exchange with WireGuard, every 20 s, but only when nothing else was received in that time |
| (Re)connecting the API | a few KB: HA reads the entity list again |
| An SNTP sync | about 300: a DNS lookup and one NTP exchange, each about 150 with their IP and UDP headers. ESPHome's default of every 15 minutes would cost 15 to 30 KB a day over LTE, as much as the whole budget, so the board package syncs every 12 hours and takes the time from GPS, which is free |

So:

- **Driving:** position updates (only when the car has moved about 10 m) plus a few diagnostics, batched, come to roughly 250 bytes on the wire (the packet and HA's acknowledgement) every 5 seconds at most: about 0.2 MB per hour of driving.
- **Parked, powered and connected over LTE:** HA's pings dominate, about 1.3 MB a day (about 40 MB a month). Sleep while parked (`packages/standby.yaml`) cuts it in the Traccar and Home Assistant integration configurations; it doesn't support the native API configuration. On home Wi-Fi it costs no cellular data.
- **Every entity costs data.** The package keeps only what testing needs, sends each value only on a real change (with a 15 minute ceiling), and has no altitude or heading entities. Buttons and switches cost nothing until pressed, apart from the entity list on reconnect.

### Native API or MQTT

| | Native API (chosen) | MQTT |
| --- | --- | --- |
| Per update | Binary, batched into one packet per `batch_delay` | A topic string per value (about 40 bytes), one packet each |
| Connecting | Entity list, a few KB | Discovery config for every entity, tens of KB, on every reconnect |
| Idle | HA pings every 20 s (fixed in HA) | Keepalive is configurable, 60 s or longer |
| Needs | HA 2026.10+, the device dials out | A broker reachable through the tunnel |

While driving the native API is smaller; parked and idle, MQTT's longer keepalive would win, but the answer to parked is to switch the radio off. Neither is the end state.

## The low-data option

Neither the native API nor MQTT carries timestamps or batches fixes, so the low-data configuration is the Traccar one: Teltonika GH3000 records over UDP, about 19 bytes per fix with altitude, batched and acknowledged, around 12 KB per hour of driving ([configurations.md](configurations.md)).
