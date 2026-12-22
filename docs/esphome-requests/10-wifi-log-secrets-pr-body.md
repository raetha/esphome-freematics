# What does this implement/fix?

Marks the network names, access point addresses and hotspot password that Wi-Fi still logs in plain text with `LOG_SECRET`, as its other lines already do. That makes the log viewer, the `file` and `syslog` components and serial captures hide them, so a log can be shared without giving them away.

Most visible today: every lost connection logs `Disconnected ssid='<name>' ...` at warning level, and starting the fallback hotspot logs its password.

Changed, wording kept:

- `wifi`: the connected, disconnected and roamed lines (ESP32, ESP8266, LibreTiny), the settings loaded at start, the connection parameters, the roaming candidate, and the hotspot's password.
- `captive_portal`, `improv_ble` and `improv_serial`: the network name beside the password, which was marked already.

Left as they are:

- **The list of networks a scan found:** it is what people read to find out why a network isn't seen, and it names networks that aren't theirs.
- **The hotspot's own name,** which it broadcasts, and which people look for in order to join it.

No configuration change. Scripts that search a log for `ssid='<name>'` will find the marker between `ssid=` and the quote.

## Types of changes

- [x] Bugfix (non-breaking change which fixes an issue)
- [ ] New feature (non-breaking change which adds functionality)
- [ ] New developer-facing feature (adds functionality for component developers; no end-user configuration change)
- [ ] Breaking change (fix or feature that would cause existing functionality to not work as expected) — [policy](https://developers.esphome.io/contributing/code/#what-constitutes-a-c-breaking-change)
- [ ] Developer breaking change (an API change that could break external components) — [policy](https://developers.esphome.io/contributing/code/#what-is-considered-public-c-api)
- [ ] Undocumented C++ API change (removal or change of undocumented public methods that lambda users may depend on) — [policy](https://developers.esphome.io/contributing/code/#c-user-expectations)
- [ ] Code quality improvements to existing code or addition of tests
- [ ] Other

**Related issue or feature (if applicable):**

- n/a

**Pull request in [esphome.io](https://github.com/esphome/esphome.io) with documentation (if applicable):**

- n/a

**Pull request in [developers.esphome.io](https://github.com/esphome/developers.esphome.io) with developer documentation (if applicable):**

- n/a

## Test Environment

- [ ] ESP32
- [ ] ESP32 IDF
- [ ] ESP8266
- [ ] RP2040/RP2350
- [ ] BK72xx
- [ ] RTL87xx
- [ ] LN882x
- [ ] nRF52840

Tested on a Freematics ONE+ Model B (ESP32); the results are in a comment below. Built for the ESP32, ESP8266, RP2040 and BK72xx.

## Example entry for `config.yaml`:

```yaml
# No configuration change
wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
  ap:
    password: !secret ap_password
```

## Checklist:
  - [ ] The code change is tested and works locally.
  - [ ] Tests have been added to verify that the new code works (under `tests/` folder).

If user exposed functionality or configuration variables are added/changed:
  - [ ] Documentation added/updated in [esphome.io](https://github.com/esphome/esphome.io).
