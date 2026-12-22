# What does this implement/fix?

Moves the deflate decoder from the `esphome` OTA platform to the shared `ota` component, so another OTA platform can use it. No behaviour change.

- `esphome/ota/ota_esphome_inflate.{c,h}` become `ota/ota_inflate.{c,h}`; the decoder itself is unchanged.
- `OTA_INFLATE_WINDOW_SIZE` moves from `ota_esphome.h` into the decoder's header.
- `enable_deflate()` moves to `ota/__init__.py` with the source file filter. It now skips the ESP8266 and RP2040/RP2350 itself, which inflate at reboot, so a caller doesn't have to know that.
- The decoder's unit tests, the path in `script/ci-custom.py` and the include in the `hardware-test` skill's inflate benchmark follow it.

The first user is the pull request that makes `http_request`'s OTA platform accept gzip-compressed firmware on the ESP32: <link once open>. This part is separate so that it can be reviewed as the plain move it is.

The two functions were not documented for external components, and the names of the C functions stay the same; an external component that included `ota_esphome_inflate.h` needs the new path.

## Types of changes

- [ ] Bugfix (non-breaking change which fixes an issue)
- [ ] New feature (non-breaking change which adds functionality)
- [ ] New developer-facing feature (adds functionality for component developers; no end-user configuration change)
- [ ] Breaking change (fix or feature that would cause existing functionality to not work as expected) — [policy](https://developers.esphome.io/contributing/code/#what-constitutes-a-c-breaking-change)
- [ ] Developer breaking change (an API change that could break external components) — [policy](https://developers.esphome.io/contributing/code/#what-is-considered-public-c-api)
- [ ] Undocumented C++ API change (removal or change of undocumented public methods that lambda users may depend on) — [policy](https://developers.esphome.io/contributing/code/#c-user-expectations)
- [x] Code quality improvements to existing code or addition of tests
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

Tested on a Freematics ONE+ Model B (ESP32) with a compressed native OTA upload; the results are in a comment below.

## Example entry for `config.yaml`:

```yaml
# No configuration change
ota:
  - platform: esphome
```

## Checklist:
  - [ ] The code change is tested and works locally.
  - [x] Tests have been added to verify that the new code works (under `tests/` folder).

If user exposed functionality or configuration variables are added/changed:
  - [ ] Documentation added/updated in [esphome.io](https://github.com/esphome/esphome.io).
