# 01: Drive the modem's power key

Category: **Component enhancements**. Title: `[modem] Drive the modem's power key (PWRKEY)`

## Component name

modem

## Link to component documentation on our website

https://esphome.io/components/modem/

## Describe the enhancement

Most cellular modules (SIMCom, Quectel) start switched off and switch on only after their power key (PWRKEY) is held low for a moment; the same key held longer switches them off. Many ESP32 boards wire that key to a GPIO, usually through a transistor: the LilyGO T-SIM7000G, T-SIM7070G, T-SIM7080G, T-SIM7600 and T-A7670, the Makerfabs SIM7670 board, the Freematics ONE+.

Today the modem component leaves the key to the user: its documentation shows an `on_boot` automation that pulses an output and then calls `modem.enable`. That works for the first start, but the component is the only part of the configuration that knows whether the module answers, so the automation can't:

- press again when the module doesn't answer (a missed press, a module that switched itself off on a low supply, a brown-out of the module alone);
- switch off a module that is on but has stopped answering (it ignores a short press, and the component's own recovery bytes reach a hung module to no effect);
- keep the component quiet while the module boots. On a SIM7070G the component's recovery bytes (the `+++` escape, the CMUX flush) arriving while the module was still booting left it silent until it was switched off and on again.

Proposal: an optional `power_key:` setting on `modem`:

```yaml
modem:
  model: SIM7070
  power_key: GPIO4   # the pin that holds the key
```

```yaml
modem:
  model: GENERIC
  power_key:
    pin: GPIO4
    switch_on_time: 1s    # held this long to switch the module on
    switch_off_time: 2s   # held this long to switch it off
    boot_time: 5s         # after switching it on, nothing is sent for this long
```

- The pin is *active* while the key is held: high on a board that drives the key through a transistor, `inverted: true` where the GPIO drives the key directly.
- `switch_on_time`, `switch_off_time` and `boot_time` default per model from the module's hardware design guide, and are required for `GENERIC` and a model without published timings.
- Behaviour: the component probes first, as today, so a module that is already on (the ESP32 restarted under it) is never pressed. When a whole probe pass gets no answer, it presses the key for `switch_on_time` and sends nothing for `boot_time`, then probes again. Every third press in a row without an answer is preceded by a `switch_off_time` hold that switches a hung module off, so the next press starts it afresh. Presses back off like the probes do (5 s, doubling up to a minute). A `switch_on_time` press is shorter than the module's switch-off time, so a module that is merely slow to boot isn't switched off by it.
- `modem.disable` doesn't touch the key (it turns the radio off, as today); switching the module off on `disable` could follow separately.

## Use cases

A board whose module starts switched off works with `power_key: GPIOxx` alone, with no `on_boot` automation and no timing to look up. A device that runs unattended (a vehicle tracker, a remote sensor) gets its module back when it stops answering, without a reboot or a site visit: the case the `on_boot` pulse can't cover.

## Anything else?

- Prior art: esphome/esphome#6721 had `power_pin` and `status_pin` with per-model timings until 2026-03-10, when they were removed while that pull request was cut down for review (along with NMEA and the sensors, which came back as #14683). This request brings back the power key alone, on the component as merged. A STATUS pin input could follow separately.
- Timings from the hardware design guides (PWRKEY held low):

| Model | Switch on | Switch off | UART ready after switching on | Source | Defaults (on, off, boot) |
| --- | --- | --- | --- | --- | --- |
| BG96 | ≥ 500 ms | ≥ 650 ms | ≥ 4.9 s | BG96 Hardware Design V1.4 | 500 ms, 1 s, 5 s |
| SIM800 | ≥ 1.2 s | ≥ 1.5 s (over 33 s switches it on again) | not given | SIM800 Hardware Design V1.10 | 1.2 s, 2 s, 5 s |
| SIM7000 | ≥ 1 s | ≥ 1.2 s | ≥ 4.5 s | SIM7000 Hardware Design V1.04 | 1 s, 2 s, 5 s |
| SIM7070 | ≥ 1 s | ≥ 1.2 s (12.6 s resets it) | ≥ 1.8 s | SIM7070 Hardware Design V1.03 | 1 s, 2 s, 5 s |
| SIM7080 | ≥ 1 s | ≥ 1.2 s | ≥ 2.5 s | SIM7080G Hardware Design V1.03 | 1 s, 2 s, 5 s |
| SIM7600 | ≥ 100 ms (500 ms typical) | 2.5 s to 5 s | 11 to 12 s | SIM7600 Series Hardware Design V1.06 | 500 ms, 3 s, 15 s |
| SIM7670 | not found for the SIM7670G | | | | required |

- Implemented with tests on raetha/esphome, branch `modem-power-key`, for a Freematics ONE+ Model B (SIM7070G): link the pull request once it's open.
