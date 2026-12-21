"""scripts/localize.py: examples fetch from GitHub; CI builds them from the checkout."""

from __future__ import annotations

import importlib.util
import re
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location(
    "localize", ROOT / "scripts" / "localize.py"
)
localize = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(localize)

EXAMPLES = sorted(
    p for p in (ROOT / "examples").glob("*.yaml") if "secrets" not in p.name
)


@pytest.mark.parametrize("example", EXAMPLES, ids=lambda p: p.name)
def test_examples_fetch_from_github_and_localize(example):
    text = example.read_text(encoding="utf-8")
    assert "!include" not in text, "examples must work when pasted on their own"
    if example.name.startswith("bench-"):
        # Bench probes stand alone: no packages; components from this repo
        # are fetched from GitHub, and CI builds them from the checkout.
        assert "packages:" not in text
        out = localize.localize(text, Path("/repo"))
        if "github://" in text:
            assert "github://" not in out
        else:
            assert out.strip() == text.strip()
        return
    assert "url: https://github.com/raetha/esphome-freematics" in text
    out = localize.localize(text, Path("/repo"))
    assert not re.search(r"^\s+url:", out, re.MULTILINE) and "github://" not in out
    for line in out.splitlines():
        if "!include" in line:
            path = line.split("!include ")[1]
            assert (ROOT / Path(path).relative_to("/repo")).is_file(), path
    top_wifi = re.compile(r"^wifi:", re.MULTILINE)
    assert len(top_wifi.findall(out)) == len(top_wifi.findall(text))


def test_networks_leave_one_package_out():
    text = (ROOT / "examples/tracking-server-and-ha.yaml").read_text(encoding="utf-8")
    wifi_only = localize.without(text, localize.NETWORK_CELLULAR)
    cellular_only = localize.without(text, localize.NETWORK_WIFI)
    assert localize.NETWORK_CELLULAR not in wifi_only.replace("# - ", "")
    assert re.search(r"^wifi:", wifi_only, re.MULTILINE)
    assert localize.NETWORK_WIFI not in cellular_only
    assert not re.search(r"^wifi:", cellular_only, re.MULTILINE)
    assert localize.NETWORK_CELLULAR in cellular_only


def test_local_components_replace_github_source():
    text = (
        "packages:\n  x:\n    url: https://github.com/raetha/esphome-freematics\n"
        "    files: [packages/a.yaml, packages/b.yaml]\n"
        "external_components:\n  - source: github://raetha/esphome-freematics@dev\n"
        "    components: [tracker_uplink]\nwifi:\n  ssid: x\n"
    )
    out = localize.localize(text, Path("/repo"))
    assert "  a: !include /repo/packages/a.yaml" in out
    assert "  b: !include /repo/packages/b.yaml" in out
    assert "      path: /repo/components" in out
    assert "    components: [tracker_uplink]" in out
    assert out.endswith("wifi:\n  ssid: x\n")


def test_other_packages_are_refused():
    with pytest.raises(ValueError):
        localize.localize("packages:\n  x: !include other.yaml\n")


def test_optional_packages():
    text = (
        "packages:\n  x:\n    url: https://github.com/raetha/esphome-freematics\n"
        "    files:\n      - packages/a.yaml\n      # Optional\n"
        "      # - packages/b.yaml\nwifi:\n  ssid: x\n"
    )
    assert localize.has_optional(text)
    plain = localize.localize(text, Path("/repo"))
    assert "b.yaml" not in plain and "  a: !include /repo/packages/a.yaml" in plain
    full = localize.localize(text, Path("/repo"), optional=True)
    assert "  b: !include /repo/packages/b.yaml" in full


def test_optional_packages_get_the_settings_they_need():
    text = (
        "substitutions:\n  name: x\n"
        "packages:\n  x:\n    url: https://github.com/raetha/esphome-freematics\n"
        "    files:\n      - packages/a.yaml\n"
        "      # - packages/uplink-ha-webhook.yaml\n"
    )
    plain = localize.localize(text, Path("/repo"))
    assert "ha_webhook_url" not in plain
    full = localize.localize(text, Path("/repo"), optional=True)
    filled = "substitutions:\n  ha_webhook_url: !secret car1_webhook_url\n  name: x"
    assert filled in full
    # One the example sets itself is left alone.
    text = text.replace("  name: x\n", "  name: x\n  ha_webhook_url: !secret mine\n")
    full = localize.localize(text, Path("/repo"), optional=True)
    assert full.count("ha_webhook_url") == 1


def test_examples_list_every_optional_setting():
    """Each example shows its packages' settings: scripts/example_settings.py."""
    result = subprocess.run(
        [sys.executable, str(ROOT / "scripts" / "example_settings.py"), "--check"],
        capture_output=True,
        text=True,
    )
    assert result.returncode == 0, result.stdout
