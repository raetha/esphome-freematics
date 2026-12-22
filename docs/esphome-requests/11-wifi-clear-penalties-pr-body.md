# What does this implement/fix?

`wifi.disable` now forgets which access points failed.

Each access point that fails loses priority, and the scan sorts by priority before signal strength. Those penalties are cleared by a successful connection, but not when Wi-Fi is switched off and on again. A device that has moved in between then keeps avoiding an access point that is now the best one.

Seen on a car tracker that switches Wi-Fi off while driving. Arriving home, its attempts failed at the edge of the range ("Auth Expired"). By the time it stood next to the nearest access point (-65 dBm), that one ranked below one much farther away.

`disable()` clears the list, which also frees its memory while Wi-Fi is off. A priority set in the configuration is not affected: it is applied again at the next scan. One set from a lambda with `set_sta_priority()` is cleared too, as a successful connection already does.

The new unit test fails without the change.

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

- esphome/esphome.io#<esphome.io PR number>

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

Tested on a Freematics ONE+ Model B (ESP32); the results are in a comment below.

## Example entry for `config.yaml`:

```yaml
# No configuration change
wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password

button:
  - platform: template
    name: Restart Wi-Fi
    on_press:
      - wifi.disable:
      - delay: 1s
      - wifi.enable:
```

## Checklist:
  - [ ] The code change is tested and works locally.
  - [x] Tests have been added to verify that the new code works (under `tests/` folder).

If user exposed functionality or configuration variables are added/changed:
  - [x] Documentation added/updated in [esphome.io](https://github.com/esphome/esphome.io).
