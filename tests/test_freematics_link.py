"""components/freematics_link: parsing the co-processor's replies (link_parse.h).

Builds tests/cpp/link_cli.cpp with the host's C++ compiler. Reply formats follow
the FreematicsPlus library; real replies captured on the bench belong here too.
"""

from __future__ import annotations

import shutil
import subprocess
from datetime import UTC, datetime
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
CXX = shutil.which("g++") or shutil.which("c++")

pytestmark = pytest.mark.skipif(CXX is None, reason="no C++ compiler")


@pytest.fixture(scope="module")
def cli(tmp_path_factory):
    exe = tmp_path_factory.mktemp("cli") / "link_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-Wall",
            "-Werror",
            "-I",
            str(ROOT / "components" / "freematics_link"),
            str(ROOT / "tests" / "cpp" / "link_cli.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )

    def run(*lines: str) -> list[str]:
        text = "\n".join(lines) + "\n"
        out = subprocess.run(
            [str(exe)], input=text, capture_output=True, text=True, check=True
        )
        return out.stdout.splitlines()

    return run


def test_gnifo_reply(cli):
    reply = "ATGPS\\r$GNIFO,191126,18300500,40712776,-74005974,1234,2830,27100,9,12\\r"
    fields = cli(f"gnifo {reply}")[0].split()
    assert fields[:2] == ["191126", "18300500"]
    assert int(fields[2]) == int(
        datetime(2026, 11, 19, 18, 30, 5, tzinfo=UTC).timestamp()
    )
    assert float(fields[3]) == pytest.approx(40.712776, abs=1e-5)
    assert float(fields[4]) == pytest.approx(-74.005974, abs=1e-5)
    assert float(fields[5]) == pytest.approx(12.34)
    assert float(fields[6]) == pytest.approx(28.30 * 1.852, abs=0.01)  # knots to km/h
    assert float(fields[7]) == pytest.approx(271)
    assert fields[8:] == ["9", "12"]


@pytest.mark.parametrize(
    ("date", "time", "expected"),
    [
        (191126, 18300500, datetime(2026, 11, 19, 18, 30, 5, tzinfo=UTC)),
        (290228, 23595999, datetime(2028, 2, 29, 23, 59, 59, tzinfo=UTC)),
        (10130, 0, datetime(2030, 1, 1, tzinfo=UTC)),
        (321326, 0, None),  # no such date
    ],
)
def test_gnss_time(cli, date, time, expected):
    reply = f"$GNIFO,{date},{time},40712776,-74005974,1234,2830,27100,9,12"
    epoch = int(cli(f"gnifo {reply}")[0].split()[2])
    assert epoch == (int(expected.timestamp()) if expected else 0)


@pytest.mark.parametrize(
    "reply",
    [
        "$GNIFO,0,0,0,0,0,0,0,0,0",  # no fix yet
        "NO DATA",
        "$GNIFO,191126",  # cut short
        "$GNIFO,191126,18300500,95000000,10,0,0,0,0,0",  # latitude out of range
    ],
)
def test_gnifo_without_a_position(cli, reply):
    assert cli(f"gnifo {reply}") == ["none"]


def test_gnifo_short_reply_still_gives_position(cli):
    fields = cli("gnifo $GNIFO,191126,18300500,40712776,-74005974")[0].split()
    assert float(fields[3]) == pytest.approx(40.712776, abs=1e-5)
    assert fields[5] == "nan"


def test_battery_voltage(cli):
    assert cli("number ATRV\\r12.6V", "number 13.84", "number OK", "number ") == [
        "12.60",
        "13.84",
        "nan",
        "nan",
    ]


def test_version(cli):
    assert cli(
        "version Freematics OBD v1.4", "version Freematics OBD ?1.6", "version ?"
    ) == [
        "14",
        "16",
        "0",
    ]


def test_reply_end(cli):
    assert cli("end OK\\r>", "end OK\\r", "end 12.6V\\r>junk") == ["2", "-1", "5"]


VIN_REPLY = (
    "014\\r0: 49 02 01 57 50 30\\r1: 5A 5A 5A 39 39 5A 54\\r2: 53 33 39 32 31 32 34"
)


def test_obd_reply(cli):
    """Answers as an ELM327-style interface prints them with headers off."""
    assert cli(
        "obd 41 2F 7B",
        "obd 412F7B",
        "obd 41 0D 00\\r41 0D 00",
        "obd NO DATA",
        "obd SEARCHING...\\rNO DATA",
        "obd CAN ERROR",
        "obd ?",
        "obd UNABLE TO CONNECT",
        "obd " + VIN_REPLY,
        "obd ",
    ) == [
        "data | 41 2F 7B",
        "data | 41 2F 7B",
        "data | 41 0D 00 | 41 0D 00",
        "no data",
        "no data",
        "error",
        "error",
        "error",
        "data | 49 02 01 57 50 30 5A 5A 5A 39 39 5A 54 53 33 39 32 31 32 34",
        "no data",
    ]


def test_obd_values(cli):
    assert cli(
        "pid 2F 41 2F 7B",
        "pid A6 41 A6 00 01 E2 40",
        "pid 5B NO DATA",
        "pid 2F 41 0D 00",
        "pid 0D 41 0D 00",  # vehicle speed, for the check while a trip stands still
        "pid 0D 41 0D 32",
    ) == ["7B", "00 01 E2 40", "none", "none", "00", "32"]


def test_obd_supported(cli):
    """Two modules' lists are ORed; the PID's bit counts from the top."""
    assert cli(
        "supported 00 41 00 BE 3F A8 13\\r41 00 98 18 80 11",
        "supported 20 41 00 BE 3F A8 13",
        "supported A0 41 A0 04 00 00 00",
    ) == ["BE3FA813", "none", "04000000"]


def test_obd_status(cli):
    """The light from any module; the stored faults of all of them."""
    assert cli(
        "status 41 01 82 07 E5 00\\r41 01 01 00 00 00",
        "status 41 01 00 07 E5 00",
        "status NO DATA",
    ) == ["1 3", "0 0", "none"]


def test_obd_fault_codes(cli):
    """CAN answers: count, then two bytes a code; repeats and zero padding dropped."""
    assert cli(
        "codes 03 43 02 24 04 04 55",
        "codes 03 43 02 24 04 04 55\\r43 01 24 04",
        "codes 03 43 01 C1 55 00 00",
        "codes 07 47 00",
        "codes 07 43 01 24 04",
        "codes 0A 4A 01 C1 00 00 00",
        "codes 03 014\\r0: 43 04 01 08 01 09\\r1: 01 11 01 15 00 00 00",
    ) == [
        "P2404 P0455",
        "P2404 P0455",
        "U0155",
        "",
        "",
        "U0100",
        "P0108 P0109 P0111 P0115",
    ]


def test_obd_vin(cli):
    assert cli(
        "vin " + VIN_REPLY,
        "vin " + VIN_REPLY.replace("\\r", " "),
        "vin 49 02 01 00 00",
        "vin NO DATA",
    ) == ["WP0ZZZ99ZTS392124", "WP0ZZZ99ZTS392124", "none", "none"]


def test_device_id(cli):
    """Freematics' telelogger ID from the MAC (genDeviceID()); the Home Assistant
    integration works out the same one as the device's serial number."""
    assert cli(
        "devid 7c:9e:bd:fa:85:0c", "devid 00:00:00:00:00:00", "devid ff:ff:ff:ff:ff:ff"
    ) == ["UCFLV2Y1", "00000000", "VVVVVVVV"]


def test_obd_make_from_vin(cli):
    assert cli("make YV4H60DW9P0000000", "make JF2SKAJC0LH000000", "make YV") == [
        "volvo",
        "other",
        "other",
    ]


def test_uds_fault_codes_by_module(cli):
    # A single frame from one module, a first and consecutive frame from another,
    # and a refusal from a third
    reply = (
        "18DAF110 03 59 02 FF\\r"
        "18DAF111 10 0B 59 02 FF C1 00 00\\r"
        "18DAF111 21 2F 01 23 45 88 00 00\\r"
        "18DAF112 03 7F 19 11"
    )
    assert cli(f"uds {reply}") == ["2 1 11|18DAF111 U0100-00 2F|18DAF111 P0123-45 88"]
    assert cli("uds NO DATA") == ["0 0 00"]


def test_fuel_smoothing(cli):
    # The Volvo's readings while driving, 2026-12-16 (raw bytes): a swing
    # of a few points either way no longer reaches the sensor
    raw = "119 114 109 107 112 114 94 112 119 102 104 104 119"
    assert cli(f"fuel {raw}") == ["119 114 114 109 112 112 109 112 112 112 104 104 104"]
    assert cli("fuel 0") == ["0"]


def test_uds_module_addresses(cli):
    # The Volvo's 0101 answer with headers on: each module once, in answer order
    reply = (
        "18DAF111 06 41 01 00 04 00 00 "
        "18DAF110 06 41 01 00 07 E5 00 "
        "18DAF111 06 41 01 00 04 00 00"
    )
    assert cli(f"modules {reply}") == ["11 10"]
    # 11-bit answers and look-alikes are not UDS module addresses
    assert cli("modules 7E8 06 41 01 00 04 00 00 X18DAF1105") == [""]
    assert cli("modules NO DATA") == [""]
