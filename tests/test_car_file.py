"""scripts/car_file.py: a car's file from a capture, and what it won't take from one."""

from __future__ import annotations

import json
import math
import sys
from pathlib import Path

import pytest
import yaml

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import car_file  # noqa: E402

FORM = yaml.safe_load((ROOT / ".github/ISSUE_TEMPLATE/car.yml").read_text())
LOG_URL = "https://github.com/user-attachments/files/12345/car-capture.log"


def issue(**answers: str) -> str:
    """The issue GitHub makes of the form."""
    values = {
        "make": "Acme",
        "model": "Road/Runner <b>",
        "year": "2024",
        "odometer": "31,250",
        "unit": "Miles",
        "battery_before": "80%",
        "battery_after": "61",
        "capture": f"[car-capture.log]({LOG_URL})",
        **answers,
    }
    return "\n\n".join(
        f"### {i['attributes']['label']}\n\n{values.get(i['id'], '_No response_')}"
        for i in FORM["body"]
        if i["type"] != "markdown"
    )


def capture(off: bool = True, broadcasts: bool = True) -> str:
    """25 minutes: speed around 0x8000 in 1/100 km/h, the odometer in tenths of a
    mile, the battery in half percent, and one ID that goes on when it's off."""
    lines = ["Car capture 1: made up", "Listening on 11-bit IDs"]
    miles, seconds = 31250.0 - 15.2, 1500
    lines.append("0100 on 11-bit IDs: 2 modules answered")
    lines += ["0100 lists 80000001", "0120 lists 00020000"]
    for t in range(0, seconds + 180, 2):
        driving = t < seconds
        speed = 55 + 45 * math.sin(t / 70) if driving else 0.0
        miles += speed * 2 / 3600 / 1.609344
        ms = t * 1000
        if t % 4 == 0:
            lines.append(f"{ms} GPS speed {speed:.1f} km/h")
        if broadcasts and driving:
            raw = 0x8000 + round(speed * 100)
            lines.append(f"{ms} 1A0: 00 {raw >> 8:02X} {raw & 255:02X} 11 22 33 44 55")
            odometer = round(miles * 10)
            lines.append(f"{ms} 2B0: 40 {odometer.to_bytes(3, 'big').hex(' ').upper()}")
            charge = round((80 - 19 * t / seconds) * 2)
            lines.append(f"{ms} 3C0: {charge:02X} 00 {t * 37 % 256:02X}")
        if broadcasts:
            lines.append(f"{ms} 4D0: {t % 256:02X}")
        if broadcasts and t % 30 == 0 and t:
            on = 300 if driving or t == seconds else 0
            lines.append(
                "4 IDs so far, 0 damaged lines; frames since the last summary:"
            )
            lines.append(f"  1A0 x{on}, 2B0 x{on}, 3C0 x{on}, 4D0 x30")
    if off:
        lines.append("Stopped: the car is off")
    return "\n".join(f"2026-12-27 12:00:00Z [I][obd_bench:1]: {x}" for x in lines)


@pytest.fixture(scope="module")
def result() -> dict:
    return car_file.analyse(capture(), issue())


def test_a_cars_file_from_one_drive(result):
    assert result["slug"] == "acme-roadrunner-b-2024"

    class Loader(yaml.SafeLoader):
        pass

    Loader.add_constructor("!extend", lambda loader, node: node.value)
    listen = yaml.load(result["file"], Loader)["freematics_link"]["listen"]
    assert listen["bus"] == "can_11bit_500k"
    assert listen["car_on_id"] == 0x1A0
    speed = listen["speed"]
    assert (speed["id"], speed["byte"], speed["length"]) == (0x1A0, 1, 2)
    assert speed["multiply"] == 0.01
    # A mask may drop the 0x8000 instead of subtracting it
    zero = 0x8000 & speed.get("mask", 0xFFFF)
    assert zero * 0.01 + speed.get("offset", 0) == pytest.approx(0)
    assert listen["odometer"]["id"] == 0x2B0
    assert listen["odometer"]["multiply"] == pytest.approx(0.1609344)
    assert listen["hybrid_ev_battery"]["id"] == 0x3C0
    assert listen["hybrid_ev_battery"]["multiply"] == 0.5


def test_the_file_is_one_the_firmware_takes(result):
    """Every key it writes is one freematics_link's listen: block knows."""
    schema = (ROOT / "components/freematics_link/__init__.py").read_text()
    for line in result["file"].splitlines():
        if line.startswith("    ") and ":" in line and "coproc" not in line:
            key = line.strip().split(":")[0]
            if key != "rx_buffer_size":
                assert f'"{key}"' in schema or f"CONF_{key.upper()}" in schema


def test_never_seen_off_makes_no_file():
    got = car_file.analyse(capture(off=False), issue())
    assert got["file"] is None
    assert "leave it there for 5 minutes" in got["report"]


def test_a_car_that_broadcasts_nothing_needs_no_file():
    got = car_file.analyse(capture(broadcasts=False), issue())
    assert got["file"] is None
    assert got["works_without"]
    assert "nothing to add" in got["report"]
    assert "fuel level" in got["report"]


def test_wrong_readings_give_no_odometer_or_battery():
    form = issue(odometer="99999", battery_before="20", battery_after="90")
    got = car_file.analyse(capture(), form)
    assert "speed:" in got["file"]
    assert "odometer:" not in got["file"]
    assert "hybrid_ev_battery:" not in got["file"]


def test_nonsense_is_only_nonsense():
    for text in ("", "\x00\xff" * 5000, "Car capture 1:\n" * 50, "$(rm -rf /) `x`"):
        got = car_file.analyse(text, "no form at all")
        assert got["file"] is None
        assert "rm -rf" not in json.dumps(got)


def test_names_stay_names():
    form = issue(make="../../.github", model="x\n${{ secrets.A }}", year="`2024`")
    got = car_file.analyse(capture(), form)
    assert got["slug"] == "github-x-secretsa-2024"
    assert not set("`${}/<>") & set(got["name"])


def test_only_githubs_own_attachments():
    assert car_file.attachment(issue()) == LOG_URL
    for bad in (
        "https://example.com/car-capture.log",
        "https://github.com/someone/repo/files/1/x.log",
        "_No response_",
    ):
        assert car_file.attachment(issue(capture=bad)) is None


def test_the_link_comes_out_and_the_rest_stays():
    out = car_file.without_capture(issue())
    assert "user-attachments" not in out
    assert "log removed" in out
    assert "31,250" in out


def test_the_changelog_line_goes_under_unreleased_once():
    text = "# Changelog\n\n## [Unreleased]\n\n### Fixed\n\n- x\n\n"
    text += "## [0.1.0] - 2026-12-21\n\n### Added\n\n- y\n"
    once = car_file.add_changelog(text, "2024 Acme", "acme-2024")
    assert once.index("acme-2024") < once.index("### Fixed") < once.index("## [0.1.0]")
    assert car_file.add_changelog(once, "2024 Acme", "acme-2024") == once
    assert once.count("### Added") == 2


def test_the_workflow_finds_its_comment_again(result):
    workflow = (ROOT / ".github/workflows/car-support.yml").read_text()
    assert result["report"].startswith(car_file.MARKER + "\n")
    assert f'startswith("{car_file.MARKER}")' in workflow
