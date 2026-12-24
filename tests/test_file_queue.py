"""components/file_queue: the ring file survives reopening, wraps around, and
falls back to the previous header when the newest one was torn.

Builds tests/cpp/ring_file_cli.cpp with the host's C++ compiler.
"""

from __future__ import annotations

import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
COMPONENT = ROOT / "components" / "file_queue"
CXX = shutil.which("g++") or shutil.which("c++")

pytestmark = pytest.mark.skipif(CXX is None, reason="no C++ compiler")


@pytest.fixture(scope="module")
def exe(tmp_path_factory):
    out = tmp_path_factory.mktemp("cli") / "ring_file_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-Wall",
            "-Werror",
            "-I",
            str(COMPONENT),
            str(ROOT / "tests" / "cpp" / "ring_file_cli.cpp"),
            "-o",
            str(out),
        ],
        check=True,
    )
    return out


@pytest.fixture
def run(exe, tmp_path):
    path = tmp_path / "queue.bin"

    def run(*ops, size=4, fmt=1, capacity=5):
        result = subprocess.run(
            [str(exe), str(path), str(size), str(fmt), str(capacity), *ops],
            check=True,
            capture_output=True,
            text=True,
        )
        return result.stdout.splitlines()

    run.path = path
    return run


def test_queued_changes_reach_the_file_in_order(run):
    """The writer task's view: changes queue up, then land in one go."""
    assert run("qpush:1", "qpush:2", "qsize", "size", "apply", "size", "qsize")[1:] == [
        "qpush ok",
        "qpush ok",
        "qsize 2 busy",
        "size 0",
        "apply 2",
        "size 2",
        "qsize 2 idle",
    ]
    assert run("qpop:1", "qpush:3", "apply", "read:0:2") == [
        "loaded",
        "qpop ok",
        "qpush ok",
        "apply 2",
        "read 2 3",
    ]


def test_queue_has_room_for_a_few_changes(run):
    out = run("qpush:1", "qpush:2", "qpush:3", "qpush:4", "apply", "qpush:4")[1:]
    assert out == ["qpush ok"] * 3 + ["qpush no", "apply 3", "qpush ok"]


def test_reads_never_wait_for_the_card(run):
    """The loop asks; the writer reads after what was queued before; the loop
    takes the records on asking again."""
    run("push:1", "push:2")
    out = run("qpush:3", "qread:1:2", "qread:1:2", "serve", "qread:1:2", "qread:1:2")
    assert out[1:] == [
        "qpush ok",
        "qread wait",  # asked
        "qread wait",  # not read yet
        "serve 1 asked",  # the queued push first, then the read
        "qread 2 3",
        "qread wait",  # taken: asking again is a new read
    ]


def test_a_read_asked_before_a_pop_is_stale(run):
    run("push:1", "push:2", "push:3")
    out = run("qread:0:1", "serve", "qpop:1", "qread:0:1", "serve", "qread:0:1")
    # Read before the pop: record 1, but the oldest is 2 by the time it's taken
    assert out[1:] == [
        "qread wait",
        "serve 0 asked",
        "qpop ok",
        "qread wait",
        "serve 1 asked",
        "qread 2",
    ]


def test_a_pop_after_a_read_was_asked_is_not_a_card_failure(run):
    """The server took a batch between the read being asked and the writer
    getting to it: the records it asked for have moved, which isn't an error."""
    run("push:1", "push:2", "push:3")
    out = run("qread:2:1", "qpop:2", "serve", "qread:0:1", "serve", "qread:0:1")
    assert out[1:] == [
        "qread wait",
        "qpop ok",
        "serve 1 asked",  # one record left: index 2 is gone
        "qread wait",  # stale: asked again
        "serve 0 asked",
        "qread 3",
    ]


def test_a_read_of_more_than_eight_is_refused(run):
    assert run("qread:0:9")[1:] == ["qread no"]


