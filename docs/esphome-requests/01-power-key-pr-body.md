# What does this implement/fix?

Adds an optional `power_key` setting to `modem` for boards whose modem starts switched off and needs its power key (PWRKEY) pressed, as on the LilyGO T-SIM7000G/7070G/7080G/7600, T-A7670, the Makerfabs SIM7670 board and the Freematics ONE+. Today the docs suggest an `on_boot` pulse, which can't press again when the modem stops answering, and the component's recovery bytes can reach a modem that is still booting.

- The component probes first, as before, so a modem that is already on (the ESP32 restarted under it) is never pressed.
- When a whole probe pass gets no answer, it holds the key for `switch_on_time`, then sends nothing (not even `send_at()`) for `boot_time`, and probes again.
- Every third press in a row without an answer is preceded by a `switch_off_time` hold, which switches off a modem that is on but hung (it ignores a short press), so the press after it starts the modem afresh. On a modem that is off, that hold starts it instead, which also ends the silence.
- The first press goes out at once; later ones wait like the probes do (doubling up to a minute). Each later press is preceded by one `AT`, so a modem that finished booting during the wait isn't pressed (the third press would switch it off). An answer, or a new `enable()`, starts the count over.
- Before the first press, a silent modem is expected (it's switched off), so its probes log at debug, at every baud rate tried, instead of the wiring warning and the "Modem not responding" fault; once a press has gone unanswered they apply as before.
- `switch_on_time` must be shorter than `switch_off_time` and, for a model with known timings, than the guide's shortest hold that switches it off (both validated), so a press never switches off a modem that is only slow to boot.
- The pin is active while the key is held: high on boards that drive the key through a transistor, as the docs' `on_boot` example assumes; `inverted: true` where the GPIO drives the key directly. It's an internal pin, since the modem task holds it.
- `modem.disable` doesn't use the key; it turns the radio off as before.

The times default per model from the hardware design guides; `GENERIC` and `SIM7670` (no SIM7670G guide found) need all three:

| Model | `switch_on_time` | `switch_off_time` | `boot_time` | Guide (PWRKEY low to switch on / off, UART ready) |
| --- | --- | --- | --- | --- |
| BG96 | 500 ms | 1 s | 5 s | BG96 V1.4: ≥ 500 ms / ≥ 650 ms, ≥ 4.9 s |
| SIM800 | 1.2 s | 2 s | 5 s | SIM800 V1.10: ≥ 1.2 s / ≥ 1.5 s |
| SIM7000 | 1 s | 2 s | 5 s | SIM7000 V1.04: ≥ 1 s / ≥ 1.2 s, ≥ 4.5 s |
| SIM7070 | 1 s | 2 s | 5 s | SIM7070 V1.03: ≥ 1 s / ≥ 1.2 s, ≥ 1.8 s |
| SIM7080 | 1 s | 2 s | 5 s | SIM7080G V1.03: ≥ 1 s / ≥ 1.2 s, ≥ 2.5 s |
| SIM7600 | 500 ms | 3 s | 15 s | SIM7600 V1.06: 500 ms typical / 2.5 to 5 s, 11 to 12 s |

`boot_time` is at least 5 s: a SIM7070G that received the recovery bytes while it was still booting stayed silent until it was switched off.

Also in this change: the wait after the SIM restart (#23166) and the new boot wait share one mechanism, `keep_quiet_()`, in place of `sim_restart_pending_`. The SIM restart's 10 s wait now starts when `AT+CFUN=1,1` has been sent rather than just before, up to a second later.

The holds block the modem task (up to `switch_off_time` + 3 s + `switch_on_time`, 18 s at the schema's limits, 6 s with the SIM7070's defaults), and `disable()` takes effect after them and after the boot wait: a modem the key has just switched on is then synced and, if it answers, has its radio turned off like any other, rather than being left registering while the component reports it disabled. The main loop isn't affected.

Prior art: #6721 had `power_pin` and `status_pin` until they were taken out on 2026-03-10, when that pull request was cut down for review. This brings back the power key alone, on the component as merged; a STATUS input could follow separately.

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
- [x] ESP32 IDF
- [ ] ESP8266
- [ ] RP2040/RP2350
- [ ] BK72xx
- [ ] RTL87xx
- [ ] LN882x
- [ ] nRF52840

Tested on a Freematics ONE+ Model B (ESP32, SIM7070G, the key driven through a transistor on GPIO27) with the SIM7070's defaults, logging to its microSD card:

- After a power-on, the modem silent: one press (1000 ms), and the modem answered at the first probe after the 5 s boot wait, 6 s after the press.
- After an ESP32 restart with the modem left on, and after flashing over USB with the modem on: it answered at once, with no press.
- After `AT+CPOWD=1` (`NORMAL POWER DOWN`): the next probe pass got no answer, one press, and the modem answered 6 s later.
- Not exercised on hardware: the switch-off hold every third press. This SIM7070G switched on even with a 50 ms press, so no press went unanswered.

## Example entry for `config.yaml`:

```yaml
modem:
  model: SIM7070
  apn: internet
  rx_pin: GPIO35
  tx_pin: GPIO2
  power_key: GPIO27
```

A model without default timings:

```yaml
modem:
  model: GENERIC
  apn: internet
  rx_pin: GPIO26
  tx_pin: GPIO27
  power_key:
    pin:
      number: GPIO4
      inverted: true
    switch_on_time: 500ms
    switch_off_time: 3s
    boot_time: 15s
```

## Checklist:
  - [x] The code change is tested and works locally.
  - [x] Tests have been added to verify that the new code works (under `tests/` folder).

If user exposed functionality or configuration variables are added/changed:
  - [x] Documentation added/updated in [esphome.io](https://github.com/esphome/esphome.io).
