# Requests for ESPHome

What this project offers ESPHome, each in the form ESPHome asks for, ready to paste once the owner decides to post it. 01 and 07 are posted so far. 01 to 06 are about the `modem` component; 07 to 09 are the motion sensor and compressed updates, whose branches are built ([07-09-pr.md](07-09-pr.md)), and 10 to 14 are Wi-Fi and modem fixes, built too. **What to test and submit, in order: [10-14-pr.md](10-14-pr.md).** The plan behind them is in [plan.md](../plan.md) → "Upstream ESPHome": the owner first wanted them to go one at a time after 01, and on 2026-12-22 to have every one that makes sense built and staged, to test and submit over the following days.

Feature requests go to [esphome/feature-requests](https://github.com/esphome/feature-requests/discussions) as a discussion in the "Component enhancements" category, whose form asks for the component's name, its documentation link, the enhancement, use cases and anything else. Bugs go to [esphome/esphome](https://github.com/esphome/esphome/issues/new/choose) with its bug report form. Search the discussions first and vote on an existing request instead of opening a duplicate. Text that names a person's GitHub handle notifies them once posted: the drafts name people without the `@`.

A pull request follows ESPHome's [template](https://github.com/esphome/esphome/blob/dev/.github/PULL_REQUEST_TEMPLATE.md), with the documentation as its own pull request in [esphome/esphome.io](https://github.com/esphome/esphome.io). As each change ships and this project's minimum ESPHome version passes it, the matching option leaves `modem_supervisor`.

| # | Request | Kind | Status | Before posting |
| --- | --- | --- | --- | --- |
| 01 | [Drive the modem's power key](01-power-key.md) | Feature request and pull request | Opened 2026-12-01: esphome/esphome#23697 (code) and esphome/esphome.io#8336 (docs), from branch `modem-power-key` on the owner's forks; texts in [01-power-key-pr.md](01-power-key-pr.md) | Review; then the board package's own power key script goes once the minimum ESPHome version includes it |
| 02 | [Restart a module the ESP32 restarted under](02-restart-after-esp-restart.md) | Feature request | Dropped 2026-12-22 | 12 handles the refused PPP it was for, without restarting a module that has nothing wrong |
| 03 | [Restart a module that keeps failing to start PPP](03-restart-after-failed-ppp.md) | Feature request | Became 12 | - |
| 04 | [Patience for a new SIM's first registration](04-first-registration.md) | Feature request | Dropped 2026-12-22 | `reboot_timeout: 0s` covers it in ESPHome; what restarted a searching module was this project's own watchdog |
| 05 | [The reply to `modem.send_at` in an automation](05-send-at-reply.md) | Feature request | Set aside | Nothing here needs it |
| 06 | [Network type shows HSPA on an LTE-M SIM7000/7070/7080](06-network-type-sim7070.md) | Bug report | Dropped 2026-12-22 | Nothing to report any more: ESPHome now refuses that sensor on these models |
| 07 | [The ICM-426xx motion sensors](07-09-pr.md) | Pull request, with docs | Opened 2026-12-23, after its bench test: esphome/esphome#24698 (code) and esphome/esphome.io#8565 (docs) | Review |
| 08 | [The deflate decoder shared between OTA platforms](07-09-pr.md) | Pull request | Built and reviewed 2026-12-22 | A bench test on a dongle |
| 09 | [Compressed firmware over HTTP](07-09-pr.md) | Pull request, with docs | Built and reviewed 2026-12-22 | 08 merged, then a rebase; a bench test on a dongle |
| 10 | [Network names and the hotspot's password hidden in the log](10-14-pr.md) | Pull request | Built and reviewed 2026-12-22 | A bench test on USB |
| 11 | [Failed access points forgotten when Wi-Fi is disabled](10-14-pr.md) | Pull request, with docs | Built and reviewed 2026-12-22 | The same bench test |
| 12 | [A modem that refuses PPP restarted](10-14-pr.md) | Pull request | Built and reviewed 2026-12-22 | A few days' driving |
| 13 | [Dialling again without registering again](10-14-pr.md) | Pull request | Built and reviewed 2026-12-22 | The same driving, and only if it shows that it works |
| 14 | [`modem.power_off`](10-14-pr.md) | Pull request, with docs | Built and reviewed 2026-12-22 | A bench test on USB |

Not requested: the module's settings at each start (`first_answer_commands`, `settings` in `modem_supervisor`). ESPHome's `init_at` already sends commands at every sync and `baud_rate` sets `AT+IPR`; if a bench test shows that sending the network modes and bands at every resync doesn't restart the module's search, the board package moves to `init_at` and those two options go, with nothing to ask upstream.
