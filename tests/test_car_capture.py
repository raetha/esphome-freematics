"""components/obd_bench/capture.h: what packages/car-capture.yaml puts in the file
people post, and what it leaves out."""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
VIN = "WXA4H6BR5P1789352"


sys.path.insert(0, str(ROOT / "scripts"))
import car_file  # noqa: E402


@pytest.fixture(scope="module")
def drive(tmp_path_factory):
    exe = tmp_path_factory.mktemp("capture") / "capture_cli"
    command = [
        "g++",
        "-std=gnu++20",
        "-Wall",
        "-Werror",
        "-fsanitize=address,undefined",
    ]
    command += [f"-I{ROOT / 'components/obd_bench'}", "-o", exe]
    subprocess.run([*command, ROOT / "tests/cpp/capture_cli.cpp"], check=True)

    def run(*args: str) -> list[str]:
        out = subprocess.run([exe, *args], capture_output=True, text=True, check=True)
        return out.stdout.splitlines()

    return run


def requests(out: list[str]) -> list[str]:
    return [line.split(">>> ")[1] for line in out if ">>> " in line]


@pytest.mark.parametrize(
    ("bus", "name", "speed_id"), [("29", "29-bit", "1FFF0120"), ("11", "11-bit", "120")]
)
def test_a_drive_brings_all_a_cars_file_needs(drive, bus, name, speed_id):
    out = drive(bus, "1200")
    assert out[-1].split()[2] == "complete"
    assert any(f"Listening on {name} IDs" in line for line in out)
    assert requests(out) == ["0100", "03", "0902", "0120", "010D", "010C", "012F"]
    assert any("2 modules answered" in line for line in out)
    assert any("010D answered: 41 0D 50" in line for line in out)
    assert any(f" {speed_id}: " in line for line in out)
    assert any("GPS speed 0.0 km/h" in line for line in out)


@pytest.mark.parametrize("bus", ["29", "11"])
def test_the_vins_serial_number_never_gets_in(drive, bus):
    out = drive(bus, "1200")
    assert any("VIN: WXA4H6BR*P1******" in line for line in out)
    # Without the times at the start of each line
    text = "\n".join(re.sub(r"^(\d+ )+", "", line) for line in out)
    # Three characters of it in a row, as text or as bytes
    for i in range(8, 15):
        part = VIN[i : i + 3]
        assert part not in text
        assert " ".join(f"{ord(c):02X}" for c in part) not in text
    # But where it is does, each part of it
    where = [line for line in out if "of the VIN from byte 1" in line]
    assert len(where) == 3


def test_asks_only_standing_still(drive):
    asked = [int(line.split()[0]) for line in drive("29", "1200") if ">>> " in line]
    assert min(asked) > 260_000  # still for a minute since 200 s
    assert max(asked) < 420_000


def test_stops_asking_when_the_car_drives_off(drive):
    out = drive("29", "1200", "restless")
    assert any("The car drives off" in line for line in out)


def test_nothing_near_home(drive):
    out = drive("29", "4000")
    assert out[-1].endswith("near_home")
    # 60 km/h: 2 km from home 8 minutes after 900 s
    assert int(out[-1].split()[1]) == pytest.approx(1_380_000, abs=15_000)


def test_a_car_that_broadcasts_nothing(drive):
    out = drive("quiet", "500")
    assert any("broadcasts nothing" in line for line in out)
    assert out[-1].split()[2] == "complete"


def as_file(out: list[str]) -> str:
    """The lines as the card's file has them."""
    return "\n".join(
        f"2026-12-27 12:00:00Z [I][obd_bench:042]: {line.split(' ', 1)[1]}"
        for line in out
        if ">>> " not in line and not line.startswith("end ")
    )


@pytest.mark.parametrize(
    ("bus", "speed_id", "vin_id"),
    [("29", 0x1FFF0120, 0x1FFF0300), ("11", 0x120, 0x300)],
)
def test_the_script_reads_what_the_firmware_writes(drive, bus, speed_id, vin_id):
    cap = car_file.parse(as_file(drive(bus, "1200")))
    assert (cap.bus, cap.modules, cap.vin) == (f"can_{bus}bit_500k", 2, "WXA4H6BR")
    assert cap.supports(0x0D) and cap.supports(0x2F) and not cap.supports(0xA6)
    assert cap.answers[0x0D][1] == b"\x50"
    assert car_file.find_vin(cap) == vin_id
    speed = car_file.find_speed(cap)
    assert (speed.id, speed.byte, speed.length) == (speed_id, 0, 2)
    assert speed.multiply == pytest.approx(0.01)
    assert speed.offset == 0
    # Heard about ten times a second, all along
    assert min(counts[speed_id] for _, counts in cap.summaries[2:]) > 250
