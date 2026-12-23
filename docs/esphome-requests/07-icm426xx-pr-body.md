# What does this implement/fix?

Adds `icm426xx`, a [`motion`](https://esphome.io/components/motion/) platform for TDK InvenSense's ICM-426xx accelerometer and gyroscope sensors over I²C: acceleration, rotation and the chip's temperature, with the full-scale range and data rate of each sensor configurable, as on `lsm6ds` and `bmi270`.

The chip is identified by its `WHO_AM_I` value:

| Chip | `WHO_AM_I` | Tested on hardware |
| --- | --- | --- |
| ICM-42605 | 0x42 | No |
| ICM-42627 | 0x20 | Yes |
| ICM-42688-P | 0x47 | No |

The two untested chips use the same registers, bits and scales for everything this driver touches (checked against TDK's ICM-42688-P datasheet and Linux's `inv_icm42600` driver). Anything else is refused at setup with its ID in the log, including:

- the ICM-42686-P (0x44), whose ranges go up to 32 g and 4000 °/s, so the same register values mean different scales;
- the ICM-42607 and ICM-42670, which have a different register map in spite of the name. They have `WHO_AM_I` at the same address, so they could join this component later.

Notes for review:

- The component has the family's name, as `lsm6ds` and `bmp3xx` do, since one register map covers several chips.
- The chip keeps its power through an ESP restart, so setup selects register bank 0 before it reads the ID, then does a soft reset.
- Temperature, acceleration and rotation are read in one 14-byte burst, so they belong to the same sample.
- Until its first sample, the chip reads −32768 on every axis. `update_data()` returns `false` for that instead of publishing it.
- Not in this change: SPI, the FIFO, interrupts and wake-on-motion.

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

Tested on a Freematics ONE+ Model B (ESP32, ICM-42627 at 0x68); the results are in a comment below. The ESP8266 build is compiled in the tests but has not run on a board.

## Example entry for `config.yaml`:

```yaml
i2c:
  sda: GPIO21
  scl: GPIO22
  frequency: 400kHz

motion:
  - platform: icm426xx
    accelerometer_range: 4G
    accelerometer_odr: 100HZ
    gyroscope_range: 2000DPS
    gyroscope_odr: 100HZ

sensor:
  - platform: icm426xx
    name: Temperature
  - platform: motion
    type: acceleration_x
    name: Acceleration X
  - platform: motion
    type: gyroscope_x
    name: Gyroscope X
  - platform: motion
    type: pitch
    name: Pitch
```

## Checklist:
  - [x] The code change is tested and works locally.
  - [x] Tests have been added to verify that the new code works (under `tests/` folder).

If user exposed functionality or configuration variables are added/changed:
  - [x] Documentation added/updated in [esphome.io](https://github.com/esphome/esphome.io).
