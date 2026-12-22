# Hardware test reports for 07 to 09

ESPHome wants the results of a hardware test as a comment on the open pull request, not in its description. Fill in the parts in angle brackets from your logs and delete what doesn't apply. Post nothing that didn't happen, and tick the pull request's **ESP32 IDF** box and "The code change is tested and works locally" only after the run.

## 07: icm426xx

> **Hardware test**
>
> Board: Freematics ONE+ Model B (ESP32, ICM-42627 on I²C at 0x68, 400 kHz), ESP-IDF, branch at `<commit>` as an external component on ESPHome `<version>`.
>
> - Setup: `<the "Chip:" and range lines from the log>`
> - Lying still: acceleration `<x, y, z>` g (magnitude `<n>`), rotation `<x, y, z>` °/s, temperature `<n>` °C
> - Turned over: the axis pointing down went from `<n>` to `<n>` g; pitch and roll followed
> - Rotated by hand: the gyroscope showed up to `<n>` °/s on the axis turned, and went back to about 0
> - Restarted without a power cut: the same values again, no errors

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
