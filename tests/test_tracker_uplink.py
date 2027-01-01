"""The uplinks (components/tracker_uplink, teltonika_uplink and
compact_gps_uplink): the Teltonika encoder against a Python mirror of
Traccar's decoder, the GNSS time conversion, and the tracking filter.

Builds tests/cpp/codec_cli.cpp with the host's C++ compiler.
"""

from __future__ import annotations

import re
import shutil
import struct
import subprocess
from datetime import UTC, datetime
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
COMPONENT = ROOT / "components" / "tracker_uplink"
CXX = shutil.which("g++") or shutil.which("c++")

pytestmark = pytest.mark.skipif(CXX is None, reason="no C++ compiler")


@pytest.fixture(scope="module")
def cli(tmp_path_factory):
    exe = tmp_path_factory.mktemp("cli") / "codec_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-Wall",
            "-Werror",
            "-I",
            str(COMPONENT),
            "-I",
            str(ROOT / "components" / "teltonika_uplink"),
            "-I",
            str(ROOT / "components" / "compact_gps_uplink"),
            str(ROOT / "tests" / "cpp" / "codec_cli.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )

    def run(text: str) -> list[str]:
        out = subprocess.run(
            [str(exe)], input=text, capture_output=True, text=True, check=True
        )
        return out.stdout.split()

    return run


def decode(packet: bytes) -> dict:
    """What Traccar's TeltonikaProtocolDecoder reads from a GH3000 UDP packet."""
    pos = 0

    def take(n):
        nonlocal pos
        chunk = packet[pos : pos + n]
        assert len(chunk) == n, "packet ends early"
        pos += n
        return chunk

    def u8():
        return take(1)[0]

    def u16():
        return struct.unpack(">H", take(2))[0]

    length, packet_id, packet_type, location_packet_id = u16(), u16(), u8(), u8()
    assert length == len(packet) - 2
    imei = take(u16()).decode("ascii")
    codec, count = u8(), u8()
    assert codec == 0x07
    records = []
    for _ in range(count):
        t = (struct.unpack(">I", take(4))[0] & 0x3FFFFFFF) + 1167609600
        rec = {"time": t}
        mask = u8()
        if mask & 0x01:
            loc = u8()
            if loc & 0x01:
                rec["lat"], rec["lon"] = struct.unpack(">ff", take(8))
            if loc & 0x02:
                rec["alt"] = u16()
            if loc & 0x04:
                rec["course"] = u8() * 360.0 / 256
            if loc & 0x08:
                rec["speed"] = u8()
            if loc & 0x10:
                rec["sats"] = u8()
        for bit, size in ((1, 1), (2, 2), (3, 4)):
            if mask & (1 << bit):
                for _ in range(u8()):
                    io = u8()
                    rec[f"io{io}"] = int.from_bytes(take(size), "big")
        records.append(rec)
    trailing = u8()
    assert pos == len(packet), "bytes left over"
    return {
        "packet_id": packet_id,
        "type": packet_type,
        "location_packet_id": location_packet_id,
        "imei": imei,
        "records": records,
        "trailing_count": trailing,
    }


# Traccar's TeltonikaProtocolDecoder (register(...)): the codec 8 IO ids it
# names for any device model, and those it names only for an FMB model.
NAMED_ANY = {21: "rssi", 66: "power", 199: "tripOdometer", 240: "motion"}
NAMED_FMB = {
    30: "faultCount",
    57: "hybridBatteryLevel",
    72: "temp1",
    73: "temp2",
    87: "obdOdometer",
    89: "fuelLevel",
    200: "sleepMode",
    247: "alarm",
}


def decode_codec8(packet: bytes, model: str | None = None) -> dict:
    """What Traccar's TeltonikaProtocolDecoder reads from a codec 8 or 8E UDP
    packet (decodeUdp, parseData, decodeLocation, decodeParameter), for a
    device whose model in Traccar is model."""
    pos = 0

    def take(n):
        nonlocal pos
        chunk = packet[pos : pos + n]
        assert len(chunk) == n, "packet ends early"
        pos += n
        return chunk

    def uint(n, signed=False):
        return int.from_bytes(take(n), "big", signed=signed)

    length, packet_id = uint(2), uint(2)
    packet_type, location_packet_id = uint(1), uint(1)
    assert length == len(packet) - 2
    imei = take(uint(2)).decode("ascii")
    codec, count = uint(1), uint(1)
    assert codec in (0x08, 0x8E)
    ext = 2 if codec == 0x8E else 1
    fmb = re.fullmatch(r"FM[B-Z]...|MTB100|MSP500", model or "") is not None
    records = []
    for _ in range(count):
        rec = {"time": uint(8) / 1000, "priority": uint(1)}
        lon, lat = uint(4, True), uint(4, True)
        alt, course, sats, speed = uint(2, True), uint(2), uint(1), uint(2)
        rec.update(sats=sats, lat=lat / 1e7, lon=lon / 1e7, alt=alt)
        rec.update(course=course, speed=speed, valid=sats != 0)
        rec["event"] = uint(ext)
        uint(ext)  # total IO count
        for size in (1, 2, 4, 8):
            for _ in range(uint(ext)):
                io, value = uint(ext), uint(size)
                name = NAMED_ANY.get(io) or (NAMED_FMB.get(io) if fmb else None)
                if io in (72, 73) and fmb:
                    signed = value - (1 << 32) if value & (1 << 31) else value
                    value = signed / 10
                elif io == 66:
                    value = value / 1000
                elif io == 240:
                    value = value > 0
                rec[name or f"io{io}"] = value
        if codec == 0x8E:
            for _ in range(uint(2)):
                uint(2)
                take(uint(2))
        records.append(rec)
    trailing = uint(1)
    assert pos == len(packet), "bytes left over"
    return {
        "codec": codec,
        "packet_id": packet_id,
        "type": packet_type,
        "location_packet_id": location_packet_id,
        "imei": imei,
        "records": records,
        "trailing_count": trailing,
    }


def test_codec8_decodes_as_traccar_reads_it(cli):
    t = int(datetime(2026, 12, 3, 16, 12, 5, tzinfo=UTC).timestamp())
    lines = [
        "codec 8",
        "extras 1 -7 -85 0 0",
        "tripsum 15400 104",
        "packet 7 3 BL1YRTCF 2",
        f"{t} 2 40.712776 -74.005974 52.4 271 9 12650 1 35",
        f"{t + 900} 0 0 0 0 0 0 12400 0",
    ]
    got = decode_codec8(bytes.fromhex(cli("\n".join(lines) + "\n")[0]), model="FMB003")
    assert got["codec"] == 0x08 and got["imei"] == "BL1YRTCF"
    assert got["trailing_count"] == 2
    a, b = got["records"]
    assert a["time"] == t
    assert abs(a["lat"] - 40.712776) < 1e-6 and abs(a["lon"] + 74.005974) < 1e-6
    assert (a["speed"], a["course"], a["sats"], a["alt"]) == (52, 271, 9, 35)
    assert a["valid"]
    assert a["motion"] is True and a["power"] == 12.65 and a["rssi"] == 3
    assert a["temp1"] == -7.0 and a["tripOdometer"] == 15400
    # No position: the last one, marked invalid (no satellites).
    assert (b["lat"], b["lon"], b["alt"]) == (a["lat"], a["lon"], 35)
    assert not b["valid"] and b["time"] == t + 900 and b["power"] == 12.4


def test_codec8_repeats_the_last_position_across_packets(cli):
    t = 1_767_225_600
    lines = [
        "codec 8",
        f"packet 1 1 car1 1\n{t} 1 40.5 -74.25 30 90 7 0 -1",
        f"packet 2 2 car1 1\n{t + 60} 0 0 0 0 0 0 12000 0",
    ]
    _, second = cli("\n".join(lines) + "\n")
    (rec,) = decode_codec8(bytes.fromhex(second))["records"]
    assert (rec["lat"], rec["lon"], rec["valid"]) == (40.5, -74.25, False)


def test_codec8_without_an_fmb_model_keeps_numbers(cli):
    t = 1_767_225_600
    packet = f"packet 1 1 car1 1\n{t} 1 1 1 0 0 9 0 -1"
    lines = ["codec 8", "extras 1 21 0 43 360", packet]
    (rec,) = decode_codec8(bytes.fromhex(cli("\n".join(lines) + "\n")[0]))["records"]
    # temperature x 10, deep sleep, a crash: also the record's event, and urgent
    assert rec["io72"] == 210 and rec["io200"] == 2 and rec["io247"] == 1
    assert rec["event"] == 247 and rec["priority"] == 2


def test_codec8e_decodes_as_traccar_reads_it(cli):
    t = 1_767_225_600
    packet = f"packet 1 1 car1 1\n{t} 1 40 -74 30 90 7 12000 0"
    lines = ["codec 142", "extras 0 0 -60 0 0", packet]
    got = decode_codec8(bytes.fromhex(cli("\n".join(lines) + "\n")[0]))
    (rec,) = got["records"]
    assert got["codec"] == 0x8E and rec["rssi"] == 5
    assert rec["power"] == 12.0 and rec["motion"] is False


def test_teltonika_auto_sends_gh3000(cli):
    """Automatic: GH3000 while no record needs codec 8; the trip distance
    rides as GH3000's 4-byte IO 199."""
    t = 1_767_225_600
    packet = f"packet 1 1 car1 1\n{t} 1 40 -74 0 0 9 12000 0"
    lines = ["codec 0", "tripsum 15400 104", packet]
    (rec,) = decode(bytes.fromhex(cli("\n".join(lines) + "\n")[0]))["records"]
    assert rec["io199"] == 15400 and rec["io67"] == 12000


def test_vehicle_values_go_in_codec8_with_traccars_names(cli):
    """A stop with the vehicle's values goes in codec 8 even in automatic mode:
    Traccar names them only there (for an FMB model)."""
    t = 1_767_225_600
    packet = f"packet 1 1 car1 1\n{t} 1 40 -74 0 0 9 12600 0"
    lines = ["codec 0", "vehicle 84 51 2 1 101070200", packet]
    got = decode_codec8(bytes.fromhex(cli("\n".join(lines) + "\n")[0]), model="FMB003")
    (rec,) = got["records"]
    assert got["codec"] == 0x08
    assert (rec["fuelLevel"], rec["hybridBatteryLevel"]) == (84, 51)
    assert (rec["faultCount"], rec["obdOdometer"]) == (2, 101_070_200)


@pytest.mark.parametrize("celsius", [-7, 0, 31])
def test_outside_temperature(cli, celsius):
    """Codec 8 (Traccar's temp2, beside the device's own temp1) and compact."""
    from compact import decode as decode_compact

    t = 1_767_225_600
    record = "1 40 -74 0 0 9 12600 0"
    outside = f"extras 1 41 0 0 0\noutside {celsius}"
    lines = f"codec 0\n{outside}\npacket 1 1 car1 1\n{t} {record}\n"
    got = decode_codec8(bytes.fromhex(cli(lines)[0]), model="FMB003")
    (rec,) = got["records"]
    assert (rec["temp1"], rec["temp2"]) == (41, celsius)
    lines = f"outside {celsius}\ncompact 1024 7 {t} 1\n2 {t} 1 43.8 -72.3 0 0 9 9 0\n"
    _, (stop,) = decode_compact(bytes.fromhex(cli(lines)[1]))
    assert stop.outside_temperature == celsius


def test_vehicle_values_not_read_are_not_sent(cli):
    t = 1_767_225_600
    packet = f"packet 1 1 car1 1\n{t} 1 40 -74 0 0 9 12600 0"
    lines = ["codec 0", "vehicle 84 255 255 -1 0", packet]
    got = decode_codec8(bytes.fromhex(cli("\n".join(lines) + "\n")[0]), model="FMB003")
    (rec,) = got["records"]
    assert rec["fuelLevel"] == 84
    assert not {"hybridBatteryLevel", "faultCount", "obdOdometer", "temp2"} & set(rec)


def test_codec8_record_sizes(cli):
    one = "codec 8\npacket 0 0 ABCDEFGH 1\n1767225600 1 1 1 1 1 1 0 -1\n"
    # 8 bytes of header, an 8-byte ID, codec and count, one 30-byte record, a count
    assert len(bytes.fromhex(cli(one)[0])) == 8 + 8 + 2 + 30 + 1
    ext = "codec 142\npacket 0 0 ABCDEFGH 1\n1767225600 1 1 1 1 1 1 0 -1\n"
    assert len(bytes.fromhex(cli(ext)[0])) == 8 + 8 + 2 + 38 + 1


@pytest.mark.parametrize(
    ("dbm", "bars"),
    [(-50, 5), (-73, 5), (-74, 4), (-90, 3), (-100, 2), (-110, 1), (-120, 0)],
)
def test_signal_as_fmb_bars(cli, dbm, bars):
    packet = "packet 1 1 car1 1\n1767225600 1 1 1 0 0 9 0 -1"
    lines = ["codec 8", f"extras 0 0 {dbm} 0 0", packet]
    (rec,) = decode_codec8(bytes.fromhex(cli("\n".join(lines) + "\n")[0]))["records"]
    assert rec["rssi"] == bars


def test_altitude_is_sent_when_known(cli):
    t = 1767225600
    lines = [
        "packet 1 1 ABCDEFGH 3",
        f"{t} 2 40.7 -74.0 50 90 9 0 -1 123",
        # below sea level: 0, as Traccar reads it unsigned
        f"{t + 10} 2 40.7 -74.0 50 90 9 0 -1 -20",
        f"{t + 20} 1 40.7 -74.0 50 90 9 0 -1",  # unknown: no altitude field
    ]
    packet = bytes.fromhex(cli("\n".join(lines) + "\n")[0])
    a, b, c = decode(packet)["records"]
    assert a["alt"] == 123 and b["alt"] == 0 and "alt" not in c
    assert a["speed"] == 50 and a["sats"] == 9 and abs(a["course"] - 90) < 1.5


def test_packet_decodes_as_traccar_reads_it(cli):
    t = int(datetime(2026, 11, 19, 18, 30, 5, tzinfo=UTC).timestamp())
    lines = [
        "packet 7 3 BL1YRTCF 3",
        f"{t} 1 40.712776 -74.005974 52.4 271 9 12650 1",
        f"{t + 10} 1 40.713500 -74.007100 0 90 8 0 -1",
        f"{t + 900} 0 0 0 0 0 0 12400 0",
    ]
    packet = bytes.fromhex(cli("\n".join(lines) + "\n")[0])
    got = decode(packet)
    assert got["packet_id"] == 7 and got["type"] == 1 and got["location_packet_id"] == 3
    assert got["imei"] == "BL1YRTCF" and got["trailing_count"] == 3
    a, b, c = got["records"]
    assert (
        a["time"] == t
        and abs(a["lat"] - 40.712776) < 1e-5
        and abs(a["lon"] + 74.005974) < 1e-5
    )
    assert a["speed"] == 52 and a["sats"] == 9 and abs(a["course"] - 271) < 1.5
    assert a["io240"] == 1 and a["io67"] == 12650
    assert b["time"] == t + 10 and "io240" not in b and "io67" not in b
    # Without a position: the last one again, with no satellites (invalid), so
    # Traccar dates it by its own time, not the last fix's
    assert c == {
        "time": t + 900,
        "lat": b["lat"],
        "lon": b["lon"],
        "course": 0.0,
        "speed": 0,
        "sats": 0,
        "io240": 0,
        "io67": 12400,
    }


def test_a_first_record_without_a_position_has_none(cli):
    """Nothing to repeat yet (no position since the start): left out."""
    t = int(datetime(2026, 11, 19, 18, 30, 5, tzinfo=UTC).timestamp())
    packet = bytes.fromhex(cli(f"packet 7 3 BL1YRTCF 1\n{t} 0 0 0 0 0 0 12400 0\n")[0])
    assert decode(packet)["records"] == [{"time": t, "io240": 0, "io67": 12400}]


def test_record_sizes(cli):
    one = "packet 0 0 ABCDEFGH 1\n1767225600 1 1 1 1 1 1 0 -1\n"
    # 8 bytes of header, an 8-byte ID, codec and count, one 17-byte record, a count
    assert len(bytes.fromhex(cli(one)[0])) == 8 + 8 + 2 + 17 + 1


def test_ack(cli):
    assert cli("ack 00050000010303 3\n") == ["3"]
    assert cli("ack 00050000010403 3\n") == ["-1"]
    assert cli("ack 000500 3\n") == ["-1"]


def track(
    cli,
    events,
    moving=6,
    stop=180,
    interval=10,
    turn=30,
    min_turn=3,
    heartbeat=900,
    start_fixes=1,
    start_distance=0,
):
    """Run events through the tracker. The start rule is off unless asked for."""
    lines = [
        f"track {moving} {stop} {interval} {turn} {min_turn} {heartbeat} "
        f"{start_fixes} {start_distance} {len(events)}"
    ]
    lines += [" ".join(str(x) for x in e) for e in events]
    return cli("\n".join(lines) + "\n")


def test_trip(cli):
    events = [
        ("fix", 0, 0, 0),  # parked: first heartbeat
        ("fix", 5, 0, 0),
        ("fix", 10, 30, 90),  # start
        ("fix", 15, 40, 90),
        ("fix", 20, 40, 92),  # interval
        ("fix", 24, 40, 140),  # turn
        ("fix", 25, 40, 180),  # turn, but too soon
        ("fix", 30, 0, 180),  # stopped: the car stopped here
        ("fix", 34, 0, 180),  # standing still on a trip: nothing recorded
        (
            "fix",
            205,
            0,
            180,
        ),  # 180 s since the last fast fix (25), but 175 since it stopped
        (
            "fix",
            210,
            0,
            180,
        ),  # 180 s standing: stop, dated 30, a parked record at 210 with it
        ("last", 211),
    ]
    assert track(cli, events) == [
        "HEARTBEAT",
        "NONE",
        "START",
        "NONE",
        "RECORD",
        "RECORD",
        "NONE",
        "NONE",
        "NONE",
        "NONE",
        "STOP",
        "30",
        "parked",
    ]


def test_a_stop_follows_records_sent_while_standing(cli):
    """A record during the stop (an impact) moves the stop just past it:
    servers ignore a position older than the newest they have."""
    events = [
        ("fix", 0, 30, 90),  # start
        ("fix", 10, 0, 90),  # stopped here
        ("note", 50),  # an impact recorded while standing
        ("fix", 200, 0, 90),  # stop, dated 51
        ("last", 201),
    ]
    assert track(cli, events) == ["START", "NONE", "NONE", "STOP", "51", "parked"]


def test_no_records_on_turns(cli):
    events = [
        ("fix", 0, 30, 90),  # start
        ("fix", 5, 40, 180),  # a turn
        ("fix", 10, 40, 180),  # interval
    ]
    assert track(cli, events, turn=0) == ["START", "NONE", "RECORD"]


def test_trip_starts_and_stops_only(cli):
    """No moving interval: a trip is its start and its stop, turns included."""
    events = [
        ("fix", 0, 0, 0),  # parked: first heartbeat
        ("fix", 10, 30, 90),  # start
        ("fix", 20, 40, 92),
        ("fix", 24, 40, 180),  # a turn
        ("fix", 600, 40, 180),
        ("fix", 610, 0, 180),
        ("fix", 790, 0, 180),  # 180 s since the last fast fix: stop
        ("fix", 1690, 0, 180),  # 900 s parked: heartbeat
    ]
    assert track(cli, events, interval=0) == [
        "HEARTBEAT",
        "START",
        "NONE",
        "NONE",
        "NONE",
        "NONE",
        "STOP",
        "HEARTBEAT",
    ]


# About 11 m per 0.0001 degree of latitude.
PARKED = (52.0, 13.0)


def test_gps_drift_while_parked_starts_no_trip(cli):
    """A still receiver with a weak fix: a few fast fixes, within tens of metres."""
    lat, lon = PARKED
    events = [
        ("at", 0, 0, 0, lat, lon),
        ("at", 2, 9, 40, lat + 0.0001, lon),  # one fast fix
        ("at", 4, 0, 0, lat, lon),
        ("at", 6, 8, 10, lat + 0.0002, lon),  # three in a row, but 22 m away
        ("at", 8, 11, 10, lat + 0.0002, lon + 0.0001),
        ("at", 10, 7, 10, lat + 0.0003, lon),
    ]
    assert track(cli, events, start_fixes=3, start_distance=50) == [
        "HEARTBEAT",
        "NONE",
        "NONE",
        "NONE",
        "NONE",
        "NONE",
    ]


def test_trip_starts_after_sustained_speed_and_distance(cli):
    lat, lon = PARKED
    events = [
        ("at", 0, 0, 0, lat, lon),
        ("at", 2, 20, 0, lat + 0.0002, lon),  # 22 m
        ("at", 4, 25, 0, lat + 0.0004, lon),  # 44 m
        ("at", 6, 30, 0, lat + 0.0006, lon),  # 67 m, third fast fix: start
        ("at", 8, 30, 0, lat + 0.0008, lon),
    ]
    assert track(cli, events, start_fixes=3, start_distance=50) == [
        "HEARTBEAT",
        "NONE",
        "NONE",
        "START",
        "NONE",
    ]


def test_trip_start_needs_fixes_in_a_row(cli):
    lat, lon = PARKED
    far = lat + 0.001  # 111 m
    events = [
        ("at", 0, 0, 0, lat, lon),
        ("at", 2, 20, 0, far, lon),
        ("at", 4, 20, 0, far, lon),
        ("at", 6, 2, 0, far, lon),  # slow: the count starts again
        ("at", 8, 20, 0, far, lon),
        ("at", 10, 20, 0, far, lon),
        ("at", 12, 20, 0, far, lon),
    ]
    assert track(cli, events, start_fixes=3, start_distance=50) == [
        "HEARTBEAT",
        "NONE",
        "NONE",
        "NONE",
        "NONE",
        "NONE",
        "START",
    ]


def test_parked_position_moves_with_each_stop(cli):
    """After a trip, the distance counts from where it stopped."""
    lat, lon = PARKED
    far = lat + 0.01  # about 1.1 km away
    events = [
        ("at", 0, 0, 0, lat, lon),
        ("at", 2, 30, 0, far, lon),  # start (one fast fix needed here)
        ("at", 200, 0, 0, far, lon),  # stopped at far
        ("at", 380, 0, 0, far, lon),  # 180 s standing: stop, parked at far
        ("at", 382, 9, 0, far + 0.0001, lon),  # drift 11 m from there: no trip
    ]
    assert track(cli, events, start_fixes=1, start_distance=50) == [
        "HEARTBEAT",
        "START",
        "NONE",
        "STOP",
        "NONE",
    ]


def test_heartbeats_while_parked(cli):
    events = [
        ("fix", 0, 0, 0),
        ("fix", 899, 0, 0),
        ("fix", 900, 0, 0),
        ("tick", 950),
        ("tick", 1800),
    ]
    assert track(cli, events) == ["HEARTBEAT", "NONE", "HEARTBEAT", "NONE", "HEARTBEAT"]


def test_no_heartbeats_when_off(cli):
    assert track(cli, [("fix", 0, 0, 0), ("tick", 5000)], heartbeat=0) == [
        "NONE",
        "NONE",
    ]


def queue(cli, capacity, ops):
    lines = [f"queue {capacity} {len(ops)}"] + [
        " ".join(str(x) for x in op) for op in ops
    ]
    return cli("\n".join(lines) + "\n")


def test_queue_fills_wraps_and_keeps_order(cli):
    ops = [
        ("push", 1),
        ("push", 2),
        ("push", 3),
        ("push", 4),
        ("pop", 2),
        ("push", 5),
        ("push", 6),
    ]
    # cli() splits on whitespace, so "full" and "rejected" come out as separate items
    assert queue(cli, 3, ops) == [
        "1",
        "1,2",
        "1,2,3",
        "full",
        "rejected",
        "1,2,3",
        "full",
        "3",
        "3,5",
        "3,5,6",
        "full",
    ]


def test_queue_erase_keeps_the_rest_in_order(cli):
    ops = [
        ("push", 1),
        ("push", 2),
        ("pop", 1),
        ("push", 3),
        ("push", 4),
        ("erase", 1),
        ("erase", 9),
        ("pop", 9),
    ]
    assert queue(cli, 3, ops) == [
        "1",
        "1,2",
        "2",
        "2,3",
        "2,3,4",
        "full",
        "2,4",
        "2,4",
        "-",
    ]


# The backlog: records in memory, and with a store (a ring file here) every
# waiting record on file with memory holding the oldest of them.


@pytest.fixture(scope="module")
def backlog_exe(tmp_path_factory):
    exe = tmp_path_factory.mktemp("backlog") / "backlog_cli"
    subprocess.run(
        [
            CXX,
            "-std=c++20",
            "-Wall",
            "-Werror",
            "-I",
            str(COMPONENT),
            "-I",
            str(ROOT / "components" / "teltonika_uplink"),
            "-I",
            str(ROOT / "components" / "compact_gps_uplink"),
            "-I",
            str(ROOT / "components" / "file_queue"),
            str(ROOT / "tests" / "cpp" / "backlog_cli.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )
    return exe


@pytest.fixture
def backlog(backlog_exe, tmp_path):
    def run(*ops, memory=3, store=True, capacity=6):
        path = str(tmp_path / "q.bin") if store else "-"
        result = subprocess.run(
            [str(backlog_exe), str(memory), path, str(capacity), *ops],
            check=True,
            capture_output=True,
            text=True,
        )
        return result.stdout.splitlines()

    return run


def test_backlog_memory_only_drops_oldest_not_in_flight(backlog):
    adds = [f"add:{t}:0" for t in (1, 2, 3)]
    assert backlog(*adds, "add:4:1", "show", store=False) == [
        "added",
        "added",
        "added",
        "dropped oldest",
        "size 3 memory 1 3 4",
    ]
    assert backlog(*adds, "add:4:3", "show", store=False)[-2:] == [
        "dropped",
        "size 3 memory 1 2 3",
    ]


def test_backlog_refills_when_the_store_answers_later(backlog):
    """file_queue's reads answer "not yet" until its writer has read the card:
    memory waits, nothing is lost, and refill() picks them up."""
    adds = [f"add:{t}:0" for t in (1, 2, 3, 4, 5)]
    out = backlog(
        *adds, "slow", "ack:3", "show", "refill", "show", "fast", "refill", "show"
    )
    assert out[-3:] == [
        "size 2 memory",
        "size 2 memory",
        "size 2 memory 4 5",
    ]


def test_backlog_spills_to_the_store_and_refills(backlog):
    adds = [f"add:{t}:0" for t in range(1, 6)]
    assert backlog(*adds, "show", "ack:2", "show", "ack:3", "show")[5:] == [
        "size 5 memory 1 2 3",
        "size 3 memory 3 4 5",
        "size 0 memory",
    ]


def test_backlog_survives_a_restart(backlog):
    adds = [f"add:{t}:0" for t in range(1, 6)]
    assert backlog(*adds, "ack:1", "restart", "show")[-1] == "size 4 memory 2 3 4"
    assert backlog("show", "ack:3", "show") == [
        "size 4 memory 2 3 4",
        "size 1 memory 5",
    ]


def test_backlog_full_store(backlog):
    adds = [f"add:{t}:0" for t in range(1, 7)]
    assert backlog(*adds, "add:7:0", "show")[-2:] == [
        "dropped oldest",
        "size 6 memory 2 3 4",
    ]
    assert backlog("add:8:2", "show")[-2:] == ["dropped", "size 6 memory 2 3 4"]


def test_backlog_carries_on_in_memory_when_the_store_fails(backlog):
    adds = [f"add:{t}:0" for t in range(1, 5)]
    assert backlog(*adds, "fail", "add:5:0", "show", "ack:1", "show")[-3:] == [
        "dropped oldest",
        "size 3 memory 2 3 5",
        "size 2 memory 3 5",
    ]


def stop_times(events, out):
    """The times of the fixes that stopped a trip."""
    return [e[1] for e, d in zip(events, out, strict=True) if d == "STOP"]


def test_creeping_traffic_is_still_driving(cli):
    """Stop-and-go below moving speed, felt by the motion sensor, never counts
    toward a stop; a full stop does, and so does creeping speed with the car
    still (GNSS noise in a parked car)."""
    events = [("fix", 0, 0, 0), ("fix", 10, 30, 90)]  # start
    events += [("felt", 11, 1)]
    events += [("fix", t, 3, 90) for t in range(20, 620, 20)]  # 10 minutes creeping
    events += [("fix", t, 1, 90) for t in range(620, 820, 20)]  # a full stop
    out = track(cli, events)
    assert out[1] == "START"
    assert stop_times(events, out) == [800]  # 180 s after the car stopped (620)


def test_creeping_speed_alone_is_not_driving(cli):
    """Without the car felt moving, creeping speed doesn't hold a trip open."""
    events = [("fix", 0, 0, 0), ("fix", 10, 30, 90), ("felt", 11, 0)]
    events += [("fix", t, 3, 90) for t in range(20, 400, 20)]
    out = track(cli, events)
    assert stop_times(events, out) == [200]


def test_drift_after_the_car_says_still_does_not_keep_the_trip(cli):
    """A parking garage: GNSS drift at moving speed, the car not felt moving.
    Once the car says it stands still (OBD), the drift no longer counts, and the
    stop comes the stop delay after the car stopped; without it the drift holds
    the stop back."""
    # Stopped at 20; ("car", 12, 0): no new trip from the drift
    drive = [("fix", 0, 0, 0), ("fix", 10, 30, 90), ("felt", 11, 0), ("car", 12, 0)]
    drive += [("fix", 20, 1, 90), ("fix", 40, 1, 90)]
    drift = [("fix", t, 7, 90) for t in range(100, 700, 120)]  # every 2 minutes
    drift += [("fix", t, 1, 90) for t in range(700, 1200, 20)]
    assert stop_times(drift, track(cli, drive + drift)[len(drive) :]) == [
        880
    ]  # 180 s after the last drift (580), at the next fix
    events = drive + [("still", 60, 1)] + drift
    out = track(cli, events)
    assert stop_times(events, out) == [
        220
    ]  # the first fix 180 s after the car stopped (20)


def test_the_car_felt_moving_after_saying_still_drives_on(cli):
    """A car that says it stopped, then drives off (felt moving): its fixes
    count again, and the trip goes on."""
    events = [
        ("fix", 0, 0, 0),
        ("fix", 10, 30, 90),
        ("felt", 11, 0),
        ("fix", 20, 1, 90),
    ]
    events += [("still", 80, 1), ("fix", 100, 20, 90)]  # not felt: drift
    events += [
        ("felt", 110, 1),
        ("fix", 120, 20, 90),
        ("felt", 130, 0),
    ]  # felt: counts, and clears it
    events += [
        ("fix", t, 20, 90) for t in range(200, 900, 100)
    ]  # a smooth road, not felt
    out = track(cli, events)
    assert stop_times(events, out) == []


def test_the_car_saying_it_moves_clears_still(cli):
    events = [
        ("fix", 0, 0, 0),
        ("fix", 10, 30, 90),
        ("felt", 11, 0),
        ("fix", 20, 1, 90),
    ]
    events += [("still", 80, 1), ("still", 140, 0)]
    events += [("fix", t, 20, 90) for t in range(200, 900, 100)]
    assert stop_times(events, track(cli, events)) == []


def test_a_red_light_does_not_end_the_trip_on_a_smooth_road(cli):
    """The Volvo, 2026-12-24: the car said it stood still at a light, then drove
    on for minutes without the motion sensor feeling it, and the trip ended at
    83 km/h."""
    events = [
        ("fix", 0, 0, 0),
        ("fix", 10, 30, 90),
        ("felt", 11, 0),
        ("fix", 20, 0, 90),
        ("still", 30, 1),
    ]
    events += [("fix", t, 60, 90) for t in range(40, 900, 20)]
    assert stop_times(events, track(cli, events)) == []


def test_garage_noise_is_not_sure_driving(cli):
    """The Volvo, 2026-12-25: in the garage, switched off, fixes from three to
    five satellites read up to 163 km/h and kept the trip going 5 minutes more."""
    events = [
        ("fix", 0, 0, 0),
        ("fix", 10, 30, 90),
        ("felt", 11, 0),
        ("car", 12, 0),
        ("fix", 20, 0, 90),
        ("still", 30, 1),
    ]
    noise = [(t, 160, 90) for t in range(40, 100, 10)]
    quiet = [("fix", t, 0, 90) for t in range(100, 600, 20)]
    weak = events + [("weak", *f) for f in noise] + quiet
    assert stop_times(weak, track(cli, weak)) == [200]  # 180 s after it stopped (20)
    solid = events + [("fix", *f) for f in noise] + quiet
    assert stop_times(solid, track(cli, solid)) == [280]


def test_sure_driving_starts_a_trip_the_motion_sensor_missed(cli):
    lat, lon = PARKED
    drive = [("at", 2 * i, 60, 0, lat + 0.0003 * i, lon) for i in range(1, 15)]
    events = [("at", 0, 0, 0, lat, lon), ("car", 1, 0), *drive]
    out = track(cli, events, start_fixes=3, start_distance=50)
    assert out.count("START") == 1
    # Not before 300 m from where it was parked (0.0027 degrees)
    assert events[out.index("START")][4] >= lat + 0.0027
    # Drift is slower, or nearer: no trip
    slow = [(*e[:2], 25, *e[3:]) if e[0] == "at" else e for e in events]
    near = [(*e[:4], lat + 0.001, lon) if e[0] == "at" else e for e in events]
    for quiet in (slow, near):
        got = track(cli, quiet, start_fixes=3, start_distance=50)
        assert "START" not in got


def test_trip_starts_only_while_the_car_is_on(cli):
    """Drift with the car off starts no trip; once it's on, the count starts."""
    lat, lon = PARKED
    far = lat + 0.001  # 111 m
    events = [
        ("car", 0, 0),
        ("at", 0, 0, 0, lat, lon),
        ("at", 2, 20, 0, far, lon),
        ("at", 4, 20, 0, far, lon),
        ("at", 6, 20, 0, far, lon),  # three fast fixes 111 m away, but the car is off
        ("car", 7, 1),
        ("at", 8, 20, 0, far, lon),
        ("at", 10, 20, 0, far, lon),
        ("at", 12, 20, 0, far, lon),  # three since the car came on: start
        ("car", 13, 0),  # off during the trip (stop-start at a light): the trip goes on
        ("at", 22, 20, 0, far + 0.001, lon),
    ]
    assert track(cli, events, start_fixes=3, start_distance=50) == [
        "NONE",
        "HEARTBEAT",
        "NONE",
        "NONE",
        "NONE",
        "NONE",
        "NONE",
        "NONE",
        "START",
        "NONE",
        "RECORD",
    ]


# Compact batches for the Home Assistant integration (compact.h, tests/compact.py).


def compact(cli, records, capacity=1024, sequence=7, base=1_700_000_000):
    lines = [f"compact {capacity} {sequence} {base} {len(records)}"]
    lines += [" ".join(str(x) for x in r) for r in records]
    out = cli("\n".join(lines) + "\n")
    return int(out[0]), bytes.fromhex(out[1])


@pytest.mark.parametrize(
    ("answer", "bits"),
    [
        ("-", 0),
        ("A", 1),
        ("L", 2),
        ("AL", 3),
        ("ALV", 3),
        ("B", 0),
        ("ZA", 1),
        ("x", 0),
        ("C", 16),
        ("R", 32),
        ("CLR", 50),
    ],
)
def test_requests_in_home_assistants_answer(cli, answer, bits):
    # A letter each; letters the firmware doesn't know (or no longer does) are skipped.
    assert cli(f"requests {answer}\n") == [str(bits)]


def test_log_chunk_header(cli):
    from compact import decode_log_chunk

    header = bytes.fromhex(cli("logheader 1 4096 1048575\n")[0])
    chunk = decode_log_chunk(header + b"lines")
    assert (chunk.file, chunk.offset, chunk.size, chunk.data) == (
        1,
        4096,
        1048575,
        b"lines",
    )


@pytest.mark.parametrize(
    ("answer", "place"),
    [
        ("@1,4096", "1 4096"),
        ("@0,0", "0 0"),
        ("@0,4294967295", "0 4294967295"),
        ("@0,4294967296", "none"),
        ("@2,5", "none"),
        ("@1,", "none"),
        ("@1,12x", "none"),
        ("L", "none"),
    ],
)
def test_where_an_upload_goes_on(cli, answer, place):
    assert cli(f"logplace {answer}\n") == place.split()


@pytest.mark.parametrize(
    ("local", "offered", "link"),
    [
        (
            "http://192.168.1.5:8123/api/webhook/abc",
            "https://x.ui.nabu.casa/api/fw/key",
            "http://192.168.1.5:8123/api/fw/key",
        ),
        (
            "https://ha.lan/api/webhook/abc",
            "https://x/api/fw/k",
            "https://ha.lan/api/fw/k",
        ),
        ("http://ha:8123", "https://x/api/fw/k", "http://ha:8123/api/fw/k"),
        ("http:///api/webhook/abc", "https://x/api/fw/k", "none"),
        ("ha.lan/api", "https://x/api/fw/k", "none"),
        ("http://ha.lan/a", "https://x", "none"),
        ("http://ha.lan/a", "https://x/" + "p" * 60, "none"),
    ],
)
def test_the_firmware_link_at_home(cli, local, offered, link):
    assert cli(f"locallink {local} {offered}\n") == [link]


def test_a_fresh_chunk(cli):
    from compact import decode_log_chunk

    assert cli("logfresh\n") == ["81"]
    header = bytes([2, 0x81]) + bytes(8)
    assert decode_log_chunk(header).fresh
    assert decode_log_chunk(header).file == 1


def test_compact_round_trip(cli):
    from compact import decode as decode_compact

    t = 1_700_000_000
    records = [
        # kind time has lat lon speed course sats hdop battery_mv [alt]
        (1, t, 2, 43.818481, -72.278662, 12, 91, 9, 12, 14100, 237),
        (0, t + 10, 2, 43.819001, -72.277001, 48.6, 359.9, 10, 9, 0, 241),
        (0, t + 20, 1, 43.821777, -72.270000, 95, 180, 11, 8, 0),
        (2, t + 400, 2, 43.821700, -72.270100, 0, 0, 11, 8, 12600, 230),
        (3, t + 1300, 0, 0, 0, 0, 0, 0, 0, 12500),  # heartbeat without a fix
    ]
    added, batch = compact(cli, records, sequence=513, base=t)
    assert added == len(records)
    sequence, got = decode_compact(batch)
    assert sequence == 513
    assert [r.kind for r in got] == ["start", "fix", "fix", "stop", "heartbeat"]
    assert [r.time for r in got] == [t, t + 10, t + 20, t + 400, t + 1300]
    tol = 8e-6  # positions are float32 on the device: under a metre
    assert got[0].latitude == pytest.approx(43.818481, abs=tol)
    assert got[0].longitude == pytest.approx(-72.278662, abs=tol)
    assert got[2].latitude == pytest.approx(43.821777, abs=tol)
    assert [r.speed_kmh for r in got[:4]] == [12, 49, 95, 0]
    assert [r.course for r in got[:4]] == [90, 358, 180, 0]
    assert got[0].satellites == 9 and got[0].hdop == pytest.approx(1.2)
    assert [r.altitude for r in got] == [237, 241, None, 230, None]
    assert [r.battery_v for r in got] == [14.1, None, None, 12.6, 12.5]
    assert got[4].latitude is None
    # As posted: base64 text
    import base64

    from compact import decode_body

    assert decode_body(base64.b64encode(batch)) == (sequence, got)


def test_compact_records_while_driving_are_small(cli):
    t = 1_700_000_000
    lat, lon = 43.8, -72.27
    records = [
        (
            0,
            t + 10 * i,
            2,
            lat + 0.0008 * i,
            lon + 0.0011 * i,
            90,
            45,
            10,
            9,
            0,
            240 + i,
        )
        for i in range(31)
    ]
    added, batch = compact(cli, records, base=t)
    assert added == 31
    # After the first, a record 10 s and about 130 m on: 11 bytes (GH3000: 19)
    per_record = (len(batch) - 7 - 19) / 30
    assert per_record <= 11


def test_compact_stops_when_full(cli):
    t = 1_700_000_000
    records = [(0, t + i, 1, 43.8, -72.27, 50, 0, 9, 9, 0) for i in range(20)]
    added, batch = compact(cli, records, capacity=60, base=t)
    assert 0 < added < 20
    assert len(batch) <= 60
    from compact import decode as decode_compact

    assert len(decode_compact(batch)[1]) == added


@pytest.mark.parametrize("data", [b"", b"\x01", b"\x01\x02", b"\xff\x00\x7f", bytes(9)])
def test_base64_matches_python(cli, data):
    import base64

    out = cli(f"base64 {data.hex() or '-'}\n")
    expected = base64.b64encode(data).decode()
    assert (out[0] if out else "") == expected


@pytest.mark.parametrize("head_len", [0, 1, 10, 14])
@pytest.mark.parametrize("fill_len", [0, 1, 2, 3, 299, 300, 301, 1000])
@pytest.mark.parametrize("piece", [3, 12, 300])
def test_streamed_body_matches_python(cli, head_len, fill_len, piece):
    """A body sent in pieces (a log chunk's header, then the file, never in
    memory whole) is the same base64 text as the whole body encoded at once."""
    import base64

    head = bytes((7 * i + 1) % 256 for i in range(head_len))
    fill = bytes((13 * i + 5) % 256 for i in range(fill_len))
    out = cli(f"stream {head.hex() or '-'} {fill.hex() or '-'} {piece}\n")
    assert (out[0] if out else "") == base64.b64encode(head + fill).decode()


def test_extras_in_every_format(cli):
    """Temperature, signal, impact and the next report ride along where each
    format has room for them, and old readers skip what they don't know."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    extras = "extras 1 -7 -85 43 360\n"
    (hex_packet,) = cli(extras + f"packet 1 1 car1 1\n{t} 1 43.8 -72.3 0 0 9 12600 0\n")
    (rec,) = decode(bytes.fromhex(hex_packet))["records"]
    # Traccar keeps them as io attributes: 249 is -7 deg C, 85 is -85 dBm, 43 is 4.3 g
    assert rec["io72"] == 249 and rec["io205"] == 85 and rec["io247"] == 43
    assert rec["io240"] == 0 and rec["io67"] == 12600

    lines = extras + f"compact 1024 7 {t} 1\n3 {t} 1 43.8 -72.3 0 0 9 9 12600\n"
    out = cli(lines)
    _, (got,) = decode_compact(bytes.fromhex(out[1]))
    assert (got.temperature, got.signal, got.impact_g, got.next_report_min) == (
        -7,
        -85,
        4.3,
        360,
    )
    assert got.battery_v == 12.6 and got.kind == "heartbeat"

    # Without extras nothing is added.
    out = cli(f"compact 1024 7 {t} 1\n3 {t} 0 0 0 0 0 0 0 12600\n")
    assert len(bytes.fromhex(out[1])) == 7 + 3


def test_a_crash_and_a_rollover_in_every_format(cli):
    """A crash's change of speed and a rollover ride with its peak: numbered IO
    elements in GH3000, the compact format's extras 19 and 20, and in codec 8
    Teltonika's crash IO (Traccar's accident alarm) for either."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    crash = "extras 0 0 0 87 0\ncrash 32 0\n"
    rollover = "crash 0 1\n"
    record = f"packet 1 1 car1 1\n{t} 1 43.8 -72.3 0 0 9 0 0\n"
    (rec,) = decode(bytes.fromhex(cli(crash + record)[0]))["records"]
    assert (rec["io247"], rec["io248"]) == (87, 32) and "io249" not in rec
    (rec,) = decode(bytes.fromhex(cli(rollover + record)[0]))["records"]
    assert rec["io249"] == 1 and "io247" not in rec

    for lines in (crash, rollover):
        (hex_packet,) = cli("codec 8\n" + lines + record)
        (rec,) = decode_codec8(bytes.fromhex(hex_packet))["records"]
        assert rec["io247"] == 1 and rec["event"] == 247 and rec["priority"] == 2

    batch = f"compact 1024 7 {t} 1\n0 {t} 1 43.8 -72.3 0 0 9 9 0\n"
    _, (got,) = decode_compact(bytes.fromhex(cli(crash + batch)[1]))
    assert (got.impact_g, got.crash_kmh, got.rollover) == (8.7, 32, False)
    _, (got,) = decode_compact(bytes.fromhex(cli(rollover + batch)[1]))
    assert (got.impact_g, got.crash_kmh, got.rollover) == (None, None, True)


def test_compact_carries_the_trip_totals_on_the_stop(cli):
    from compact import decode as decode_compact

    t = 1_700_000_000
    stop = f"2 {t} 1 43.8 -72.3 0 0 9 9 0"
    out = cli(f"tripsum 23456 112\ncompact 1024 7 {t} 1\n{stop}\n")
    _, (got,) = decode_compact(bytes.fromhex(out[1]))
    assert got.kind == "stop"
    assert (got.trip_distance_m, got.trip_max_speed_kmh) == (23456, 112)


def test_compact_carries_the_vehicle_on_the_stop(cli):
    """The vehicle's values ride on the stop, the fault codes with a count above
    0, the VIN with the identity."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    stop = f"2 {t} 1 43.8 -72.3 0 0 9 9 0"
    lines = (
        "vehicle 84 51 2 1 101070200\n"
        "vehicletext WP0ZZZ99ZTS392124 P0420_P0171 P0300\n"
        f"compact 1024 7 {t} 1\n{stop}\n"
    )
    _, (got,) = decode_compact(bytes.fromhex(cli(lines)[1]))
    assert (got.fuel_level, got.ev_battery, got.fault_count) == (84, 51, 2)
    assert got.check_engine is True and got.odometer_m == 101_070_200
    assert got.fault_codes == "P0420 P0171" and got.vin == "WP0ZZZ99ZTS392124"
    assert got.pending_codes == "P0300"


def test_compact_carries_every_code_read(cli):
    """Eight codes, as many as the dongle reads, whole in each list."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    codes = [f"P04{n:02}" for n in range(8)]
    text = "_".join(codes)
    lines = (
        "vehicle 84 255 8 1 0\n"
        f"vehicletext WP0ZZZ99ZTS392124 {text} {text}\npermanent {text}\n"
        f"identity {'M' * 32} {'F' * 32}\n"
        f"compact 1024 7 {t} 1\n2 {t} 1 43.8 -72.3 0 0 9 9 0\n"
    )
    _, (got,) = decode_compact(bytes.fromhex(cli(lines)[-1]))
    for value in (got.fault_codes, got.pending_codes, got.permanent_codes):
        assert value.split() == codes


def test_compact_sends_no_codes_without_a_count(cli):
    from compact import decode as decode_compact

    t = 1_700_000_000
    stop = f"2 {t} 1 43.8 -72.3 0 0 9 9 0"
    text = "vehicle 84 255 0 0 0\nvehicletext - P0420 ~\n"
    lines = f"{text}compact 1024 7 {t} 1\n{stop}\n"
    _, (got,) = decode_compact(bytes.fromhex(cli(lines)[1]))
    assert got.fault_count == 0 and got.check_engine is False
    assert got.fault_codes is None and got.vin is None and got.ev_battery is None
    assert got.pending_codes is None  # not read


def test_compact_says_when_no_codes_are_pending(cli):
    """Read and none pending: an empty text, so Home Assistant clears them."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    stop = f"2 {t} 1 43.8 -72.3 0 0 9 9 0"
    fix = f"0 {t} 1 43.8 -72.3 30 0 9 9 0"
    lines = f"vehicletext - - -\ncompact 1024 7 {t} 2\n{fix}\n{stop}\n"
    _, (moving, got) = decode_compact(bytes.fromhex(cli(lines)[1]))
    assert got.pending_codes == "" and moving.pending_codes is None


def test_compact_carries_permanent_codes_on_stops(cli):
    """Permanent codes (service 0A) ride on stops once read; empty says none."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    stop = f"2 {t} 1 43.8 -72.3 0 0 9 9 0"
    fix = f"0 {t} 1 43.8 -72.3 30 0 9 9 0"
    out = cli(
        f"compact 1024 6 {t} 1\n{stop}\n"
        f"permanent U0100\ncompact 1024 7 {t} 2\n{fix}\n{stop}\n"
        f"permanent -\ncompact 1024 8 {t} 1\n{stop}\n"
    )
    _, (unread,) = decode_compact(bytes.fromhex(out[1]))
    _, (moving, got) = decode_compact(bytes.fromhex(out[3]))
    _, (cleared,) = decode_compact(bytes.fromhex(out[5]))
    assert unread.permanent_codes is None and moving.permanent_codes is None
    assert got.permanent_codes == "U0100" and cleared.permanent_codes == ""


def test_compact_carries_the_identity_on_the_first_record(cli):
    """Model and firmware version ride on the batch's first record only."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    lines = (
        "identity ONE+_Model_B 0.1.0+ff6a429\n"
        f"compact 1024 7 {t} 2\n"
        f"3 {t} 0 0 0 0 0 0 0 12600\n"
        f"3 {t + 60} 0 0 0 0 0 0 0 12600\n"
    )
    out = cli(lines)
    _, (first, second) = decode_compact(bytes.fromhex(out[1]))
    assert (first.model, first.firmware) == ("ONE+_Model_B", "0.1.0+ff6a429")
    assert second.model is None and second.firmware is None
    # The next batch has none unless set again.
    out = cli(f"compact 1024 8 {t} 1\n3 {t} 0 0 0 0 0 0 0 12600\n")
    assert len(bytes.fromhex(out[1])) == 7 + 3


def test_compact_carries_the_image_with_the_identity(cli):
    """The running image's ID rides with the identity (firmware updates), once."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    lines = (
        "identity ONE+_Model_B 0.1.0\n"
        "image 3f2a9c01d4e5b6a7\n"
        f"compact 1024 7 {t} 2\n"
        f"3 {t} 0 0 0 0 0 0 0 12600\n"
        f"3 {t + 60} 0 0 0 0 0 0 0 12600\n"
    )
    _, (first, second) = decode_compact(bytes.fromhex(cli(lines)[1]))
    assert first.image == "3f2a9c01d4e5b6a7" and first.model == "ONE+_Model_B"
    assert second.image is None


def test_firmware_offer_in_the_answer(cli):
    """A batch's answer asks for an update with a letter (U any network, W
    Wi-Fi only); the answer to the dongle's request for the link has the
    letter, then "<md5> <size> <url>" on a second line: the MD5 and size of
    the image as installed, the download deflated."""
    md5 = "0123456789abcdef0123456789abcdef"
    url = "https://example.ui.nabu.casa/api/compact_gps_tracker_firmware/abc123"
    lines = [
        f"requests AU|{md5}~1177291~{url}",
        f"requests W|{md5}~1177291~{url}",
        f"offer AU|{md5}~1177291~{url}",
        f"offer U|{md5}~1177291~{url}~trailing",
        "offer AL",
        f"offer U|{md5.upper()}~1177291~{url}",
        f"offer U|{md5}~1177291~http://example/firmware",
        f"offer U|{md5[:31]}~1177291~{url}",
        f"offer U|{md5}~{url}",
        f"offer U|{md5}~0~{url}",
        f"offer U|{md5}~1234567890~{url}",
    ]
    assert cli("\n".join(lines) + "\n") == [
        "5",
        "8",
        f"{md5}|1177291|{url}",
        f"{md5}|1177291|{url}",
        "none",
        "none",
        "none",
        "none",
        "none",
        "none",
        "none",
    ]


def test_compact_carries_the_mac_with_the_identity(cli):
    """The MAC address rides with the model and firmware: 8 bytes, once."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    lines = (
        "identity ONE+_Model_B 0.1.0 7C9EBDFA850C\n"
        f"compact 1024 7 {t} 2\n"
        f"3 {t} 0 0 0 0 0 0 0 12600\n"
        f"3 {t + 60} 0 0 0 0 0 0 0 12600\n"
    )
    _, (first, second) = decode_compact(bytes.fromhex(cli(lines)[1]))
    assert first.mac == "7c:9e:bd:fa:85:0c" and first.model == "ONE+_Model_B"
    assert second.mac is None


def test_compact_carries_the_cellular_data_once_a_batch(cli):
    """The cellular data total rides on the batch's first record: 5 bytes."""
    from compact import decode as decode_compact

    t = 1_700_000_000
    lines = (
        "cellular 4000000123\n"
        f"compact 1024 7 {t} 2\n"
        f"3 {t} 0 0 0 0 0 0 0 12600\n"
        f"3 {t + 60} 0 0 0 0 0 0 0 12600\n"
        f"compact 1024 8 {t} 1\n"
        f"3 {t + 120} 0 0 0 0 0 0 0 12600\n"
    )
    out = cli(lines)
    _, (first, second) = decode_compact(bytes.fromhex(out[1]))
    assert first.cellular_bytes == 4_000_000_123 and second.cellular_bytes is None
    _, (third,) = decode_compact(bytes.fromhex(out[3]))
    assert third.cellular_bytes is None


def test_compact_cuts_long_identity_text(cli):
    from compact import decode as decode_compact

    t = 1_700_000_000
    out = cli(f"identity {'M' * 40} -\ncompact 1024 7 {t} 1\n3 {t} 0 0 0 0 0 0 0 0\n")
    _, (got,) = decode_compact(bytes.fromhex(out[1]))
    assert got.model == "M" * 32 and got.firmware is None


def test_compact_skips_unknown_extras():
    from compact import decode as decode_compact

    header = bytes([1, 0, 0, 0, 0, 0, 0])
    # A heartbeat with extras: an unknown 2-byte one (id 9), an unknown
    # length-prefixed one (id 10), then a temperature.
    record = bytes([0x23, 0, 3, 0x49, 1, 2, 0xCA, 2, 7, 7, 0x01, 21])
    (got,) = decode_compact(header + record)[1]
    assert got.temperature == 21


def test_a_clock_stepping_back_changes_nothing(cli):
    """After deep sleep the clock runs fast and SNTP sets it back: no extra
    heartbeat, and a trip under way doesn't stop."""
    events = [
        ("tick", 1000),  # parked: a heartbeat
        ("tick", 940),  # the clock is set back a minute
        ("tick", 1001),
        ("fix", 1100, 30, 90),  # a trip starts
        ("fix", 1105, 30, 90),
        ("fix", 1040, 30, 90),  # set back again mid-trip
        ("fix", 1050, 30, 90),  # interval
    ]
    assert track(cli, events) == [
        "HEARTBEAT",
        "NONE",
        "NONE",
        "START",
        "NONE",
        "NONE",
        "NONE",
    ]


def test_a_resumed_trip_goes_on_while_driving(cli):
    events = [
        ("resfrom", 1000, 990),
        ("fix", 1000, 50, 90),  # still driving: no new start, the trip goes on
        ("fix", 1010, 50, 90),
        ("fix", 1200, 0, 90),  # stopped
        ("fix", 1400, 0, 90),  # 200 s standing: stop
    ]
    assert track(cli, events) == ["NONE", "RECORD", "RECORD", "NONE", "STOP"]


def test_a_trip_begins_at_its_first_fast_fix_without_earlier_motion(cli):
    assert cli("startat 1000 0 300") == ["1000"]  # no run of movement
    assert cli("startat 1000 1000 300") == ["1000"]
    assert cli("startat 1000 1005 300") == ["1000"]  # felt only after GNSS saw it


def test_a_trip_begins_when_the_motion_sensor_first_felt_it(cli):
    # The receiver found its first fix 4 minutes into the drive
    assert cli("startat 1240 1000 300") == ["1000"]


def test_motion_long_before_the_first_fast_fix_is_not_the_trip(cli):
    # Loading the car for 10 minutes, then driving off without a pause
    assert cli("startat 2000 1400 300") == ["1700"]
    assert cli("startat 2000 1400 0") == ["2000"]


def test_a_trip_goes_on_through_a_restart_only_if_the_car_moves_again_soon(cli):
    # The car moving again within the stop delay of the last fast fix: the
    # power blinked while driving
    assert cli("wenton 1100 1000 180") == ["1"]
    # Parked, then unplugged or the power cut: it stopped at the last fast fix
    assert cli("wenton 1180 1000 180") == ["0"]
    assert cli("wenton 30000 1000 180") == ["0"]
    # A clock behind the saved fix can't say it ended
    assert cli("wenton 900 1000 180") == ["1"]


def test_a_trip_resumed_from_its_last_fast_fix_stops_on_time(cli):
    events = [
        ("resfrom", 1000, 990),
        ("fix", 1000, 0, 90),  # standing in traffic after the restart: nothing recorded
        ("fix", 1100, 0, 90),
        ("fix", 1170, 0, 90),  # 180 s since the last fast fix, before the restart
        (
            "fix",
            1180,
            0,
            90,
        ),  # 180 s since it stopped (taken as just after that fix): stop
    ]
    assert track(cli, events) == ["NONE", "NONE", "NONE", "NONE", "STOP"]


def ackwin(cli, ops):
    out = cli(
        f"ackwin {len(ops)}\n" + "\n".join(" ".join(map(str, o)) for o in ops) + "\n"
    )
    return [int(x) for x, o in zip(out, ops, strict=True) if o[0] == "ack"]


def test_a_late_answer_to_an_earlier_packet_counts(cli):
    # Packet 3 went unanswered for 30 s; packet 4 went with the same 6
    # records and 2 more; then packet 3's answer arrives
    ops = [("sent", 3, 6), ("sent", 4, 8), ("ack", 3, 6), ("ack", 4, 8)]
    # The 6 are taken; packet 4's answer then covers only the 2 still queued
    assert ackwin(cli, ops) == [6, 2]


def test_an_answer_to_the_latest_packet_covers_the_earlier_ones(cli):
    ops = [("sent", 3, 6), ("sent", 4, 8), ("ack", 4, 8), ("ack", 3, 6)]
    assert ackwin(cli, ops) == [8, -1]  # packet 3's records went with packet 4's


def test_the_window_forgets_the_oldest_packets(cli):
    ops = [("sent", i, 5) for i in range(1, 6)] + [("ack", 1, 5), ("ack", 2, 5)]
    assert ackwin(cli, ops) == [-1, 5]


def totals(cli, lines):
    distance, top = cli(f"totals {len(lines)}\n" + "\n".join(lines) + "\n")
    return int(distance), int(top)


def test_trip_totals_count_distance_and_top_speed(cli):
    # 0.001 degree of latitude is about 111 m.
    lines = ["start 52.000 13.000 20", "fix 52.001 13.000 50"]
    lines += ["fix 52.002 13.000 90", "fix 52.003 13.000 40"]
    distance, top = totals(cli, lines)
    assert 330 <= distance <= 336
    assert top == 90


def test_trip_totals_ignore_drift_while_standing(cli):
    # Standing at a light: fixes wander 10 m either way at 0 km/h, then it drives on.
    lines = ["start 52.000 13.000 20", "fix 52.001 13.000 30"]
    wander = [52.0011, 52.0009] * 15
    lines += [f"fix {lat:.4f} 13.000 0" for lat in wander]
    lines += ["fix 52.002 13.000 30"]
    distance, _ = totals(cli, lines)
    assert 220 <= distance <= 224  # the 600 m of wandering isn't counted


def test_trip_totals_carry_on_after_a_restart(cli):
    lines = ["resume 52.001 13.000 0 1000 70", "fix 52.002 13.000 30"]
    distance, top = totals(cli, lines)
    assert 1110 <= distance <= 1112
    assert top == 70


STOP = 1_800_000_000
# standby_after, a 6-hour heartbeat wake, a minute's margin
PROMISE_MIN = (600 + 6 * 3600 + 60 + 59) // 60


@pytest.mark.parametrize(
    ("sleep_after_s", "promised", "expected"),
    [
        (300, True, "covered"),  # sleeps as the stop said: no report of its own
        (600, True, "covered"),
        (900, True, "covered"),  # a little later (a log upload): still within it
        (1200, True, "sent"),  # later still (kept awake): it says so
        (300, False, "sent"),  # no promise (not asked for, or something queued since)
    ],
)
def test_a_stop_says_when_the_next_report_comes(cli, sleep_after_s, promised, expected):
    sleep = STOP + sleep_after_s
    note_min = (6 * 3600 + 60 + 59) // 60
    minutes = PROMISE_MIN if promised else 0
    assert cli(f"promise {STOP} {minutes} {sleep} {note_min}") == [expected]


def test_a_batch_counts_as_taken_on_a_202(cli):
    """Home Assistant says 200 for a webhook it doesn't know (while it starts,
    say): once the integration has said 202 on a way, a 200 there isn't enough."""
    script = """
    taken 200 remote
    taken 413 remote
    taken 202 remote
    taken 200 remote
    taken 204 remote
    taken 200 local
    taken 202 local
    taken 200 local
    taken 202 remote
    taken -1 remote
    """
    assert cli(script) == list("1010011010")


def test_a_refused_full_batch_waits_for_the_interval(cli):
    """A batch nobody takes goes again at the send interval, not at once for as
    long as a full batch is waiting (each try costs its data)."""
    script = """
    timer sent 1000
    timer due 1001 0
    timer due 1001 39
    timer due 1001 40
    timer sent 1001
    timer refused
    timer due 1002 40
    timer due 1270 80
    timer due 1271 80
    timer sent 1271
    timer refused
    timer flush
    timer due 1272 80
    timer sent 1272
    timer refused
    timer due 1273 80
    timer offline
    timer due 1274 80
    timer sent 1274
    timer took
    timer due 1275 40
    """
    assert cli(script) == list("0010011011")
