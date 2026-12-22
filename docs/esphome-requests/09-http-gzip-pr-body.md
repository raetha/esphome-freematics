# What does this implement/fix?

Lets the `http_request` OTA platform install gzip-compressed firmware on the ESP32, which makes the download about 30 % smaller. That matters most over a cellular modem or weak Wi-Fi. The native OTA already compresses its uploads; the ESP8266 and RP2040/RP2350 already accept a gzip file here, because their backends store it and inflate at reboot.

**Based on esphome/esphome#<decoder move PR number>, which has to merge first**: its commit is the first one here.

- **Detection:** a file whose first byte is `0x1F` is gzip (an image starts with `0xE9`), so there is no new option, and `update: platform: http_request` works with it too.
- **Window:** the file is inflated while it downloads, through the native OTA's decoder and its 4 KB window. A file made by the `gzip` command needs 32 KB and is refused with a message that says so; the documentation has a one-line Python command that makes a suitable file. On an ESP32 image the smaller window costs about one percentage point (70 % of the size instead of 69 %).
- **MD5:** the expected MD5 is that of the file as served, as for an uncompressed file, and is checked before the image is accepted. The gzip trailer's CRC is not checked separately, since the MD5 covers the whole file.
- **Memory:** about 6 KB while updating, from PSRAM where there is some, freed afterwards.
- **Flash:** 3.3 to 3.4 KB more on an ESP32 with `ota: platform: http_request` and the native OTA; no static RAM.
- **Errors:** an unsuitable or damaged file ends in the new code `0x13` (`OTA_INFLATE_ERROR`), and the update is aborted as for other errors.

The download loop moved into `read_firmware_()` so that both paths share its timeout, progress and MD5 handling. The path for an uncompressed file otherwise does what it did, except that the first chunk is now read before the backend's `begin()`.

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

Tested on a Freematics ONE+ Model B (ESP32); the results are in a comment below. Also run end to end on the `host` platform: plain and gzip files, a wrong MD5, a 32 KB window, a truncated file, a lost connection, a stalled server and a damaged file.

## Example entry for `config.yaml`:

```yaml
http_request:

ota:
  - platform: http_request

button:
  - platform: template
    name: Update
    on_press:
      - ota.http_request.flash:
          url: https://example.com/firmware.ota.bin.gz
          md5_url: https://example.com/firmware.ota.bin.gz.md5
```

## Checklist:
  - [ ] The code change is tested and works locally.
  - [x] Tests have been added to verify that the new code works (under `tests/` folder).

If user exposed functionality or configuration variables are added/changed:
  - [x] Documentation added/updated in [esphome.io](https://github.com/esphome/esphome.io).
