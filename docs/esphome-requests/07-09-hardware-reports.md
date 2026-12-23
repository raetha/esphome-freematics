# Hardware test reports for 07 to 09

ESPHome wants the results of a hardware test as a comment on the open pull request, not in its description. Fill in the parts in angle brackets from your logs and delete what doesn't apply. Post nothing that didn't happen, and tick the pull request's **ESP32 IDF** box and "The code change is tested and works locally" only after the run.

## 07: icm426xx

Filled in from the owner's runs of 2026-12-23; ready to post on [esphome/esphome#24698](https://github.com/esphome/esphome/pull/24698).

> **Hardware test**
>
> Board: Freematics ONE+ Model B (ESP32 rev 1.0, ICM-42627 on I²C at 0x68, 400 kHz), ESP-IDF 6.1.1, this branch at `bdbfe01a5` as an external component on ESPHome 2026.12.2. ±4 g, ±2000 °/s, both at 100 Hz, `update_interval: 1s`, no calibration.
>
> Setup, the same at all five starts: `Chip: ICM-42627`, no errors.
>
> | Position | Acceleration x, y, z (g) | Magnitude | Rotation x, y, z (°/s) | Roll |
> | --- | --- | --- | --- | --- |
> | Lying still | 0.018, -0.006, -0.986 | 0.987 | 0.29, 0.60, 0.06 | -180° |
> | Turned over | -0.018, 0.010, 1.015 | 1.015 | 0.23, 0.52, 0.10 | 1° |
> | On its side | 0.007, 0.998, 0.005 | 0.998 | 0.37, 0.58, 0.06 | 90° |
> | Still again, after a restart | 0.020, -0.009, -0.987 | 0.987 | 0.29, 0.57, 0.07 | -180° |
>
> - Averages of 4 to 14 readings, one a second. X was checked by hand both ways too (+1.00 and -0.95 g), with pitch at -79° and 77°.
> - Turned by hand: up to 561 °/s on X and 314 °/s on Y, back to the resting values once still.
> - Temperature 40.0 to 41.4 °C, steady (inside a closed case).
> - The restarts reset the ESP32 without cutting the sensor's power; readings came at the first update, with the same values.
> - `motion took a long time for an operation (74 ms)` shows only with verbose logging: each update then prints about 20 lines at 115200 baud. It doesn't show at debug level.

## 08: the decoder move

> **Hardware test**
>
> Board: Freematics ONE+ Model B (ESP32), ESP-IDF, branch at `<commit>`.
>
> - Native OTA with compression, twice in a row: `<the upload's size and time lines>`; the device restarted into the new image each time

## 09: gzip over HTTP

> **Hardware test**
>
> Board: Freematics ONE+ Model B (ESP32), ESP-IDF, branch at `<commit>`, files served by Python's `http.server`.
>
> | File | Bytes sent | Result | Time |
> | --- | --- | --- | --- |
> | `firmware.ota.bin` | `<n>` | restarted into the new image | `<n>` s |
> | `firmware.ota.bin.gz` (4 KB window) | `<n>` | restarted into the new image | `<n>` s |
> | the same with the wrong MD5 | `<n>` | refused, `<the MD5 mismatch line>`, kept running | |
