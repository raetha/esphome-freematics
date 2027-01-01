# Developing ESPHome Freematics

## Layout

| Path | What |
| --- | --- |
| `packages/freematics-oneplus-b.yaml` | The board package every device config pulls in; its `esphome: project: version` is the release version |
| `packages/cars/*.yaml` | What one car broadcasts on its OBD port, for `obd-read.yaml` ([vehicle-data.md](vehicle-data.md)) |
| `packages/car-capture.yaml`, `examples/car-capture.yaml`, `scripts/car_file.py`, `.github/workflows/car-support.yml` | Adding a car from one drive: the capture, the script that writes the car's file from it, and the workflow that runs it on a "Car support" issue and opens the pull request ([adding-a-car.md](adding-a-car.md)) |
| `packages/uplink-*.yaml` | One uplink package per configuration ([configurations.md](configurations.md)) |
| `components/freematics_link/` | The co-processor link component (GNSS, battery voltage, version, a time source); `link_parse.h` is plain C++, tested on the host |
| `components/modem_supervisor/` | When to restart the cellular module and when to leave it searching (a SIM's first registration), and the settings it's sent, around ESPHome's `modem` component; `supervisor.h` is plain C++, tested on the host |
| `components/trip_tracker/` | One car's trips, decided once for every uplink; `trip.h` is plain C++, tested on the host |
| `components/tracker_uplink/` | The core every uplink shares, with no configuration of its own: one server's sampling (`tracker.h`), its records (`record.h`) and queue (`backlog.h`), when a batch goes (`send_timer.h`), and the interface a transport implements (`transport.h`); a transport component extends its `UPLINK_SCHEMA` and calls `new_uplink()` |
| `components/teltonika_uplink/` | An uplink to a tracking server (Traccar, say) in Teltonika's formats over UDP; `teltonika.h` is the codec |
| `components/compact_gps_uplink/` | An uplink to Home Assistant's Compact GPS Tracker integration: compact batches to its webhook (ESP-IDF's HTTP client in a task of its own), and its requests (log upload and clear, restart, firmware updates); `compact.h` is the format |
| `components/icm426xx/` | The motion sensor, a platform of ESPHome's `motion` (`motion: - platform: icm426xx`: acceleration and rotation through `motion`'s sensors, axis map and calibration), with the chip's temperature, a movement binary sensor, every sample to listeners in `motion`'s axes, and wake-on-motion before deep sleep; `movement.h` is plain C++, tested on the host |
| `components/crash_detection/` | Crashes (8 km/h within 150 ms) and rollovers from the motion sensor's samples, armed during trips; `crash.h` is plain C++, tested on the host |
| `components/obd_bench/` | Testing (`packages/bench-obd.yaml`) and capturing a car (`packages/car-capture.yaml`): borrows the co-processor from `freematics_link` inside a normal configuration; `bench.h` and `capture.h` are plain C++, tested on the host |
| `components/sd_card/`, `components/file_queue/`, `components/file_logger/` | Generic: the microSD card, a fixed-record file queue that survives resets, the log written to a file (read by an uploader) |
| `examples/` | A complete device config per configuration, pasteable on its own: packages and components come from GitHub (`url:`, `github://`), never `!include`. CI builds each from the checkout instead (`scripts/localize.py`) with `examples/secrets.example.yaml` |
| `docs/plan.md` | Status, decisions and open work: keep it current |
| `docs/hardware.md`, `docs/networking.md` | Hardware facts and sources; Wi-Fi/LTE/WireGuard and data use |
| `docs/backlog.md`, `docs/audits.md` | Ideas set aside; review records |
| `scripts/release.py`, `scripts/markdown.py`, `scripts/localize.py`, `scripts/example_settings.py`, `scripts/esphome_pending.py` | CI's changelog, version, test build and release-notes helpers; the Markdown line check; an example rewritten to use this checkout; the examples' list of optional settings; ESPHome's components with this project's pending changes |
| `tests/` | Tests for the scripts and workflows, `test_freematics_link.py`, which checks the co-processor reply parsing, and `test_tracker_uplink.py`, which builds `tests/cpp/codec_cli.cpp` with the host's C++ compiler and checks the encoders against a mirror of Traccar's decoder and a copy of the Home Assistant integration's (`tests/compact.py`), the tracking filter and the record queue, and `test_icm426xx.py`, which checks the motion analysis (`tests/cpp/motion_cli.cpp`); `tests/components/` holds ESPHome-style component test configs |
| `.clang-format`, `.clang-tidy` | ESPHome's C++ rules, copied from esphome/esphome |

`record.h`, `tracker.h`, `backlog.h`, `send_timer.h`, `teltonika.h` and `compact.h` are plain C++ with no ESPHome dependencies, tested on the host.

