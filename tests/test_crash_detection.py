"""components/crash_detection: crashes and rollovers from motion samples (crash.h).

Builds tests/cpp/crash_cli.cpp with the host's C++ compiler. Samples are 100 a
second, as the motion sensor gives them, from a sensor mounted at an angle.
"""

from __future__ import annotations

import math
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
CXX = shutil.which("g++") or shutil.which("c++")
RATE = 100
G = 9.80665

pytestmark = pytest.mark.skipif(CXX is None, reason="no C++ compiler")

# Gravity on a sensor mounted at an angle, and two directions along the ground
DOWN = (0.0, 0.5, math.sqrt(0.75))
ALONG = (1.0, 0.0, 0.0)
ACROSS = (0.0, math.sqrt(0.75), -0.5)
STILL = [DOWN]


def add(*vectors):
    return tuple(sum(c) for c in zip(*vectors, strict=True))


def scale(v, k):
    return tuple(c * k for c in v)


@pytest.fixture(scope="module")
def detect(tmp_path_factory):
    exe = tmp_path_factory.mktemp("crash") / "crash_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-Wall",
            "-Werror",
            "-I",
            str(ROOT / "components" / "crash_detection"),
            str(ROOT / "tests" / "cpp" / "crash_cli.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )

    def run(samples, delta_v=8.0, rollover=60.0) -> list[str]:
        lines = [f"{delta_v} {rollover}"]
        for s in samples:
            lines.append(" ".join(str(c) if not isinstance(c, str) else c for c in s))
        out = subprocess.run(
            [str(exe)],
            input="\n".join(lines) + "\n",
            capture_output=True,
            text=True,
            check=True,
        )
        return out.stdout.splitlines()

    return run


def pulse(delta_v_kmh, ms, direction=ALONG):
    """A half-sine crash pulse that changes the speed by delta_v_kmh over ms."""
    n = round(ms * RATE / 1000)
    shape = [math.sin(math.pi * (i + 0.5) / n) for i in range(n)]
    # Its samples add up to the change of speed: sum(g) x G / RATE m/s
    k = delta_v_kmh / 3.6 / G * RATE / sum(shape)
    return [add(DOWN, scale(direction, k * s)) for s in shape]


def peak_of(delta_v_kmh, ms):
    return max(math.dist(p, DOWN) for p in pulse(delta_v_kmh, ms))


def events(out):
    return [line for line in out if line != "-"]


def test_still_is_quiet(detect):
    assert events(detect(STILL * 1000)) == []


@pytest.mark.parametrize("direction", [ALONG, ACROSS, add(ALONG, ACROSS)])
def test_a_crash_reports_its_change_of_speed(detect, direction):
    direction = scale(direction, 1 / math.dist((0, 0, 0), direction))
    out = detect(STILL * 300 + pulse(25, 100, direction) + STILL * 300)
    (crash,) = events(out)
    _, kmh, peak = crash.split()
    assert float(kmh) == pytest.approx(25, abs=1)
    assert float(peak) == pytest.approx(peak_of(25, 100), rel=0.05)
    # Reported 300 ms after the trigger window's start
    assert out.index(crash) < 300 + 10 + 30


def test_the_trigger_is_8_kmh_within_150_ms(detect):
    assert events(detect(STILL * 300 + pulse(9, 120) + STILL * 300))
    assert not events(detect(STILL * 300 + pulse(7, 120) + STILL * 300))
    # The same 9 km/h spread over a second is braking, not a crash
    assert not events(detect(STILL * 300 + pulse(9, 1000) + STILL * 300))
    # The threshold is a setting
    assert events(detect(STILL * 300 + pulse(3, 100) + STILL * 300, delta_v=2))


def test_hard_braking_isnt_a_crash(detect):
    braking = [add(DOWN, scale(ALONG, -0.9))] * 300
    assert not events(detect(STILL * 300 + braking + STILL * 300))


def test_knocks_on_the_sensor_arent_crashes(detect):
    knock = [add(DOWN, scale(ALONG, 10))]
    rattle = [add(DOWN, scale(ALONG, 8 if i % 2 else -8)) for i in range(10)]
    assert not events(detect(STILL * 300 + knock + STILL * 300))
    assert not events(detect(STILL * 300 + rattle + STILL * 300))


def test_up_and_down_isnt_a_crash(detect):
    # A pothole, and the sensor dropped on a desk: free fall, then the landing
    pothole = [add(DOWN, scale(DOWN, g)) for g in (2, 4, 3, 1, -1)]
    drop = [(0.0, 0.0, 0.0)] * 30 + [scale(DOWN, 15)] * 3
    assert not events(detect(STILL * 300 + pothole + STILL * 300))
    assert not events(detect(STILL * 300 + drop + STILL * 300))


def test_a_clipped_crash_says_so(detect):
    hit = [(*add(DOWN, scale(ALONG, 16)), "c")] * 5
    (crash,) = events(detect(STILL * 300 + hit + STILL * 300))
    assert crash.endswith("clipped")


def test_each_crash_of_several(detect):
    out = detect(
        STILL * 300
        + pulse(20, 100)
        + STILL * 200
        + pulse(15, 100, ACROSS)
        + STILL * 300
    )
    kmh = [float(line.split()[1]) for line in events(out)]
    assert kmh == [pytest.approx(20, abs=1), pytest.approx(15, abs=1)]


def roll(seconds, dps, axis=ALONG, gyro=True, start=DOWN):
    """The sensor turning about axis at dps: gravity turns back in its frame."""
    samples, down = [], start
    w = math.radians(dps) / RATE
    for _ in range(round(seconds * RATE)):
        # Rodrigues: down turned by -w about axis
        c, s = math.cos(-w), math.sin(-w)
        k = axis
        kxd = (
            k[1] * down[2] - k[2] * down[1],
            k[2] * down[0] - k[0] * down[2],
            k[0] * down[1] - k[1] * down[0],
        )
        kd = sum(a * b for a, b in zip(k, down, strict=True))
        down = tuple(down[i] * c + kxd[i] * s + k[i] * kd * (1 - c) for i in range(3))
        g = scale(axis, dps) if gyro else ()
        samples.append((*down, *g))
    return samples, down


def test_a_rollover_with_the_gyroscope(detect):
    turning, side = roll(0.5, 180)  # 90 degrees in half a second
    gyro_still = [(*DOWN, 0, 0, 0)]
    out = detect(gyro_still * 300 + turning + [(*side, 0, 0, 0)] * 300)
    (event,) = events(out)
    assert event.startswith("rollover")
    # Followed through the roll: reported at 60 degrees, a third of a second in
    assert out.index(event) == pytest.approx(300 + 33, abs=3)


def test_a_rollover_without_the_gyroscope_shows_at_rest(detect):
    turning, side = roll(0.5, 180, gyro=False)
    out = detect(STILL * 300 + turning + [side] * 500)
    (event,) = events(out)
    assert event.startswith("rollover")
    assert out.index(event) > 300 + 50


def test_slopes_and_turns_arent_rollovers(detect):
    # A 20 degree slope, reached over two seconds and kept
    turning, slope = roll(2, 10)
    out = detect([(*DOWN, 0, 0, 0)] * 300 + turning + [(*slope, 0, 0, 0)] * 3000)
    assert not events(out)
    # Off: never
    turning, side = roll(0.5, 180)
    assert not events(
        detect(
            [(*DOWN, 0, 0, 0)] * 300 + turning + [(*side, 0, 0, 0)] * 300, rollover=0
        )
    )


def test_a_second_rollover_once_upright_again(detect):
    there, side = roll(0.5, 180)
    back, upright = roll(0.5, -180, start=side)
    assert math.dist(upright, DOWN) < 1e-6
    still = [(*DOWN, 0, 0, 0)]
    lying = [(*side, 0, 0, 0)]
    out = detect(
        still * 300 + there + lying * 100 + back + still * 300 + there + lying * 50
    )
    assert [e.split()[0] for e in events(out)] == ["rollover", "rollover"]
