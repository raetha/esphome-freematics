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
import yaml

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
    reply = "ATGPS\\r$GNIFO,191126,18300500,40712776,-74005974,1234,2830,27100,9,125\\r"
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
    assert fields[8:] == ["9", "12"]  # HDOP 1.25 kept as 12 (x 10)


@pytest.mark.parametrize(
    ("raw", "kept"), [("90", "9"), ("260", "26"), ("2550", "255"), ("9999", "255")]
)
def test_gnifo_hdop(cli, raw, kept):
    # The co-processor gives HDOP x 100; kept x 10 in a byte, capped, never wrapped
    fields = cli(
        f"gnifo $GNIFO,191126,18300500,40712776,-74005974,1234,2830,27100,9,{raw}"
    )[0].split()
    assert fields[9] == kept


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


def test_a_fix_far_from_the_last_is_taken_once_another_agrees(cli):
    """One misread is dropped; a car that went far without a fix (a long tunnel,
    a ferry), or a first fix that was the misread, isn't stuck there."""

    def fix(second: int, lat: int) -> str:
        return f"take $GNIFO,191126,1830{second:02}00,{lat},-74005974,0,0,0,9,90"

    home, far = 40712776, 41712776
    # A misread in between
    lines = [fix(1, home), fix(2, far), fix(3, home)]
    assert cli(*lines) == ["taken", "refused", "taken"]
    # Moved: taken from the second fix there, and the old place is now the far one
    lines = [fix(1, home), fix(2, far), fix(3, far + 100), fix(4, far), fix(5, home)]
    assert cli(*lines) == ["taken", "refused", "taken", "taken", "refused"]
    # The same fix read again is no second opinion, and two misreads don't agree
    lines = [fix(1, home), fix(2, far), fix(2, far), fix(3, -far), fix(4, home)]
    assert cli(*lines) == ["taken", "refused", "refused", "refused", "taken"]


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


def test_fuel_smoothing(cli):
    # The Volvo's readings while driving, 2026-12-16 (raw bytes): a swing
    # of a few points either way no longer reaches the sensor
    raw = "119 114 109 107 112 114 94 112 119 102 104 104 119"
    assert cli(f"fuel {raw}") == ["119 114 114 109 112 112 109 112 112 112 104 104 104"]
    assert cli("fuel 0") == ["0"]
    # Filled up without the trip ending, 2026-12-26: 18 %, then 97 %
    assert cli("fuel 51 48 46 247 243") == ["51 48 48 247 243"]


def volvo() -> list[str]:
    """The commands that set the listener up as the Volvo's file does."""
    text = (ROOT / "packages/cars/volvo-xc60-recharge-2023.yaml").read_text()
    text = text.replace("!extend ", "")  # ESPHome's own tag
    listen = yaml.safe_load(text)["freematics_link"]["listen"]
    lines = [f"caron {listen['car_on_id']}", f"vinid {listen['vin_id']}"]
    for key, name in (
        ("speed", "speed"),
        ("odometer", "odometer"),
        ("hybrid_ev_battery", "battery"),
        ("engine", "engine"),
    ):
        s = listen[key]
        lines.append(
            f"signal {name} {s['id']} {s.get('mask', 0xFFFFFFFF)} "
            f"{s.get('multiply', 1)} {s.get('offset', 0)} {s['max_step']} "
            f"{s['byte']} {s['length']}"
        )
    return [*lines, "listen 0 1"]


def test_the_volvos_broadcasts(cli):
    """Real frames from 2026-12-24; the dash showed the same odometer and charge."""
    out = cli(
        *volvo(),
        "heard 100",
        "heard 200 1FFF0120 E1 8E E2 02 00 C0 00 00",
        "heard 270 1FFF0120 E1 8E E2 02 00 C0 00 00",
        "heard 300 1FFF0148 00 00 00 00 00 07 91 00",
        "heard 410 1FFF0148 00 00 00 00 00 03 91 00",
    )
    assert out[0] == "unknown nan nan nan"
    assert out[1] == "on nan nan nan"  # not believed until heard twice
    assert out[2] == "on 0.0 102114.0 nan"
    assert out[4] == "on 0.0 102114.0 91.3"


def test_a_garbled_frame_is_not_believed(cli):
    """The co-processor puts 27 or 34 and zeros over bytes 1 to 4 now and then."""
    good = "1FFF0120 E1 8E E2 02 12 C8 0F 00"
    out = cli(
        *volvo(),
        f"heard 100 {good}",
        f"heard 170 {good}",
        "heard 240 1FFF0120 E1 27 00 00 00 C8 0F 00",
        f"heard 310 {good}",
        f"heard 380 {good}",
    )
    assert {line.split()[2] for line in out[1:]} == {"102114.0"}


