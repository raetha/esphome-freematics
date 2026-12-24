"""components/obd_bench/bench.h: the co-processor's lines and the bench tests' steps."""

from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent


@pytest.fixture(scope="module")
def cli(tmp_path_factory):
    exe = tmp_path_factory.mktemp("obd_bench") / "obd_bench_cli"
    subprocess.run(
        [
            "g++",
            "-std=gnu++20",
            "-Wall",
            "-Werror",
            f"-I{ROOT / 'components/obd_bench'}",
            "-o",
            exe,
            ROOT / "tests/cpp/obd_bench_cli.cpp",
        ],
        check=True,
    )

    def run(*args: str, lines: str = "") -> list[str]:
        out = subprocess.run(
            [exe, *args], input=lines, capture_output=True, text=True, check=True
        )
        return out.stdout.splitlines()

    return run


def test_frames_joined_in_one_line_are_split(cli):
    line = "$MON,1F,FF,00,B0,08,00,80,00,00,00,00,00,00,18,DA,F1,10,03,41,2F,51\n"
    assert cli("parse", "4", lines=line) == [
        "1FFF00B0 00 80 00 00 00 00 00 00",
        "18DAF110 41 2F 51",
        "ok",
    ]


def test_eleven_bit_ids(cli):
    assert cli("parse", "2", lines="$MON,07,E8,03,41,0D,00\n") == [
        "7E8 41 0D 00",
        "ok",
    ]


@pytest.mark.parametrize(
    "line",
    ["$MON,1F,FF,00,B0,08,00,80", "$MON,1F,FF,00,B0,0F,00", "$MON,1F,F", "$MON", "OK"],
)
def test_a_cut_line_is_damaged(cli, line):
    assert cli("parse", "4", lines=line + "\n") == ["damaged"]


def test_asking_runs_every_part(cli):
    out = cli("ask")
    assert out[-1].endswith("done")
    assert int(out[-1].split()[1]) < 180_000  # the package says about 2.5 minutes
    sent = [line.split(">>> ")[1] for line in out if ">>> " in line]
    requests = [s for s in sent if not s.startswith("AT")]
    assert requests == ["0101", "03", "012F", "0100", "0100", "0100", "0100"]
    # Asked only with the filter on answers: wide open silences the co-processor
    for i, command in enumerate(sent):
        if command in ("0101", "03", "012F"):
            assert sent[i - 2 : i] == ["ATCF 18DAF100", "ATCM 1FFFFF00"]
    assert not any("no answer" in line for line in out)


def test_on_a_drive_only_the_first_three_parts_run(cli):
    out = cli("ask", "driving")
    assert out[-1].endswith("done")
    assert int(out[-1].split()[1]) < 130_000  # the package says about 2 minutes
    sent = [line.split(">>> ")[1] for line in out if ">>> " in line]
    assert [s for s in sent if not s.startswith("AT")] == ["0101", "03", "012F", "0100"]
    assert not {"ATZ", "ATPC"} & set(sent)
    assert sum("Resetting" in line for line in out) == 3


def test_a_silent_coprocessor_costs_only_its_part(cli):
    out = cli("ask", "silent")
    assert sum("no answer" in line for line in out) == 1
    titles = [line for line in out if "== " in line]
    assert not any("012F" in t for t in titles)
    assert any("== 3:" in t for t in titles) and any("== 6:" in t for t in titles)
    assert out[-1].endswith("done")


def test_asking_ends_once_the_car_moves(cli):
    out = cli("ask", "moving")
    assert out[-1].endswith("moving")
    assert not any(">>> 0" in line for line in out)


def test_the_vin_and_position_stay_out_of_the_log(cli):
    out = cli("listen", "60")
    assert any("1FFF0120: E1 8E" in line for line in out)
    assert any(
        "1FFF0300: (the VIN or the position, not logged)" in line for line in out
    )
    assert not any("41 42 43" in line for line in out)
    # Unchanged data is logged once; the summaries count the rest
    assert sum("1FFF0120: " in line for line in out) == 1
    assert any("1FFF0120 x300" in line for line in out)
