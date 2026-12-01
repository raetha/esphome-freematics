# 01: The power key pull request

The pull request for [01-power-key.md](01-power-key.md), ready to open from the owner's fork once bench test 5 ([bench-tests.md](../bench-tests.md)) has passed: from `raetha/esphome` branch `modem-power-key` into `esphome/esphome` `dev`. The documentation is [01-power-key-docs.patch](01-power-key-docs.patch), a commit for `esphome/esphome.io` `next`: fork esphome.io, apply it with `git am`, and open that pull request too, then put each pull request's number in the other's text.

Before opening, fill in the two links, tick "tested and works locally" and ESP32 IDF under Test Environment once bench test 5 has passed, and add the bench results (the time from the press to the first answer) under "Tested on hardware".

## Title

`[modem] Drive the modem's power key`

## Body

[01-power-key-pr-body.md](01-power-key-pr-body.md), pasted whole as the pull request's description (it follows ESPHome's template).

## Checked before opening

On the branch as pushed (commit `74ed853a9`, on ESPHome `dev` at `f64066e2f`), with the repository's own tools:

- `pre-commit` on the changed files: ruff, ruff format, pyupgrade, yamllint, clang-format, pylint, ci-custom.
- `script/ci-custom.py`, `script/build_codeowners.py --check`, `script/build_language_schema.py --check`, `script/ci_check_duplicate_test_ids.py`, `script/ci_check_test_fixture_list_form.py`.
- `script/clang-tidy -e esp32-idf-tidy --all-headers esphome/components/modem/` (with `USE_MODEM_POWER_KEY` in `esphome/core/defines.h`): no findings.
- `pytest tests/component_tests/modem` (new: the model's times reach the setter, configured times, no setter without `power_key`, defaults fill only what's missing, `GENERIC` and `SIM7670` need all three, the press shorter than the hold, every model's defaults within the schema), plus `tests/component_tests/network`, `wifi` and `tests/unit_tests/test_core.py`.
- `script/cpp_unit_test.py modem`: 17 tests pass (the component's existing reply parser tests).
- `script/test_build_components.py -e compile -c modem -t esp32-idf --isolate modem`: the three modem test configs compile (`power_key: GPIO32` added to the base test, a new `test-power-key.esp32-idf.yaml` with `GENERIC`, an inverted pin and all three times).
- The docs: `node script/lint.mjs` in esphome.io passes.

What a reviewer may still ask about, with the answer ready:

- *Why every third press, not every press, holds the key off?* A short press is harmless to a modem that is booting or on; a hold switches off one that is booting. Holding only after two presses that got no answer keeps a slow modem from being switched off repeatedly.
- *Why not use the STATUS pin?* Not every board wires it to a GPIO. It could be added later as an optional input that skips presses while STATUS says the modem is on.
- *Why not power off on `modem.disable`?* A change in behaviour for existing configs, and `AT+CPOWD=1` already does it where wanted; left for a follow-up.
