# Hardware test reports for 10 to 14

Comments to post on the open pull requests, as for [07 to 09](07-09-hardware-reports.md): fill in the angle brackets from your logs, delete what didn't happen, and take out network names, addresses and the APN if it's private. The components are the pull requests' changes applied to the released ESPHome (`packages/esphome-pending.yaml`'s branch), and the reports say so.

## 10: names and passwords in the log

> **Hardware test**
>
> Board: Freematics ONE+ Model B (ESP32), ESP-IDF, this change (`<commit>`) applied to ESPHome `<version>`.
>
> A network in range with the wrong password, and a fallback hotspot, at verbose level. The network's name and the hotspot's password don't appear in plain text in:
>
> - `Disconnected ssid=...`: `<the line, as the log viewer shows it>`
> - `Setting up AP`: `<the AP Password line>`
> - `Connection Params`: `<the SSID line>`
>
> The scan list still names the networks, as intended.

## 11: failed access points forgotten

> **Hardware test**
>
> Board: Freematics ONE+ Model B (ESP32), ESP-IDF, this change (`<commit>`) applied to ESPHome `<version>`. A network with `<n>` access points and the wrong password; Wi-Fi switched off and on after three minutes. `P:` in the scan list is the priority.
>
> | | Released `<version>` | With this change |
> | --- | --- | --- |
> | Last scan before `wifi.disable` | `P:<n>` | `P:<n>` |
> | First scan after `wifi.enable` | `P:<n>` | `P:0` |

## 12: a modem that refuses PPP

> **Hardware test**
>
> Board: Freematics ONE+ Model B (ESP32, SIM7070G), ESP-IDF, this change (`<commit>`) applied to ESPHome `<version>`, `<hours>` of driving.
>
> - Lost connections: `<n>`; refused PPP starts after them: `<n>`
> - Restarts by this change: `<n>`; connections that came back after one: `<n>`, `<n>` to `<n>` s after the restart
>
> ```text
> <from "Failed to enter PPP" through "PPP refused 2 times in a row; restarting the modem" to CONNECTED>
> ```

## 13: dialling again

> **Hardware test**
>
> Board: Freematics ONE+ Model B (ESP32, SIM7070G), ESP-IDF, this change (`<commit>`) applied to ESPHome `<version>`, `<hours>` of driving.
>
> | Lost connections | Still attached, dialled again | Back from that dial | Time offline then | Time offline otherwise |
> | --- | --- | --- | --- | --- |
> | `<n>` | `<n>` | `<n>` | `<n>` to `<n>` s | `<n>` to `<n>` s |

## 14: `modem.power_off`

> **Hardware test**
>
> Board: Freematics ONE+ Model B (ESP32, SIM7070G), ESP-IDF, this change (`<commit>`) applied to ESPHome `<version>` together with #23697, which switches the modem on again.
>
> - While `<searching or connected>`: `Modem switched off` `<n>` s after the action, `modem.enabled` false right after it
> - `modem.enable` afterwards: the modem answered again after one press of its power key
> - After `modem.disable`: switched off
> - With the modem already off: `Modem not answering, so it was not switched off; it may be off already`
