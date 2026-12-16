"""components/modem_supervisor/traffic.h: the cellular link's bytes and the TCP
segments sent or received twice. Builds tests/cpp/traffic_cli.cpp with the
host's C++ compiler."""

from __future__ import annotations

import shutil
import struct
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
CXX = shutil.which("g++") or shutil.which("c++")

pytestmark = pytest.mark.skipif(CXX is None, reason="no C++ compiler")

HERE, THERE = "10.0.0.2", "52.1.2.3"
SYN, ACK, FIN, PSH = 0x02, 0x10, 0x01, 0x08


def _ip(src: str, dst: str, proto: int, payload: bytes) -> bytes:
    total = 20 + len(payload)
    return (
        struct.pack(
            "!BBHHHBBH4s4s",
            0x45,
            0,
            total,
            0,
            0,
            64,
            proto,
            0,
            bytes(int(x) for x in src.split(".")),
            bytes(int(x) for x in dst.split(".")),
        )
        + payload
    )


def tcp(out: bool, seq: int, flags: int, data: int = 0, port: int = 50000) -> str:
    sport, dport = (port, 443) if out else (443, port)
    header = struct.pack("!HHIIBBHHH", sport, dport, seq, 0, 5 << 4, flags, 0, 0, 0)
    src, dst = (HERE, THERE) if out else (THERE, HERE)
    packet = _ip(src, dst, 6, header + bytes(data))
    return f"{'out' if out else 'in'} {packet.hex()}"


def udp(out: bool, data: int) -> str:
    packet = _ip(
        HERE, THERE, 17, struct.pack("!HHHH", 5000, 5027, 8 + data, 0) + bytes(data)
    )
    return f"{'out' if out else 'in'} {packet.hex()}"


@pytest.fixture(scope="module")
def run(tmp_path_factory):
    exe = tmp_path_factory.mktemp("traffic") / "traffic_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-Wall",
            "-Werror",
            "-I",
            str(ROOT / "components" / "modem_supervisor"),
            str(ROOT / "tests" / "cpp" / "traffic_cli.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )

    def run(*lines: str) -> dict:
        out = subprocess.run(
            [str(exe)],
            input="\n".join(lines) + "\n",
            capture_output=True,
            text=True,
            check=True,
        ).stdout.splitlines()
        totals: dict = {
            k: int(v) for k, v in (item.split("=") for item in out[0].split())
        }
        totals["flows"] = [line.split()[1:] for line in out[1:]]
        return totals

    return run


def test_a_connection_without_losses(run):
    t = run(
        tcp(True, 1000, SYN),
        tcp(False, 5000, SYN | ACK),
        tcp(True, 1001, ACK),  # a bare acknowledgement
        tcp(True, 1001, PSH | ACK, 300),
        tcp(False, 5001, PSH | ACK, 1400),
        tcp(False, 6401, PSH | ACK, 1400),
        tcp(True, 1301, ACK),
    )
    assert t["connects"] == 1
    assert t["resent"] == 0 and t["received_twice"] == 0
    assert t["packets_out"] == 4 and t["packets_in"] == 3
    assert t["bytes_out"] == 40 + 40 + 340 + 40
    assert t["tcp_in"] == t["bytes_in"] == 40 + 1440 + 1440


def test_resends_both_ways(run):
    t = run(
        tcp(True, 1000, SYN),
        tcp(True, 1000, SYN),  # the SYN again: no answer in time
        tcp(False, 5000, SYN | ACK),
        tcp(False, 5000, SYN | ACK),  # and the server's again
        tcp(True, 1001, PSH | ACK, 300),
        tcp(False, 5001, PSH | ACK, 1400),
        tcp(False, 5001, PSH | ACK, 1400),  # the certificate chain, sent twice
        tcp(True, 1001, PSH | ACK, 300),
    )
    assert t["connects"] == 1
    assert t["resent"] == 2 and t["resent_bytes"] == 40 + 340
    assert t["received_twice"] == 2 and t["received_twice_bytes"] == 40 + 1440


def test_connections_are_told_apart(run):
    t = run(
        tcp(True, 1000, SYN, port=50000),
        tcp(True, 9000, SYN, port=50001),
        tcp(True, 1001, PSH | ACK, 100, port=50000),
        tcp(True, 9001, PSH | ACK, 100, port=50001),
        tcp(True, 1101, FIN | ACK, port=50000),
        tcp(True, 1101, FIN | ACK, port=50000),  # the FIN again
        tcp(True, 7000, SYN, port=50000),  # a new connection on the old port
    )
    assert t["connects"] == 3
    assert t["resent"] == 1


def test_udp_and_other_packets(run):
    t = run(udp(True, 100), udp(False, 20), "out 4500", "in 6000000000")
    assert t["udp_out"] == 128 and t["udp_in"] == 48
    assert t["packets_out"] == 2 and t["packets_in"] == 2
    assert t["tcp_out"] == 0


def test_more_connections_than_it_follows(run):
    lines = [tcp(True, 1000 * p, SYN, port=40000 + p) for p in range(1, 12)]
    lines.append(tcp(True, 1000, SYN, port=40001))  # its flow was dropped: taken as new
    t = run(*lines)
    assert t["connects"] == 12 and t["resent"] == 0


def test_a_repeat_cut_differently_counts_its_overlap(run):
    t = run(
        tcp(True, 1000, SYN),
        tcp(False, 5000, SYN | ACK),
        tcp(False, 5001, PSH | ACK, 1000),
        tcp(False, 5001, PSH | ACK, 1400),  # the server sends it again, with 400 more
        tcp(True, 1001, ACK),
    )
    assert t["received_twice"] == 1 and t["received_twice_bytes"] == 1000
    # port, then in: packets, IP bytes, data, data again, span; out: the same
    assert t["flows"] == [
        [
            "443",
            "in",
            "3",
            str(40 + 1040 + 1440),
            "2400",
            "1000",
            "1401",
            "out",
            "2",
            "80",
            "0",
            "0",
            "1",
        ]
    ]
