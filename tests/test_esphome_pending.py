"""scripts/esphome_pending.py and the pending package (no network)."""

from __future__ import annotations

import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))

import esphome_pending  # noqa: E402
import localize  # noqa: E402

EXAMPLE = (ROOT / "examples/tracking-server-and-ha.yaml").read_text()


def test_newest_release_leaves_out_betas_and_compares_numbers():
    refs = "\n".join(
        f"0123abcd\trefs/tags/{t}"
        for t in ("2026.9.4", "2026.12.2", "2026.12.10", "2027.1.0b3", "2026.12.2^{}")
    )
    assert esphome_pending.newest_release(refs) == "2026.12.10"


def test_newest_release_needs_one():
    with pytest.raises(SystemExit):
        esphome_pending.newest_release("0123\trefs/tags/2027.1.0b3")


def test_the_list_and_the_package_name_the_same_components():
    components = {c["component"] for c in esphome_pending.load_changes()}
    package = (ROOT / "packages/esphome-pending.yaml").read_text()
    assert f"components: [{', '.join(sorted(components))}]" in package


def test_a_change_without_its_fields_is_refused(tmp_path):
    path = tmp_path / "pending.json"
    path.write_text('{"changes": [{"branch": "x"}]}')
    with pytest.raises(SystemExit, match="component"):
        esphome_pending.load_changes(path)


def test_readme_says_what_it_holds():
    change = {"request": "01", "branch": "b", "component": "modem", "pr": 5}
    text = esphome_pending.readme("2026.12.2", [(change, "a" * 40)])
    assert "esphome/esphome#5" in text


def test_the_release_is_read_back_from_the_readme(tmp_path):
    (tmp_path / "README.md").write_text(esphome_pending.readme("2026.12.2", []))
    assert esphome_pending.release_of(tmp_path) == "2026.12.2"


def test_localize_lists_the_package_last_with_local_components(tmp_path):
    text = localize.with_pending(EXAMPLE, Path("/pending/components"), tmp_path)
    after = text.split("\npackages:\n")[1]
    packages = re.match(r"(?:  \S.*\n)+", after).group(0).splitlines()
    assert len(packages) > 5
    assert packages[-1] == "  esphome-pending: !include esphome-pending-local.yaml"
    copy = (tmp_path / "esphome-pending-local.yaml").read_text()
    assert "path: /pending/components" in copy
    assert "github.com/raetha/esphome-freematics\n" not in copy