def test_the_engine_running_or_not(cli):
    """Heard twice, whatever its speed; one garbled frame changes nothing."""
    off = "1FFF0090 00 00 00 00 AA 98 00 37"
    out = cli(
        *volvo(),
        f"heard 100 {off}",
        "engine",
        f"heard 200 {off}",
        "engine",
        "heard 300 1FFF0090 00 00 34 00 00 98 00 37",
        "engine",
        f"heard 400 {off}",
        "heard 500 1FFF0090 00 00 25 80 AA 98 00 37",
        "heard 600 1FFF0090 00 00 24 10 AA 98 00 37",
        "engine",
    )
    assert out[1::2][:3] == ["nan", "0", "0"]
    assert out[-1] == "1"


def test_zero_as_the_car_wakes_is_no_charge(cli):
    """The Volvo, 2026-12-24: 0 % for a second or two each time its modules woke."""
    out = cli(
        *volvo(),
        "heard 100 1FFF0148 00 00 00 00 00 06 34 00",
        "heard 200 1FFF0148 00 00 00 00 00 02 34 00",
        "heard 300 1FFF0148 00 00 00 00 00 00 00 00",
        "heard 400 1FFF0148 00 00 00 00 00 04 00 00",
    )
    assert out[-1].split()[3] == "56.4"


def test_a_car_that_only_charges_is_off(cli):
    """Woken while it charged, 2026-12-26, the dongle never heard the car on, took
    the 12 V for its word, and stayed awake for three hours."""
    charge = "1FFF0148 00 00 00 00 00 07 91 00"
    out = cli(
        *volvo(),
        "heard 60000",  # silence says nothing
        f"heard 60100 {charge}",
        f"heard 69000 {charge}",
        f"heard 70200 {charge}",
        "heard 71000 1FFF0120 E1 8E E2 02 00 C0 00 00",
    )
    assert [line.split()[0] for line in out] == [
        "unknown",
        "unknown",
        "unknown",
        "off",
        "on",
    ]


def test_the_car_going_off(cli):
    """Silence of the broadcast that comes only while it's on, listening."""
    on = "1FFF0120 E1 8E E2 02 00 C0 00 00"
    out = cli(
        *volvo(),
        f"heard 1000 {on}",
        "heard 10900 1FFF0148 00 00 00 00 00 07 91 00",  # comes with the car off too
        "heard 11000",
        "listen 12000 0",
        "heard 99000",  # not listening: what it last knew
        "listen 100000 1",
        f"heard 101000 {on}",
        "listen 102000 0",
        "heard 200000",  # silent because nobody listens
        "listen 200000 1",
        "heard 209000",
        "heard 210000",
    )
    assert [line.split()[0] for line in out] == [
        "on",
        "on",
        "off",
        "off",
        "on",
        "on",
        "on",
        "off",
    ]


def vin_frame(part: int, text: str) -> str:
    data = [part, *text.encode()] + [0] * (7 - len(text))
    return "heard 100 1FFF0300 " + " ".join(f"{b:02X}" for b in data)


def test_the_vin_heard_in_three_parts(cli):
    parts = [
        vin_frame(1, "YV4TEST"),
        vin_frame(2, "0000012"),
        vin_frame(3, "345"),
    ]
    garbled = "heard 100 1FFF0300 02 30 27 00 00 00 31 32"
    once = cli(*volvo(), *parts, "heardvin")
    assert once[-1] == "none"  # not until each part has come twice the same
    twice = cli(*volvo(), *parts, garbled, *parts, "heardvin")
    assert twice[-1] == "YV4TEST0000012345"


def test_every_modules_answer(cli):
    """The Volvo's eight modules, 2026-12-24; its U0100 sits in module CB."""
    ids = ("11", "14", "30", "CB", "10", "18", "CA", "2A")
    reply = "".join(
        f"18DAF1{i} " + ("04 43 01 C1 00 " if i == "CB" else "02 43 00 ") + "\\r"
        for i in ids
    )
    out = cli(f"modules {reply}")[0].split()
    assert len(out) == 9
    assert out[3] == "18DAF1CB=4301C100"
    assert out[8] == "U0100"
    # The Subaru's, on 11-bit IDs
    assert cli("modules 7E8 04 43 01 24 04 \\r7E9 02 43 00 \\r") == [
        "7E8=43012404 7E9=4300 P2404"
    ]
    assert cli("modules NO DATA\\r") == ["none"]


def test_a_modules_long_answer(cli):
    """Three codes take two frames; another module's answer comes between."""
    out = cli(
        "modules 7E8 10 08 43 03 24 04 01 00 \\r7E9 02 43 00 \\r"
        "7E8 21 C1 00 00 00 00 00 00 \\r"
    )
    assert out == ["7E8=430324040100C100 7E9=4300 P2404 P0100 U0100"]