## Setup and testing

```sh
python3 -m venv .venv && . .venv/bin/activate
pip install -r requirements-dev.txt
pytest tests/
ruff check scripts/ tests/ components/ && ruff format --check scripts/ tests/ components/
clang-format --dry-run --Werror $(git ls-files 'components/*.h' 'components/*.cpp' 'tests/cpp/*.cpp')
clang-tidy --quiet tests/cpp/tidy.cpp --header-filter='components/.*' -- -std=gnu++20 $(printf -- '-I %s ' components/*/)
python3 scripts/markdown.py --check $(git ls-files '*.md')
python3 scripts/release.py check
python3 scripts/example_settings.py --check   # the examples list every package substitution (run without --check to rewrite them)
python3 scripts/localize.py examples/tracking-server-and-ha.yaml build/local   # an example, using this checkout
cp examples/secrets.example.yaml build/local/secrets.yaml   # build/ is git-ignored
esphome config build/local/tracking-server-and-ha.yaml
esphome compile build/local/tracking-server-and-ha.yaml              # first run downloads ESP-IDF (~1 GB)
```

Claude sessions can compile too: the owner let Espressif's and PlatformIO's download hosts through the session proxy. Lambdas are C++, so YAML with lambdas isn't done until a compile passes.

Against a real Traccar server: download Traccar's platform-independent release (`traccar-other-<version>.zip` from its GitHub releases; it needs Java 17 or later), set `protocols.enable` to `teltonika` in `conf/traccar.xml`, start it with `java -jar tracker-server.jar conf/traccar.xml`, create a user while there is none (`POST /api/users` on port 8082; Traccar wants an email as its login, so a first try with another name turns registration off) and a device with the identifier `test` (`POST /api/devices`), then run `TRACCAR_UDP=127.0.0.1:5027 TRACCAR_API=http://<email, its @ as %40>:<password>@127.0.0.1:8082 pytest tests/test_traccar_server.py` (`TRACCAR_API` adds the check of the names Traccar gives codec 8's values; it sets the `test` device's model to FMB003).

Testing on hardware follows [bench-tests.md](bench-tests.md), one thing per test: on the bench first (12 V into the OBD plug, a USB cable for logs), then in one car, then the other. Keep a backup of each dongle's stock flash. Two things that mislead in the logs: an update that loses power in its first minute is rolled back at the next start ("OTA rollback detected"), so check which build is running; and a crash report waits for the next log viewer, across restarts and updates ("captured by a different firmware build"), so the card's log says when it happened, not the report.

## Component checklist

ESPHome has no quality scale like Home Assistant's. What it has are the [rules for components](https://developers.esphome.io/contributing/code/) in its developer docs, enforced by its CI, and a [layout for component tests](https://developers.esphome.io/architecture/ci/component_tests/). Every component here meets them, checked before it's merged:

