# ESPHome for the Freematics ONE+ Model B

Run [ESPHome](https://esphome.io) on the [Freematics ONE+ Model B](https://freematics.com/pages/products/freematics-one-plus) OBD-II dongle instead of the stock telelogger firmware, and report GPS tracks with as little cellular data as possible: to Traccar in a compact, acknowledged format (about 12 KB per hour of driving), or to Home Assistant through its [Compact GPS Tracker integration](https://github.com/raetha/ha-compact-gps-tracker). Nothing goes to the car's own bus unless you add the optional OBD package (in testing), which sends only standard read-only OBD-II requests, as a scan tool does, during trips.

**Status: early development.** Not released yet. What works and what's next: [docs/plan.md](https://github.com/raetha/esphome-freematics/blob/main/docs/plan.md).

## What you need

- A Freematics ONE+ Model B with a cellular module (SIM7070G or SIM7600) and a data SIM.
- ESPHome 2026.11.2 or later (the `modem` component, with the SIM handling the SIM7070 needs; Device Builder refuses to build with an older one).
- One of: a Traccar server with UDP port 5027 (Teltonika) open; Home Assistant with the [Compact GPS Tracker integration](https://github.com/raetha/ha-compact-gps-tracker), reached through Home Assistant Link (Home Assistant Cloud before Home Assistant 2026.12) or its own HTTPS address; or Home Assistant 2026.10 or later over the native API, with a WireGuard server at home (far more data; untested, and may be removed). [docs/configurations.md](https://github.com/raetha/esphome-freematics/blob/main/docs/configurations.md) compares the two, including data use.

## Install

The examples are complete device configs that fetch everything else from this repository, so nothing needs copying into your ESPHome folder. With ESPHome Device Builder (including the Home Assistant app):

1. Back up the stock firmware if you may want to go back: `esptool.py --port <port> read_flash 0 0x1000000 stock.bin` on a computer with the dongle on USB (restore with `write_flash 0 stock.bin`).
2. **New device**, then **Edit** it and replace everything with the example for where it should report ([which](https://github.com/raetha/esphome-freematics/blob/main/docs/configurations.md)): [examples/ha-integration.yaml](https://github.com/raetha/esphome-freematics/blob/main/examples/ha-integration.yaml) for Home Assistant's Compact GPS Tracker integration, [examples/tracking-server.yaml](https://github.com/raetha/esphome-freematics/blob/main/examples/tracking-server.yaml) for a tracking server such as Traccar, or [examples/tracking-server-and-ha.yaml](https://github.com/raetha/esphome-freematics/blob/main/examples/tracking-server-and-ha.yaml) for both, with Home Assistant told only of each trip's start and stop; [examples/native-api.yaml](https://github.com/raetha/esphome-freematics/blob/main/examples/native-api.yaml) is the untested native API configuration.
3. Set the substitutions, grouped by package: the uncommented ones need a value (the name, the APN, and for Traccar the server and the device's identifier in Traccar); every other setting is listed with its default, commented out: uncomment a line to change it. Optional packages (Home Assistant's integration, the SD card, sleep while parked) are commented out under `packages:`; uncomment the ones you want, and in each one's section the settings it needs (for the integration, the name of the secret holding this dongle's webhook URL).
4. Under **Secrets**, add the secrets the example lists at its top (Wi-Fi and an API key, which also encrypts over-the-air updates; for the integration the webhook URL it gives you; for the native API also the WireGuard keys). [examples/secrets.example.yaml](https://github.com/raetha/esphome-freematics/blob/main/examples/secrets.example.yaml) shows their form.
5. **Install**, with the dongle plugged into the computer you're browsing from: **Plug into this computer**. Later updates go over the air while the car is on your Wi-Fi.

For the integration, add it in Home Assistant first (it gives each dongle its webhook URL). For the native API, add the device to Home Assistant once while it's on your Wi-Fi.

Each build fetches the packages again (`refresh: 0s`), so a new build picks up changes here. Settings in the packages (update intervals, thresholds) are substitutions: set them in the device config's `substitutions:` to override them.

## Test builds

Changes on `dev` to what a device config pulls in are published as pre-releases tagged `<version>-dev.<n>`. To try one, set the package's `ref:` and the external component's `@...` to that tag (or to `dev` for the latest) and install. To go back, set them to `main` (the latest release) and install again. Until the first release, the examples use `dev`.

## Problems

Open an [issue](https://github.com/raetha/esphome-freematics/issues/new/choose) with the SD card's log (`esphome.log`). The log holds no GPS coordinates, nor the Tracking device ID below `VERBOSE`, but it does name your Wi-Fi networks and Traccar server: the form says what to replace before posting, and never to attach the card's `.bin` record queues, which hold every position.

## Development

See [docs/development.md](https://github.com/raetha/esphome-freematics/blob/main/docs/development.md) and [CONTRIBUTING.md](https://github.com/raetha/esphome-freematics/blob/main/CONTRIBUTING.md).

## Licence

MIT. Pin assignments and co-processor commands come from Freematics' published schematic and their BSD-licensed [Arduino library](https://github.com/stanleyhuangyc/Freematics).
