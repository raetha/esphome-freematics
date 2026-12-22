# What does this implement/fix?

Adds a `modem.power_off` action, which disconnects the modem and then switches it off with the power-down command of its model.

A battery device has to switch its modem off before deep sleep: a modem left on with its radio off still draws far more than the sleeping ESP32. Today that takes `modem.disable`, a guessed delay, `modem.send_at` with the right command, and another guessed delay. The `send_at` also logs a failure each time, because a SIM7070 answers `NORMAL POWER DOWN` instead of `OK`. esp_modem already knows each model's command and answer, so the action uses its `power_down()`.

- `modem.enabled` stays true until the command has gone out and been answered, so `wait_until` can wait for exactly that before deep sleep.
- `modem.enable` afterwards probes the modem as usual. The modem needs its power key to start again, which the board's automation presses today, or `power_key` from #23697 would.
- A modem that doesn't answer is left alone, with a warning.
- `GENERIC` sends esp_modem's default, `AT+QPOWD=1`, which Quectel modems use. The documentation says so.
- The code is only compiled when the action is used.

## Types of changes

- [ ] Bugfix (non-breaking change which fixes an issue)
- [x] New feature (non-breaking change which adds functionality)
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

Tested on a Freematics ONE+ Model B (ESP32, SIM7070G); the results are in a comment below. Also run on a PC against a simulated modem: while connected, searching, disabled, never enabled and silent, called twice, and enabled again before the command went out.

## Example entry for `config.yaml`:

```yaml
modem:
  model: SIM7070
  rx_pin: GPIO26
  tx_pin: GPIO27
  apn: internet

deep_sleep:
  id: sleeper

button:
  - platform: template
    name: Sleep
    on_press:
      - modem.power_off:
      - wait_until:
          condition:
            not:
              modem.enabled:
          timeout: 30s
      - deep_sleep.enter:
          id: sleeper
          sleep_duration: 1h
```

## Checklist:
  - [ ] The code change is tested and works locally.
  - [x] Tests have been added to verify that the new code works (under `tests/` folder).

If user exposed functionality or configuration variables are added/changed:
  - [x] Documentation added/updated in [esphome.io](https://github.com/esphome/esphome.io).
