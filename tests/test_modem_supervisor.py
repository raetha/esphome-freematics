"""components/modem_supervisor: when the cellular module is restarted and when
it's left searching. Builds tests/cpp/supervisor_cli.cpp with the host's C++
compiler."""

from __future__ import annotations

import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
CXX = shutil.which("g++") or shutil.which("c++")
MIN = 60_000

pytestmark = pytest.mark.skipif(CXX is None, reason="no C++ compiler")

# The board package's settings: restart after 15 minutes or 3 answers
# without a connection, 20 minutes for a first registration, a restart at the
# first answer after a restart the module may have stayed on through.
DEFAULTS = f"config {15 * MIN} 3 {20 * MIN} 1"


@pytest.fixture(scope="module")
def run(tmp_path_factory):
    exe = tmp_path_factory.mktemp("sup") / "supervisor_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-Wall",
            "-Werror",
            "-I",
            str(ROOT / "components" / "modem_supervisor"),
            str(ROOT / "tests" / "cpp" / "supervisor_cli.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )

    def run(*lines: str) -> list[dict[str, int]]:
        out = subprocess.run(
            [str(exe)],
            input="\n".join(lines) + "\n",
            capture_output=True,
            text=True,
            check=True,
        ).stdout.splitlines()
        results = []
        for line in out:
            words = line.split()
            results.append(
                {words[i]: int(words[i + 1]) for i in range(0, len(words) - 1, 2)}
            )
        return results

    return run


def test_restart_at_the_first_answer_only_when_the_module_may_have_kept_power(run):
    # restart_off: a restart (an update) while the module was powered down or
    # not started since a wake: PWRKEY starts it afresh, so no restart
    for how, restart in (
        ("restart", 1),
        ("power_on", 0),
        ("wake", 0),
        ("restart_off", 0),
    ):
        out = run(DEFAULTS, f"start 0 {how} 0", "sync 1000", "sync 20000")
        assert out[2] == {"first": 1, "restart": restart, "stuck": 0, "tries": 0}, how
        assert out[3]["first"] == 0 and out[3]["restart"] == 0, how


def test_restart_on_boot_off(run):
    off = run(f"config {15 * MIN} 3 {20 * MIN} 0", "start 0 restart 0", "sync 1000")
    assert off[2]["restart"] == 0


def test_three_answers_without_a_connection_restart_it(run):
    out = run(
        DEFAULTS,
        "start 0 wake 0",
        "sync 1000",
        "sync 2000",
        "sync 3000",
        "sync 4000",
        "sync 5000",
    )
    assert [o["restart"] for o in out[2:]] == [0, 0, 0, 1, 0]
    assert out[5] == {"first": 0, "restart": 1, "stuck": 1, "tries": 3}


def test_a_drop_restarts_nothing_and_starts_the_count_again(run):
    out = run(
        DEFAULTS,
        "start 0 wake 0",
        "sync 1000",
        "connect 1500",
        "disconnect 60000",
        "sync 61000",
        "sync 62000",
        "sync 63000",
        "disconnect 64000",
        "sync 65000",
    )
    assert all(o.get("restart", 0) == 0 for o in out)


def test_one_answer_without_a_connection_restarts_it_when_set_to_one(run):
    """The board package's setting: a restart after the first refused PPP start."""
    out = run(
        f"config {15 * MIN} 1 {20 * MIN} 1",
        "start 0 wake 0",
        "sync 1000",
        "sync 2000",
        "sync 3000",
    )
    assert [o["restart"] for o in out[2:]] == [0, 1, 0]


def test_a_modem_switched_off_starts_the_count_again(run):
    """Wi-Fi coming and going switches the modem off and on: no failed attempt."""
    out = run(
        f"config {15 * MIN} 1 {20 * MIN} 1",
        "start 0 wake 0",
        "sync 1000",
        "check 2000 0 0",
        "sync 3000",
        "check 4000 0 0",
        "sync 5000",
        "sync 6000",
    )
    assert [o.get("restart") for o in out if "first" in o] == [0, 0, 0, 1]


def test_the_watchdog_restarts_a_module_that_answers_but_never_connects(run):
    out = run(
        DEFAULTS,
        "start 0 wake 0",
        "sync 1000",
        f"check {1000 + 15 * MIN - 1} 1 0",
        f"check {1000 + 15 * MIN} 1 0",
        f"check {1000 + 30 * MIN} 1 0",
        # Connected, or switched off for Wi-Fi: no restart
        f"check {1000 + 45 * MIN} 0 0",
        "connect 1500",
        f"check {1000 + 90 * MIN} 1 0",
    )
    assert [o["restart"] for o in out[3:6]] == [0, 1, 1]
    assert out[6]["restart"] == 0
    assert out[8]["restart"] == 0


def test_a_drop_arms_the_watchdog(run):
    out = run(
        DEFAULTS,
        "start 0 wake 0",
        "sync 1000",
        "connect 1500",
        "disconnect 100000",
        f"check {100000 + 15 * MIN} 1 0",
    )
    assert out[5]["restart"] == 1


def test_watchdog_off(run):
    out = run(
        f"config 0 3 {20 * MIN} 1",
        "start 0 wake 0",
        "sync 1000",
        f"check {60 * MIN} 1 0",
    )
    assert out[3]["restart"] == 0


def test_a_new_sim_gets_its_wait_after_a_power_on(run):
    out = run(
        DEFAULTS,
        "start 0 power_on 0",
        "sync 1000",
        "sync 2000",
        # Each answer starts the watchdog's period again: the last at 2 s
        f"check {2000 + 15 * MIN} 1 0",
        f"check {20 * MIN} 1 0",
        f"check {2000 + 30 * MIN} 1 0",
    )
    assert out[1] == {"waiting": 1, "new_sim": 1}
    # No restart from the watchdog...
    assert out[4] == {"restart": 0, "kept": 1, "over": 0, "waiting": 1}
    # ...until the wait is over: the usual restarts from then on
    assert out[5] == {"restart": 0, "kept": 0, "over": 1, "waiting": 0}
    assert out[6]["restart"] == 1


def test_a_refused_connection_restarts_it_during_the_wait(run):
    """The modem component tries to connect only once the SIM has registered.

    So answers after failed attempts mean the first registration is done: on
    2026-12-01 a SIM7070 refused PPP for minutes after a power-on while the
    wait held its restart.
    """
    out = run(
        f"config {15 * MIN} 1 {20 * MIN} 1",
        "start 0 power_on 0",
        "sync 1000",
        "sync 2000",
    )
    assert out[1] == {"waiting": 1, "new_sim": 1}
    assert out[3] == {"first": 0, "restart": 1, "stuck": 1, "tries": 1}


def test_restarts_that_bring_no_connection_back_off(run):
    syncs = [f"sync {1000 * i}" for i in range(1, 40)]
    out = run(f"config {15 * MIN} 1 {20 * MIN} 1", "start 0 wake 0", *syncs)
    restarts = [i for i, o in enumerate(out[2:], start=1) if o["restart"]]
    # After 1 more answer, then 2, 4, 8, 16, and 16 from then on
    assert restarts == [2, 5, 10, 19, 36]


def test_a_steady_connection_ends_the_back_off(run):
    out = run(
        f"config {15 * MIN} 1 {20 * MIN} 1",
        "start 0 wake 0",
        "sync 1000",
        "sync 2000",
        "connect 2500",
        f"disconnect {2500 + 5 * MIN}",
        f"sync {3000 + 5 * MIN}",
        f"sync {4000 + 5 * MIN}",
    )
    assert out[3]["restart"] == 1
    assert out[7]["restart"] == 1


def test_brief_connections_keep_the_back_off(run):
    """Patchy coverage: a connection that drops within minutes doesn't bring a
    restart at the next failed try; the count keeps doubling."""
    out = run(
        f"config {15 * MIN} 1 {20 * MIN} 1",
        "start 0 wake 0",
        "sync 1000",
        "sync 2000",  # the first restart: after 1 more answer
        "connect 2500",
        f"disconnect {2500 + 5 * MIN - 1}",
        f"sync {3000 + 5 * MIN}",
        f"sync {4000 + 5 * MIN}",
        f"sync {5000 + 5 * MIN}",
    )
    assert out[3]["restart"] == 1
    # 2 answers now, not 1
    assert [o["restart"] for o in out[6:9]] == [0, 0, 1]


def test_the_watchdogs_restart_starts_the_count_again(run):
    """Its next answer follows the restart.

    Restarting it again then could leave the SIM unread.
    """
    out = run(
        f"config {15 * MIN} 1 {20 * MIN} 1",
        "start 0 wake 0",
        "sync 1000",
        f"check {1000 + 15 * MIN} 1 0",
        f"sync {2000 + 15 * MIN}",
    )
    assert out[3]["restart"] == 1
    assert out[4]["restart"] == 0


def test_the_first_connection_ends_the_wait_for_good(run):
    out = run(
        DEFAULTS,
        "start 0 power_on 0",
        "sync 1000",
        "connect 1500",
        "connect 1500",
        f"check {1000 + 30 * MIN} 1 0",
    )
    assert out[3] == {"saved": 1}  # no longer a new SIM: saved
    assert out[4] == {"saved": 0}
    assert out[5]["waiting"] == 0 and out[5]["over"] == 0


def test_a_sim_still_new_waits_again_at_each_start_or_wake(run):
    for how in ("wake", "restart"):
        out = run(DEFAULTS, f"start 0 {how} 1")
        assert out[1] == {"waiting": 1, "new_sim": 1}, how
        out = run(DEFAULTS, f"start 0 {how} 0")
        assert out[1] == {"waiting": 0, "new_sim": 0}, how


def test_no_wait_when_it_is_off(run):
    out = run(f"config {15 * MIN} 3 0 1", "start 0 power_on 0")
    assert out[1] == {"waiting": 0, "new_sim": 1}


def test_the_clock_wrapping_changes_nothing(run):
    start = 2**32 - 5 * MIN
    out = run(
        DEFAULTS,
        f"start {start} wake 0",
        f"sync {start + 1000}",
        f"check {(start + 1000 + 15 * MIN) % 2**32} 1 0",
    )
    assert out[3]["restart"] == 1
