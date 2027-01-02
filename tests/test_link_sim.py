"""freematics_link itself, run on the host against a co-processor and a car that
behave as the logs showed (tests/cpp/link_sim.cpp): what goes out to the car, and
what comes of it."""

from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
LISTENING = ("-DUSE_FREEMATICS_LISTEN", "-DFREEMATICS_OBD_PROTOCOL=7")


@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    work = tmp_path_factory.mktemp("link_sim")
    (work / "esphome").mkdir()
    (work / "esphome" / "components").symlink_to(ROOT / "components")
    built: dict[tuple[str, ...], Path] = {}

    def run(*args: str, defines: tuple[str, ...] = ()) -> dict[str, str]:
        if defines not in built:
            exe = work / f"sim{len(built)}"
            subprocess.run(
                [
                    "g++",
                    "-std=gnu++20",
                    "-DUSE_SENSOR",
                    "-DUSE_BINARY_SENSOR",
                    "-DUSE_TEXT_SENSOR",
                    "-DUSE_FREEMATICS_OBD",
                    *defines,
                    f"-I{ROOT / 'tests/cpp/host'}",
                    f"-I{work}",
                    ROOT / "tests/cpp/link_sim.cpp",
                    ROOT / "components/freematics_link/freematics_link.cpp",
                    ROOT / "components/freematics_link/freematics_obd.cpp",
                    "-o",
                    exe,
                ],
                check=True,
            )
            built[defines] = exe
        out = subprocess.run(
            [built[defines], *args, "quiet"], capture_output=True, text=True, check=True
        )
        summary: dict[str, str] = {}
        for line in out.stdout.splitlines():
            key, _, value = (
                line.rpartition(" ") if line[0] == "w" else line.partition(" ")
            )
            summary[key] = value
        return summary

    return run


def test_a_car_with_a_file_is_heard_and_asked_for_the_rest(sim):
    got = sim("volvo", "420", defines=LISTENING)
    asked = got["asked"].split()
    # The odometer, the battery and the VIN are heard, so never asked for
    assert not {"01A6", "015B", "0902"} & set(asked)
    assert asked[-7:] == ["03", "07", "0A", "0142", "0101", "012F", "0146"]
    assert (got["vin"], got["odometer"], got["battery"]) == (
        "YV4TEST0000012345",
        "102114",
        "91",
    )
    assert (got["fuel"], got["outside"]) == ("33", "13")
    # From a module whose answer never came before
    assert (got["stored"], got["faults"]) == ("U0100", "1")
    # A request in the middle of the frames loses its answer
    assert got["while listening"] == "0"
    # Listening again at the end
    assert (got["on"], got["speed"]) == ("1", "29")


def test_a_car_without_a_file_is_asked_for_everything(sim):
    got = sim("subaru", "420")
    assert (got["stored"], got["pending"], got["permanent"]) == ("P2404",) * 3
    assert (got["light"], got["faults"], got["odometer"]) == ("1", "1", "38386")
    assert got["vin"] == "YV4TEST0000012345"


@pytest.mark.parametrize("car", ["volvo", "subaru"])
def test_the_co_processors_own_requests_end_with_each_reading(sim, car):
    """They went on every 1.5 s until the trip's end before."""
    defines = LISTENING if car == "volvo" else ()
    short = sim(car, "420", defines=defines)
    assert int(short["own"]) < 30
    assert sim(car, "900", defines=defines)["own"] == short["own"]


def test_the_usual_way_when_no_module_answers_the_first_request(sim):
    got = sim("subaru", "420", "stubborn")
    assert got["asked"].split().count("03") == 2  # once each way
    assert (got["stored"], got["pending"], got["permanent"]) == ("P2404",) * 3


def test_nothing_is_sent_when_told_not_to_ask(sim):
    got = sim("volvo", "420", defines=(*LISTENING, "-DFREEMATICS_OBD_ASK=false"))
    assert (got["asked"], got["own"]) == ("", "0")
    assert (got["odometer"], got["vin"]) == ("102114", "YV4TEST0000012345")


def test_a_restart_in_the_middle_of_a_trip_waits_again(sim):
    """At 200 s the car has been on for 20 s, at 300 s for 2 minutes: too soon."""
    got = sim("volvo", "420", "restarted", defines=LISTENING)
    assert (got["asked"], got["on"]) == ("", "1")


@pytest.mark.parametrize("answer", ["", "stubborn"])
def test_a_starts_reset_and_opening_request_each_go_on_their_own(sim, answer):
    """packages/bench-obd-opening.yaml: a reset at 200 s with nothing asked after it,
    one 0100 at 300 s without another reset, the reading at 400 s."""
    more = [answer] if answer else []
    got = sim("volvo", "480", "opening", *more, defines=LISTENING)
    assert (got["before"], got["own_before"], got["early"]) == ("", "0", "0")
    opened = sim("volvo", "390", "opening", *more, defines=LISTENING)
    # One more: the reset that ends the co-processor's own requests
    assert int(opened["resets"]) == int(got["resets_before"]) + 1
    assert (opened["asked"], opened["read"]) == ("0100", "0")
    # Then the reading as usual, its fault codes still due from the first try
    # (when no module answers that way, they come with the reading after it)
    usual = sim("volvo", "420", *more, defines=LISTENING)
    assert (got["read"], got["while listening"]) == ("1", "0")
    codes = () if answer else ("stored", "pending", "permanent")
    for value in (*codes, "fuel", "outside"):
        assert got[value] == usual[value]


def test_a_car_without_a_file_is_reset_and_asked_in_one_go(sim):
    got = sim("subaru", "420", "opening", "from40")
    assert (got["before"], got["own_before"], got["early"]) == ("0100", "0", "0")


def test_the_opening_request_waits_for_the_speed_it_is_given(sim):
    fast = sim("volvo", "480", "opening", "from20", defines=LISTENING)
    assert (fast["asked"].split()[0], fast["read"]) == ("0100", "1")
    # Never in range: the reset alone, and nothing at all asked
    for limit in ("from40", "slow"):
        never = sim("volvo", "480", "opening", limit, defines=LISTENING)
        assert (never["asked"], never["own"], never["read"]) == ("", "0", "0")
        assert never["resets"] == never["resets_before"]


def test_the_opening_request_goes_out_as_soon_as_the_car_is_slow(sim):
    """Waiting since 300 s: not at 29 km/h, not standing, but at 15 km/h from 340 s,
    without another try or another reset."""

    def at(seconds, *more):
        return sim(
            "volvo", seconds, "opening", "slow", "slows", *more, defines=LISTENING
        )

    waiting = at("339")
    assert (waiting["asked"], waiting["on"], waiting["speed"]) == ("", "1", "0")
    assert waiting["resets"] == waiting["resets_before"]
    assert at("345")["asked"] == "0100"
    # A car that goes silent ends the wait; the next try comes at 400 s
    assert at("390", "off")["asked"] == ""