- [ ] **Style:** ESPHome's `.clang-format` and `.clang-tidy` (copied to the repository root; CI runs both, clang-tidy on the plain C++ headers through `tests/cpp/tidy.cpp`), and ruff for the Python. An `if`, `for` or `else` whose body is only a log call gets braces: below the build's log level the call compiles to nothing, and GCC warns of an empty body (the examples log at INFO, so `ESP_LOGD`, `ESP_LOGV` and `ESP_LOGCONFIG` all vanish).
- [ ] **Python:** `DOMAIN` matching the folder name; `CONF_` constants for keys; optional settings optional, with defaults that match the docs; actions that take a bare ID where that's natural (`tracker_uplink.flush: traccar`).
- [ ] **No blocking:** nothing in `setup()` or `loop()` waits longer than a few milliseconds; network lookups are asynchronous.
- [ ] **No heap allocation after `setup()`:** queues and buffers are sized from the configuration and allocated once.
- [ ] **Timing** from `App.get_loop_component_start_time()`, not `millis()`.
- [ ] **Classes** `final` unless something derives from them; members `protected`, ending in `_`, used as `this->member_`.
- [ ] **`dump_config()`** prints the configuration, nothing that changes at run time.
- [ ] **Host tests** for the logic that doesn't need ESPHome (encoders, filters, queues), kept in plain headers with no ESPHome dependencies, built with g++ by `pytest` (`tests/cpp/`).
- [ ] **A component test config,** `tests/components/<component>/test.esp32-idf.yaml`, using every option and automation; CI compiles it. A component that touches the network builds with Wi-Fi alone (the other component tests have no cellular) and without Wi-Fi, on cellular alone: `tests/components/compact_gps_uplink/test.cellular.esp32-idf.yaml` has no `wifi:` (code that needs Wi-Fi sits behind `USE_WIFI`; a network header that didn't went unnoticed until 2026-12-19, since every other configuration has Wi-Fi).
- [ ] **Docs:** its options and behavior in the docs here, and a changelog line.
- [ ] **Generic where it can be:** a component meant for other boards (see [plan.md](plan.md) → "Generic components") names no Freematics hardware or setting in its code, schema, defaults, log lines or test config; what this dongle needs goes in the board package. Comments may say what it's been tested on.
- [ ] **For this project:** its data use weighed and written down, and nothing sent to the vehicle bus.

## Vehicle safety

The stock firmware triggered warnings on both cars, most likely through its OBD requests (detecting the protocol on the live bus, and asking every second). So by default nothing is sent to the vehicle bus: only commands the co-processor answers itself (`ATI`, `ATRV`, the GNSS commands; [hardware.md](hardware.md) lists them). The one exception is opt-in: `obd-read.yaml` asks for standard values with read-only requests (services 01, 03, 07, 09 and 0A), the bus found with one `0100` on each 500 kbit/s format, a few requests a second apart a minute into each trip and every 5 minutes, never on USB power ([vehicle-data.md](vehicle-data.md)). Capturing a car (`car-capture.yaml`, also opt-in) sends about 20 requests of the same kind, once, standing still. Never writes, clearing codes or manufacturer requests.

## Changelog

`CHANGELOG.md`'s `[Unreleased]` section is release notes for people using the package, not a development log.

- **One line per paragraph or list item**, in every Markdown file: the renderer wraps it. CI checks it (`scripts/markdown.py --check`; without `--check` it joins the lines).
- **Open with a summary**: a few sentences under the version heading saying why the release matters, before the first `###` section.
- **Never edit an already-released section**; CI compares them with `main`'s.
- **Describe the net difference for a user, not the journey**: something broken and fixed within one unreleased cycle gets no `Fixed` entry.
- **Changes with no user-facing effect** (dependencies, tooling, CI) go under `### Internal`.
- **Credit contributors:** a change taken from someone's pull request, or a car's capture they sent, names them in its line: `thanks to @login ([#N](link))`.
- Sections are headed `## [X.Y.Z] - YYYY-MM-DD` ([Keep a Changelog](https://keepachangelog.com/)). Each released section is also its GitHub release's notes, and `[Unreleased]` is the current test build's.

## Versioning

Semantic versioning. Before 1.0.0, a change that makes existing device configs need editing (a renamed substitution, entity or id) is a minor bump; anything else a patch.

**`dev` holds the expected next version** in the board package's `esphome: project: version`. When the first change after a release lands on `dev`, the version moves to what that change calls for; a later change that calls for more raises it. Changes users don't get (docs, CI, tooling) don't move it. The changelog stays `[Unreleased]` until the release pull request dates it.

## Branches and releases

| Branch | What goes there | What a push does |
| --- | --- | --- |
| `main` | Releases only: one squash-merged pull request per release. Never pushed to directly. | Releases the version if it has no tag yet; deletes test builds; resets `dev` (sync-dev). |
| `dev` | Adopted work, and Dependabot's updates. `[Unreleased]` is kept current here. | Publishes a test build when `packages/` or `components/` changed. |
| `try/<topic>` | Experiments that may be dropped. Branched from `dev`. | Nothing by itself: open a pull request into `dev` (never a draft) to run CI. |

Adopted `try/` work is squash-merged into `dev`; ideas dropped for good get a line in [backlog.md](backlog.md).

Day to day:

1. Claude runs `dev`: small, safe changes are committed to it directly; anything else goes on a `try/<topic>` branch with a pull request into `dev`, which Claude squash-merges once CI is green. Either way the `[Unreleased]` line comes with the change and the checks above pass.
2. The owner builds the test build (the package `ref` pinned to its tag, or `dev`) and tries it on the bench or in a car.
3. `dev` stays releasable: a change that needs the owner's decision first waits on its `try/` branch until they've seen it.
4. Each step updates [plan.md](plan.md)'s status and open work. Development notes go once their task or test is done: what still applies moves to the page for its subject, and git keeps the rest. Notes on a change offered to ESPHome stay until it's accepted; then the changelog and the commit are enough.

Releasing (the owner decides when):

1. On a branch from `dev`, rename `[Unreleased]` to `[X.Y.Z] - YYYY-MM-DD` with a fresh empty `[Unreleased]` above, check the package's version is `X.Y.Z`, update the compare links, and point any example still on `dev` at `main` (`examples/car-capture.yaml`, until 0.2.0). A review per [audits.md](audits.md) comes first.
2. Open the release pull request into `main`, titled "ESPHome Freematics X.Y.Z", with the new changelog section as its body.
3. Squash-merge it. CI tags `X.Y.Z` (no leading "v"), publishes the release with the changelog section as notes, deletes the test builds, and resets `dev` to `main`.

No tags are pushed by hand. CI refuses a pull request into `main` whose version has no dated changelog section (a merge into `main` that releases nothing needs `dev` back on the released version).

### What CI does

`.github/workflows/build.yml`, on every push and pull request (and by hand from the Actions tab):

- `scripts/release.py check`: `CHANGELOG.md` has `[Unreleased]`; into and on `main`, also a dated section for the package's version; released sections match `main`'s.
- The Markdown line check, ruff, clang-format and clang-tidy, and `pytest tests/` (including the host build of the Traccar uplink's plain C++).
- `esphome config` on every example, rewritten by `scripts/localize.py` to use the checkout rather than GitHub, and on every component test in `tests/components/`; `esphome compile` on the component tests and on the examples that cover the rest (`COMPILE` in the workflow says which and why), with the ESP-IDF toolchain cached per ESPHome version. Each build's flash and static RAM go to the run's summary.
- `CI passed`: a gate job that passes only when every check above did, the one status check the `main` ruleset requires.

Then, on `main`, the release and sync-dev jobs; on `dev`, the test build. Every checkout uses `persist-credentials: false` except sync-dev's, the one job that pushes. `tests/test_workflows.py` checks permissions on every job, actions pinned to commit SHAs, no `${{ }}` inside `run:` scripts, credentials dropped, and `CI passed` depending on every check job.

### Test builds

A push to `dev` that changes `packages/` or `components/` since the last test build publishes a GitHub pre-release tagged `<expected next version>-dev.<n>` (right after a release, `<next patch>-dev.<n>`), with the `[Unreleased]` section as notes and no assets: a device config pins it as its package `ref`. `<n>` counts test builds of that version. Older test builds are deleted. To publish one anyway, run the Build workflow by hand on `dev`.

### Repository settings

The owner sets these (sessions can't read most of them):

- **Settings → Rules → Rulesets:** one for `main` (target the default branch), enforcement **Active**: no deletion, no force pushes, a pull request before merging, squash only, no required approvals, **Require status checks:** `CI passed`; **Require code scanning results:** CodeQL (its default setup).
- **Settings → Branches:** a classic branch protection rule for `dev`: nothing required, deletions not allowed, **force pushes allowed** (sync-dev resets `dev` after a release).
- **Settings → General → Pull Requests:** squash merging only; **Automatically delete head branches** on.
- **Settings → Actions → General → "Allow GitHub Actions to create and approve pull requests":** on, for the Car support workflow's pull requests. Without it a car's comment still comes, and its branch (`cars/issue-<n>`), but no pull request.
- The default branch stays `main`.

## Dev builds on pending changes

While ESPHome reviews this project's pull requests, the cars run their code, so what the maintainers change is tested by normal use before it's released:

1. `esphome-pending.json` lists each change: its branch on `raetha/esphome`, the component it changes and its pull request's number once it's open. The maintainers push their adjustments to that same branch.
2. `scripts/esphome_pending.py` takes the newest released ESPHome's own copy of each component and applies the branches' changes to it, in the list's order. So a device needs nothing but the released ESPHome.
3. The **ESPHome pending changes** workflow does that every day, on a push to `dev` that changes the list, and by hand. When something changed, it compiles the owner's configuration with it, then replaces the `esphome-pending` branch. If a change no longer applies or compile fails, the branch stays as it was and the run fails: rebase the branch on `raetha/esphome`. GitHub runs the schedule and the button only once the workflow is on `main`.
4. `packages/esphome-pending.yaml`, last in a device's list of packages, uses that branch and hands over to ESPHome what this project does itself today. It's for testing: it's in no example, and a release never needs it.

When a change ships, take it out of the list, raise the minimum ESPHome version, and move what the package does for it into the package it belongs to. An empty list removes the package, the workflow and the branch.

Only what builds on the released ESPHome goes in. The motion sensor (07) isn't in it, since this project's own version does more than the one offered, and neither are 08 and 09: the dongles' own installer doesn't use `http_request`, and it already finds the decoder in its new place.

## Dependencies

Dependabot proposes updates weekly into `dev` (`.github/dependabot.yml`): GitHub Actions (pinned to full commit SHAs, version in a comment) and the pins in `requirements-dev.txt`, including the ESPHome version CI builds with. Nothing here ships: device configs build with whatever ESPHome the owner runs, 2026.12.0 or later (the board package's `min_version`; raise it, the README and this pin together).

## Audits

A "full review" follows the checklist at the top of [audits.md](audits.md), and is recorded there.