def test_queue_counts_toward_the_file_being_full(run):
    # Capacity 5, 3 kept from before: the queue refuses a sixth record before
    # the writer sees it.
    run("push:1", "push:2", "push:3")
    out = run("qpush:4", "qpush:5", "qpush:6", "qsize")
    assert out == ["loaded", "qpush ok", "qpush ok", "qpush no", "qsize 5 busy"]


def test_queued_pop_of_more_than_held(run):
    assert run("qpush:1", "qpop:9", "qsize", "apply", "size")[1:] == [
        "qpush ok",
        "qpop ok",
        "qsize 0 busy",
        "apply 2",
        "size 0",
    ]


def test_new_file_is_empty(run):
    assert run("size") == ["created", "size 0"]
    assert run("size") == ["loaded", "size 0"]


def test_order_and_reopen(run):
    assert run("push:1", "push:2", "push:3")[0] == "created"
    assert run("size", "read:0:3", "read:1:2") == [
        "loaded",
        "size 3",
        "read 1 2 3",
        "read 2 3",
    ]
    assert run("pop:2", "read:0:1")[1:] == ["pop ok", "read 3"]
    assert run("size", "read:0:1") == ["loaded", "size 1", "read 3"]


def test_full_refuses_and_wraps(run):
    pushes = [f"push:{v}" for v in range(1, 7)]
    assert run(*pushes)[1:] == ["push ok"] * 5 + ["push no"]
    assert run("pop:3", "push:6", "push:7", "push:8", "push:9", "read:0:5")[1:] == [
        "pop ok",
        "push ok",
        "push ok",
        "push ok",
        "push no",
        "read 4 5 6 7 8",
    ]
    assert run("read:0:5", "read:3:2", "read:4:2") == [
        "loaded",
        "read 4 5 6 7 8",
        "read 7 8",
        "read no",
    ]


def test_pop_more_than_held(run):
    assert run("push:1", "pop:9", "size")[1:] == ["push ok", "pop ok", "size 0"]


def test_other_layout_replaces_the_file(run):
    run("push:1", "push:2")
    assert run("size", size=8) == ["replaced", "size 0"]
    run("push:1", size=8)
    assert run("size", size=8, fmt=2) == ["replaced", "size 0"]
    run("push:1", size=8, fmt=2)
    assert run("size", size=8, fmt=2, capacity=6) == ["replaced", "size 0"]


def test_torn_header_falls_back_to_the_previous_one(run):
    run("push:1", "push:2", "push:3")
    data = bytearray(run.path.read_bytes())
    # Three pushes after the first header: sequence 4 is the newest, in slot 0.
    assert int.from_bytes(data[4:8], "little") == 4
    data[20] ^= 0xFF  # damage its count
    run.path.write_bytes(bytes(data))
    assert run("size", "read:0:2") == ["loaded", "size 2", "read 1 2"]


def test_garbage_file_is_replaced(run):
    run.path.write_bytes(b"not a queue" * 10)
    assert run("size") == ["replaced", "size 0"]


def test_unwritable_path_fails(exe, tmp_path):
    result = subprocess.run(
        [str(exe), str(tmp_path / "missing" / "q.bin"), "4", "1", "5", "push:1"],
        check=True,
        capture_output=True,
        text=True,
    )
    assert result.stdout.splitlines() == ["failed", "push no"]


def test_file_made_full_size_and_synced_on_demand(run):
    # 2 headers of 32 bytes, then 5 slots of 4 bytes
    assert run("sync") == ["created", "sync ok"]
    assert run.path.stat().st_size == 64 + 5 * 4
    assert run("push:1", "sync", "sync") == [
        "loaded",
        "push ok",
        "sync ok (dirty)",
        "sync ok",
    ]
    assert run.path.stat().st_size == 64 + 5 * 4


def test_short_file_from_before_is_extended(run):
    run("push:1")
    data = run.path.read_bytes()
    run.path.write_bytes(data[:68])  # an older file: only as long as what was written
    assert run("size", "read:0:1") == ["loaded", "size 1", "read 1"]
    assert run.path.stat().st_size == 64 + 5 * 4
