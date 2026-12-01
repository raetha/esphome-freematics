# 01: The power key pull request

The pull requests for [01-power-key.md](01-power-key.md), ready once bench test 5 ([bench-tests.md](../bench-tests.md)) has passed. ESPHome's standard for a change to both code and documentation is two pull requests that name each other: the code from `raetha/esphome` branch `modem-power-key` into `esphome/esphome` `dev`, and the documentation from `raetha/esphome.io` branch `modem-power-key` into `esphome/esphome.io` `next` (new features go to `next`, which is published with the release that ships them). A docs pull request whose text names `esphome/esphome#N`, and whose code pull request names it back, is treated as the pair: esphome.io's workflows copy the code pull request's component labels and mark the docs pull request when the code has merged, and the release tooling collects the pair. No issue or discussion is needed: the template's "related issue" is "if applicable", and a feature request is optional.

In this order:

1. Bench test 5. Then in [01-power-key-pr-body.md](01-power-key-pr-body.md): tick ESP32 IDF and "The code change is tested and works locally", and fill in "Tested on hardware" (or send Claude the log and it will).
2. Open the code pull request: base `esphome/esphome` `dev`, head `raetha/esphome:modem-power-key`, the title below, the body file pasted whole (its docs line still a placeholder). Note its number, N.
3. Open the docs pull request: base `esphome/esphome.io` `next`, head `raetha/esphome.io:modem-power-key`, title `[modem] Document the power key`, body [01-power-key-docs-pr-body.md](01-power-key-docs-pr-body.md) with `<N>` replaced. Note its number, M.
4. Edit the code pull request's body: replace `<esphome.io PR number>` with M.
5. Optional: a "Component enhancements" discussion from [01-power-key.md](01-power-key.md), if you'd like to ask before the pull requests rather than with them; then put its link in the code pull request's "Related issue" line instead of "n/a". For a change already built, the pull request alone is the usual route.

Both branches sit on ESPHome's newest `dev` and `next` as of 2026-12-01; if either pull request shows conflicts later, Claude rebases the branch.

## Title

`[modem] Drive the modem's power key`

## Body

[01-power-key-pr-body.md](01-power-key-pr-body.md), pasted whole as the pull request's description (it follows ESPHome's template).

## Checked before opening

On the branch as pushed (commits `74ed853a9` and `66269c567`, on ESPHome `dev` at `f64066e2f`), with the repository's own tools:

- `pre-commit` on the changed files: ruff, ruff format, pyupgrade, yamllint, clang-format, pylint, ci-custom.
- `script/ci-custom.py`, `script/build_codeowners.py --check`, `script/build_language_schema.py --check`, `script/ci_check_duplicate_test_ids.py`, `script/ci_check_test_fixture_list_form.py`.
- `script/clang-tidy -e esp32-idf-tidy --all-headers esphome/components/modem/` (with `USE_MODEM_POWER_KEY` in `esphome/core/defines.h`): no findings.
- `pytest tests/component_tests/modem` (new: the model's times reach the setter, configured times, no setter without `power_key`, defaults fill only what's missing, `GENERIC` and `SIM7670` need all three, the press shorter than the hold, every model's defaults within the schema), plus `tests/component_tests/network`, `wifi` and `tests/unit_tests/test_core.py`.
- `script/cpp_unit_test.py modem`: 17 tests pass (the component's existing reply parser tests).
- `script/test_build_components.py -e compile -c modem -t esp32-idf --isolate modem`: the three modem test configs compile (`power_key: GPIO32` added to the base test, a new `test-power-key.esp32-idf.yaml` with `GENERIC`, an inverted pin and all three times).
- The docs (esphome.io `04d1143`, on `next` at `c69d2a0`): `npm run lint` passes and the page compiles with Astro's MDX compiler; the whole site build needs remote images this session can't reach, so esphome.io's CI is the first full build.

What a reviewer may still ask about, with the answer ready:

- *Why every third press, not every press, holds the key off?* A short press is harmless to a modem that is booting or on; a hold switches off one that is booting. Holding only after two presses that got no answer keeps a slow modem from being switched off repeatedly.
- *Why not use the STATUS pin?* Not every board wires it to a GPIO. It could be added later as an optional input that skips presses while STATUS says the modem is on.
- *Why not power off on `modem.disable`?* A change in behaviour for existing configs, and `AT+CPOWD=1` already does it where wanted; left for a follow-up.
