"""components/icm426xx: what the accelerometer's samples mean (movement.h).

Builds tests/cpp/movement_cli.cpp with the host's C++ compiler.
"""

from __future__ import annotations

import math
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
CXX = shutil.which("g++") or shutil.which("c++")

pytestmark = pytest.mark.skipif(CXX is None, reason="no C++ compiler")


@pytest.fixture(scope="module")
def analyze(tmp_path_factory):
    exe = tmp_path_factory.mktemp("motion") / "movement_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-Wall",
            "-Werror",
            "-I",
            str(ROOT / "components" / "icm426xx"),
            str(ROOT / "tests" / "cpp" / "movement_cli.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )

    def run(samples, motion_g=0.1) -> list[str]:
        text = f"{motion_g}\n"
        text += "\n".join(f"{x} {y} {z}" for x, y, z in samples) + "\n"
        out = subprocess.run(
            [str(exe)], input=text, capture_output=True, text=True, check=True
        )
        return out.stdout.splitlines()

    return run


# A dongle mounted at an angle: gravity split over two axes
STILL = (0.0, 0.5, math.sqrt(0.75))


def test_still_is_quiet(analyze):
    assert set(analyze([STILL] * 300)) == {"-"}


def test_a_nudge_is_movement(analyze):
    x, y, z = STILL
    out = analyze([STILL] * 50 + [(x + 0.2, y, z)] + [STILL] * 50)
    assert out[50] == "moved" and out[51] == "moved"
    assert out.count("moved") == 2


def test_the_threshold_sets_what_counts(analyze):
    x, y, z = STILL
    nudge = [STILL] * 10 + [(x + 0.08, y, z)] + [STILL] * 10
    assert "moved" not in analyze(nudge)
    assert "moved" in analyze(nudge, motion_g=0.05)
