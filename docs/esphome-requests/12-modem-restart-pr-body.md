# What does this implement/fix?

Restarts a modem that keeps refusing to start PPP.

After a lost connection, a SIM7070G can end up answering every AT command and registering on the network while refusing every PPP start. The component then repeats `Failed to enter PPP. Resetting modem.` for as long as the modem has power. "Resetting" there turns the radio off and on, which doesn't change the modem's state, and `reboot_timeout` restarts the ESP32 but not the modem. On two devices in cars, 13 of 13 lost connections on one morning only came back after `AT+CFUN=1,1` (on 2026.11.1). It still happens on 2026.12: <from the road test: N of M lost connections were refused>.

After two refused starts in a row, the component now sends `AT+CFUN=1,1` once the modem answers again, and waits 10 s before it talks to it, as it does when a SIM stays unready (#23166).

- Only a refused start counts. A modem without coverage, or one that starts PPP and gets no address, is never restarted for this.
- The number of refusals before the next restart doubles after each restart that brings no connection, up to 32. A connection or `modem.disable` starts it over.
- No configuration option, like the restart for the SIM.

I left the similar restart for the SIM alone, because the open #23697 changes that code; the two pull requests merge cleanly in either order.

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

Tested on a Freematics ONE+ Model B (ESP32, SIM7070G) while driving; the results are in a comment below. Also run on a PC against a simulated modem: refused starts, a restart the modem refuses, `disable()` during the restart, no coverage, and PPP without an address.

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
