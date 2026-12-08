"""Optional: the encoder's packets against a real Traccar server.

Skipped unless TRACCAR_UDP (Teltonika) or TRACCAR_FREEMATICS_UDP is set to
host:port of a Traccar server with a device whose identifier is "test"
(docs/development.md shows how to run one locally). Checks that Traccar
acknowledges a time-only record, a single fix and a full 40-record batch in
GH3000 and in codec 8, and answers a Freematics login. With TRACCAR_API set
too (http://user:password@host:8082), checks what Traccar made of codec 8's
values, with the device's model set to FMB003.
"""

from __future__ import annotations

import base64
import json
import os
import shutil
import socket
import subprocess
import time
import urllib.request
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
CXX = shutil.which("g++") or shutil.which("c++")
SERVER = os.environ.get("TRACCAR_UDP")
FREEMATICS = os.environ.get("TRACCAR_FREEMATICS_UDP")  # host:port, e.g. 127.0.0.1:5170
API = os.environ.get("TRACCAR_API")  # http://user:password@host:8082

pytestmark = pytest.mark.skipif(CXX is None, reason="no C++ compiler")
needs_server = pytest.mark.skipif(not SERVER, reason="TRACCAR_UDP not set")


@pytest.fixture(scope="module")
def encode(tmp_path_factory):
    exe = tmp_path_factory.mktemp("codec") / "codec_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-I",
            str(ROOT / "components" / "tracker_uplink"),
            str(ROOT / "tests" / "cpp" / "codec_cli.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )

    def run(packet_id, location_id, records, codec=7, before=()):
        lines = [f"codec {codec}", *before]
        lines += [f"packet {packet_id} {location_id} test {len(records)}"]
        lines += [" ".join(str(v) for v in r) for r in records]
        out = subprocess.run(
            [str(exe)], input="\n".join(lines) + "\n", capture_output=True, text=True
        )
        return bytes.fromhex(out.stdout.strip())

    return run


def send(data: bytes, server: str | None = None) -> bytes:
    host, port = (server or SERVER).rsplit(":", 1)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(5)
    sock.sendto(data, (host, int(port)))
    return sock.recvfrom(64)[0]


@needs_server
def test_time_only_record(encode):
    t = int(time.time())
    assert send(encode(1, 11, [(t, 0, 0, 0, 0, 0, 0, 12600, 0)])) == bytes.fromhex(
        "00050000010b01"
    )


@needs_server
def test_fix_and_full_batch(encode):
    t = int(time.time()) - 400
    one = [(t, 1, 43.81835, -72.2788, 52.5, 270, 12, 0, -1)]
    assert send(encode(2, 12, one)) == bytes.fromhex("00050000010c01")
    batch = [
        (t + 10 * i, 1, 43.8 + i * 0.001, -72.27, 40, 90, 9, 0, -1) for i in range(40)
    ]
    assert send(encode(3, 13, batch)) == bytes.fromhex("00050000010d28")


@needs_server
@pytest.mark.parametrize("codec", [8, 142])
def test_codec8_fix_and_full_batch(encode, codec):
    t = int(time.time()) - 800
    batch = [
        (t + 10 * i, 1, 43.8 + i * 0.001, -72.27, 40, 90, 9, 0, -1) for i in range(40)
    ]
    assert send(encode(4, 14, batch, codec)) == bytes.fromhex("00050000010e28")
    only_time = [(t + 500, 0, 0, 0, 0, 0, 0, 12600, 0)]
    assert send(encode(5, 15, only_time, codec)) == bytes.fromhex("00050000010f01")


def api(method: str, path: str, body: dict | None = None):
    url = urllib.request.urlparse(API)
    request = urllib.request.Request(
        f"{url.scheme}://{url.hostname}:{url.port}/api/{path}",
        method=method,
        data=json.dumps(body).encode() if body is not None else None,
        headers={"Content-Type": "application/json"},
    )
    auth = base64.b64encode(f"{url.username}:{url.password}".encode()).decode()
    request.add_header("Authorization", f"Basic {auth}")
    with urllib.request.urlopen(request, timeout=10) as answer:
        return json.loads(answer.read() or b"null")


@needs_server
@pytest.mark.skipif(not API, reason="TRACCAR_API not set")
def test_codec8_values_are_named_for_an_fmb_model(encode):
    (device,) = [d for d in api("GET", "devices") if d["uniqueId"] == "test"]
    api("PUT", f"devices/{device['id']}", {**device, "model": "FMB003"})
    t = int(time.time()) - 30
    stop = [(t, 1, 43.81835, -72.2788, 0, 270, 12, 12650, 0)]
    extras = ["extras 1 -7 -85 0 0", "tripsum 15400 104", "vehicle 81 51 2 1 101070400"]
    assert send(encode(6, 16, stop, 8, extras)) == bytes.fromhex("00050000011001")
    stamp = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t))
    query = f"positions?deviceId={device['id']}&from={stamp}&to={stamp}"
    # Traccar stores positions after answering: 10 s or more behind full batches
    for _ in range(60):
        time.sleep(0.5)
        if found := [p for p in api("GET", query) if "power" in p["attributes"]]:
            break
    else:
        pytest.fail("Traccar never stored the codec 8 record")
    position = found[-1]
    assert abs(position["latitude"] - 43.81835) < 1e-5  # the fix is a float
    attributes = position["attributes"]
    assert attributes["power"] == 12.65 and attributes["temp1"] == -7.0
    assert attributes["tripOdometer"] == 15400 and attributes["rssi"] == 3
    assert attributes["motion"] is False
    # The car's values (OBD), with the names Traccar gives an FMB model's
    assert attributes["fuelLevel"] == 81 and attributes["hybridBatteryLevel"] == 51
    assert attributes["obdOdometer"] == 101070400 and attributes["faultCount"] == 2


@pytest.mark.skipif(not FREEMATICS, reason="TRACCAR_FREEMATICS_UDP not set")
def test_freematics_login_is_answered(tmp_path):
    exe = tmp_path / "codec_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-I",
            str(ROOT / "components" / "tracker_uplink"),
            str(ROOT / "tests" / "cpp" / "codec_cli.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )
    login = subprocess.run(
        [str(exe)], input="login test 1234\n", capture_output=True, text=True
    ).stdout.strip()
    assert send(login.encode(), FREEMATICS).startswith(b"1#EV=1,RX=1,TS=1234*")
