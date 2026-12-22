# What does this implement/fix?

Dials again after a lost PPP connection when the modem is still attached to the network, instead of turning the radio off first.

Today every lost connection turns the radio off and on, so the modem registers again from scratch. In two cars that lost PPP 10 to 15 times a day while driving, coming back took from 15 seconds to 8 minutes.

<From the road test: how many lost connections found the modem still attached, how many of those a redial brought back, and how long it took.>

When an established connection is lost, the component goes back to command mode as before, then asks whether the modem is still attached (`AT+CGATT?`). If it is, it dials at once. If it isn't, or the dial fails, the modem goes through the same steps as today.

- One try per lost connection.
- `on_disconnect` and `on_connect` run as before. `on_sync` and `init_at` don't run for a redial, since the modem was not set up again.
- The cost when a redial starts PPP but gets no address is up to 50 s, the existing wait for one, before the radio is turned off as today.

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

Tested on a Freematics ONE+ Model B (ESP32, SIM7070G) while driving; the results are in a comment below. Also run on a PC against a simulated modem: ten lost connections in a row, no coverage, a refused redial, a redial without an address, and `disable()` at each point.

## Example entry for `config.yaml`:

```yaml
# No configuration change
modem:
  model: SIM7070
  rx_pin: GPIO26
  tx_pin: GPIO27
  apn: internet
```

## Checklist:
  - [ ] The code change is tested and works locally.
  - [ ] Tests have been added to verify that the new code works (under `tests/` folder).

If user exposed functionality or configuration variables are added/changed:
  - [ ] Documentation added/updated in [esphome.io](https://github.com/esphome/esphome.io).
