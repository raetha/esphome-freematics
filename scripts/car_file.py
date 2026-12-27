#!/usr/bin/env python3
"""Write a car's file (packages/cars/) from what packages/car-capture.yaml recorded.

    python3 scripts/car_file.py car-capture.log --issue issue.md --out result

--issue is the "Car support" issue's text, for the car's name and what its
dashboard showed. In the output directory: report.md (what was found, posted on
the issue), result.json, and, when there's enough for one, the car's file.

No guessing: each broadcast's bytes are tried against what the same log says
from elsewhere (the GPS speed, the distance driven, the car's own answers, the
dashboard), and only what follows closely is used. The log is a stranger's
file: nothing in it is run, or copied into the output other than numbers.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from bisect import bisect_left
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# How the workflow finds its own comment again
MARKER = "<!-- car-support -->"
MPH = 1.609344

# Speed as cars send it, in km/h a step
SPEED_SCALES = sorted(
    unit * step
    for unit in (1.0, MPH, 3.6)
    for step in (1, 0.5, 0.1, 0.05, 0.01, 1 / 16, 1 / 32, 1 / 64, 1 / 128, 1 / 256)
)
ODOMETER_SCALES = [unit * step for unit in (1.0, MPH) for step in (1, 0.1, 0.01)]
BATTERY_SCALES = [0.01, 0.1, 0.4, 0.5, 100 / 255, 1.0]
VALUES = {
    0x2F: "fuel level",
    0x46: "outside temperature",
    0x5B: "hybrid or EV battery",
    0xA6: "odometer",
    0x01: "check engine light and fault codes",
    0x42: "battery voltage",
}


@dataclass
class Capture:
    bus: str | None = None
    vin: str | None = None
    modules: int = 0
    lists: dict[int, int] = field(default_factory=dict)
    answers: dict[int, tuple[int, bytes]] = field(default_factory=dict)
    frames: dict[int, list[tuple[int, bytes]]] = field(default_factory=dict)
    gps: list[tuple[int, float]] = field(default_factory=list)
    vin_parts: dict[int, set[tuple[int, int, int, int]]] = field(default_factory=dict)
    # (line number's time, frames heard of each ID in the 30 s before)
    summaries: list[tuple[int, dict[int, int]]] = field(default_factory=list)
    heard_off: bool = False
    complete: bool = False

    def supports(self, pid: int) -> bool:
        bits = self.lists.get((pid - 1) // 0x20 * 0x20, 0)
        return bool(bits >> (31 - (pid - 1) % 0x20) & 1)


def parse(text: str) -> Capture:
    cap = Capture()
    now = 0
    for raw in text.splitlines():
        line = raw.split("]: ", 1)[-1].rstrip()
        if line.startswith("Car capture 1:"):
            # Another go, or after a restart: its clock may start again
            if len(cap.gps) < 60:
                cap.frames.clear()
                cap.gps.clear()
                cap.summaries.clear()
            else:
                break
        elif m := re.fullmatch(
            r"(\d+) ([0-9A-F]{3,8}): ((?:[0-9A-F]{2} ?){1,8})(?: ?\(new ID\))?", line
        ):
            now = int(m[1])
            cap.frames.setdefault(int(m[2], 16), []).append(
                (now, bytes.fromhex(m[3].replace(" ", "")))
            )
        elif m := re.fullmatch(r"(\d+) GPS speed (\d+\.\d) km/h", line):
            now = int(m[1])
            cap.gps.append((now, float(m[2])))
        elif m := re.fullmatch(
            r"\d+ ([0-9A-F]{3,8}): characters (\d+) to (\d+) of the VIN from byte "
            r"(\d), not logged \(byte 0: ([0-9A-F]{2})\)",
            line,
        ):
            cap.vin_parts.setdefault(int(m[1], 16), set()).add(
                (int(m[2]), int(m[3]), int(m[4]), int(m[5], 16))
            )
        elif m := re.fullmatch(r"Listening on (11|29)-bit IDs", line):
            cap.bus = f"can_{m[1]}bit_500k"
        elif re.fullmatch(r"\d+ IDs so far, \d+ damaged lines; .*", line):
            cap.summaries.append((now, {}))
        elif cap.summaries and re.fullmatch(
            r" *[0-9A-F]{3,8} x\d+(?:, [0-9A-F]{3,8} x\d+)*,?", line
        ):
            for key, count in re.findall(r"([0-9A-F]{3,8}) x(\d+)", line):
                cap.summaries[-1][1][int(key, 16)] = int(count)
        elif m := re.fullmatch(r"01([0-9A-F]{2}) lists ([0-9A-F]{8})", line):
            cap.lists[int(m[1], 16)] = int(m[2], 16)
        elif m := re.match(
            r"(\d+) 01([0-9A-F]{2}) answered: 41 \2 ((?:\w\w ?)+)", line
        ):
            data = m[3].split(" 41 ")[0].replace(" ", "")
            if re.fullmatch(r"(?:[0-9A-F]{2})+", data):
                cap.answers[int(m[2], 16)] = (int(m[1]), bytes.fromhex(data))
        elif m := re.fullmatch(
            r"0100 on (?:11|29)-bit IDs: (\d+) modules answered", line
        ):
            cap.modules = int(m[1])
        elif m := re.fullmatch(r"VIN: ([0-9A-Z]{8})\*([0-9A-Z]{2})\*+", line):
            cap.vin = m[1]
        elif line == "Stopped: the car is off":
            cap.heard_off = True
        elif line == "The capture is complete":
            cap.complete = True
    return cap


# --- comparing


def at_time(samples: list[tuple[int, float]], when: int, within: int) -> float | None:
    """The value at a time, between the two samples around it."""
    i = bisect_left(samples, (when,))
    if i == 0 or i == len(samples):
        return None
    (t0, v0), (t1, v1) = samples[i - 1], samples[i]
    if t1 - t0 > within:
        # Logged only when it changes, and then at once: the same until the next one
        return v0
    return v0 + (v1 - v0) * (when - t0) / max(t1 - t0, 1)


def fit(xs: list[float], ys: list[float]) -> tuple[float, float, float]:
    """The straight line through the points: slope, offset, how far off (RMS)."""
    n = len(xs)
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    if sxx == 0:
        return 0.0, my, float("inf")
    slope = sum((x - mx) * (y - my) for x, y in zip(xs, ys, strict=True)) / sxx
    offset = my - slope * mx
    return slope, offset, rms(xs, ys, slope, offset)


def rms(xs: list[float], ys: list[float], slope: float, offset: float) -> float:
    errors = sorted((slope * x + offset - y) ** 2 for x, y in zip(xs, ys, strict=True))
    # The co-processor garbles about one frame in a hundred: leave out the worst few
    kept = errors[: max(1, len(errors) * 95 // 100)]
    return (sum(kept) / len(kept)) ** 0.5


def field_of(data: bytes, byte: int, length: int, mask: int) -> int:
    return int.from_bytes(data[byte : byte + length], "big") & mask


@dataclass
class Signal:
    id: int
    byte: int
    length: int
    mask: int
    multiply: float
    offset: float
    max_step: float
    error: float


def find_speed(cap: Capture) -> Signal | None:
    speeds = [v for _, v in cap.gps]
    if len(speeds) < 60 or max(speeds) - min(speeds) < 40:
        return None
    best: Signal | None = None
    for ident, frames in cap.frames.items():
        if len(frames) < 40:
            continue
        size = min(len(d) for _, d in frames)
        for length in (2, 1):
            for byte in range(size - length + 1):
                full = (1 << 8 * length) - 1
                for mask in (full, full >> 1, full >> 2, full >> 3, full >> 4):
                    raw = [
                        (t, float(field_of(d, byte, length, mask))) for t, d in frames
                    ]
                    if len({v for _, v in raw}) < 10:
                        continue
                    found = _speed(cap.gps, raw, ident, byte, length, mask)
                    if found and (best is None or found.error < best.error * 0.98):
                        best = found
    return best


def _speed(gps, raw, ident, byte, length, mask) -> Signal | None:
    best: Signal | None = None
    for late in (0, 1000, 2000):  # the GPS is a second or so behind
        pairs = [
            (x, y) for t, y in gps if (x := at_time(raw, t - late, 6000)) is not None
        ]
        if len(pairs) < 60:
            continue
        xs, ys = [p[0] for p in pairs], [p[1] for p in pairs]
        slope, offset, error = fit(xs, ys)
        if slope <= 0 or error > 3:
            continue
        near = min(SPEED_SCALES, key=lambda s: abs(s / slope - 1))
        if abs(near / slope - 1) > 0.03:
            continue
        # What standing still reads: 0, or a round number (0x8000, 0xC000)
        zero = round(-offset / slope / 256) * 256 if length == 2 else 0
        snapped = rms(xs, ys, near, -zero * near)
        if snapped > 3 or (best and snapped >= best.error):
            continue
        best = Signal(ident, byte, length, mask, near, -zero * near, 10, snapped)
    return best


def distance_km(cap: Capture, begin: int, end: int) -> float:
    """What the GPS speed adds up to between two times."""
    total = 0.0
    for (t0, v0), (t1, v1) in zip(cap.gps, cap.gps[1:], strict=False):
        if t0 >= begin and t1 <= end:
            total += (v0 + v1) / 2 * (t1 - t0) / 3.6e6
    return total


def find_odometer(cap: Capture, dash_km: float | None) -> tuple[Signal | None, str]:
    """Only against a known reading: the car's own answer, or the dashboard's."""
    if (answer := cap.answers.get(0xA6)) and len(answer[1]) >= 4:
        when, known = answer[0], int.from_bytes(answer[1][:4], "big") / 10
        source = "the car's own answer"
    elif dash_km:
        when, known = 1 << 40, dash_km
        source = "the dashboard"
    else:
        return None, ""
    best: Signal | None = None
    for ident, frames in cap.frames.items():
        size = min(len(d) for _, d in frames)
        for length in (4, 3, 2):
            for byte in range(size - length + 1):
                for bits in range(8 * length, 13, -1):
                    mask = (1 << bits) - 1
                    raw = [(t, field_of(d, byte, length, mask)) for t, d in frames]
                    for scale in ODOMETER_SCALES:
                        found = _odometer(cap, raw, when, known, scale)
                        if found is None:
                            continue
                        signal = Signal(ident, byte, length, mask, scale, 0, 1, found)
                        if best is None or (signal.multiply, -signal.length) < (
                            best.multiply,
                            -best.length,
                        ):
                            best = signal
    return best, source


def _odometer(cap, raw, when, known, scale) -> float | None:
    value = next((v for t, v in reversed(raw) if t <= when), raw[0][1]) * scale
    if abs(value - known) > 1.7 + scale:
        return None
    good = [(t, v) for t, v in raw if abs(v * scale - known) < 500]
    if len(good) < 0.95 * len(raw) or len(good) < 4:
        return None
    drops = sum(b < a for (_, a), (_, b) in zip(good, good[1:], strict=False))
    driven = distance_km(cap, good[0][0], good[-1][0])
    counted = (good[-1][1] - good[0][1]) * scale
    if drops > len(good) * 0.03 or driven < 3:
        return None
    if abs(counted - driven) > 0.1 * driven + 1.5 * scale:
        return None
    return abs(value - known)


def find_battery(
    cap: Capture, first: float | None, last: float | None
) -> Signal | None:
    """Against what the dashboard showed at both ends, at least 5 % apart."""
    if first is None or last is None or abs(first - last) < 5:
        return None
    best: Signal | None = None
    for ident, frames in cap.frames.items():
        if len(frames) < 10:
            continue
        size = min(len(d) for _, d in frames)
        for length in (2, 1):
            for byte in range(size - length + 1):
                for bits in range(8 * length, 6, -1):
                    mask = (1 << bits) - 1
                    raw = [field_of(d, byte, length, mask) for _, d in frames]
                    for scale in BATTERY_SCALES:
                        found = _battery(raw, scale, first, last)
                        if found is None:
                            continue
                        signal = Signal(ident, byte, length, mask, scale, 0, 1, found)
                        if best is None or (signal.multiply, signal.error) < (
                            best.multiply,
                            best.error,
                        ):
                            best = signal
    return best


def _battery(raw: list[int], scale: float, first: float, last: float) -> float | None:
    values = [v * scale for v in raw if v]
    if len(values) < 0.9 * len(raw) or len(set(values)) < 4:
        return None
    if sum(not 0 < v <= 100.5 for v in values) > 0.02 * len(values):
        return None
    steps = [abs(b - a) for a, b in zip(values, values[1:], strict=False)]
    if sum(s > max(1.0, scale) for s in steps) > 0.05 * len(steps):
        return None
    begin, end = values[0], values[-1]
    if abs(end - last) > 1.5 or abs(begin - first) > 4:
        return None
    return abs(end - last)


def find_car_on(cap: Capture, speed: Signal | None) -> int | None:
    """An ID heard steadily all through the drive, and not at all once it's off."""
    if not cap.heard_off or len(cap.summaries) < 4:
        return None
    moving = [
        counts
        for when, counts in cap.summaries[:-1]
        if any(v > 10 for t, v in cap.gps if when - 30000 <= t <= when)
    ]
    if len(moving) < 3:
        return None
    last = cap.summaries[-1][1]
    steady = [
        ident
        for ident in cap.summaries[0][1]
        if all(counts.get(ident, 0) >= 15 for counts in moving)
        and last.get(ident, 0) == 0
    ]
    if speed and speed.id in steady:
        return speed.id
    return max(steady, key=lambda i: min(c[i] for c in moving), default=None)


def find_vin(cap: Capture) -> int | None:
    """The one way the firmware reads it: the part, then 7, 7 and 3 characters."""
    want = {(1, 7, 1, 1), (8, 14, 1, 2), (15, 17, 1, 3)}
    return next((i for i, parts in cap.vin_parts.items() if want <= parts), None)


# --- the issue


def clean(text: str) -> str:
    """A car's name from an issue: letters, digits, spaces and hyphens."""
    return re.sub(r"[^A-Za-z0-9 -]+", "", text).strip()[:40].strip()


def issue_fields(body: str) -> dict[str, str]:
    """An issue form's answers by their heading."""
    parts = re.split(r"^### +(.+?) *$", body.replace("\r", ""), flags=re.MULTILINE)
    return {
        k.strip().lower(): "" if v.strip() == "_No response_" else v.strip()
        for k, v in zip(parts[1::2], parts[2::2], strict=True)
    }


def number(text: str | None) -> float | None:
    if m := re.search(r"\d[\d,]*(?:\.\d+)?", text or ""):
        return float(m[0].replace(",", ""))
    return None


def without_capture(body: str) -> str:
    """The issue without its link to the log."""
    return re.sub(
        rf"!?\[[^\]]*\]\({ATTACHMENT.pattern}\)|{ATTACHMENT.pattern}",
        "(log removed: done with)",
        body,
    )


ATTACHMENT = re.compile(
    r"https://github\.com/user-attachments/files/\d+/[A-Za-z0-9._-]{1,100}"
)


def attachment(body: str) -> str | None:
    found = ATTACHMENT.findall(issue_fields(body).get("capture", ""))
    return found[-1] if found else None


# --- writing


def _number(value: float) -> str:
    return f"{value:.10g}"


def _signal(name: str, note: str, s: Signal) -> list[str]:
    lines = [f"    {name + ':':<22}# {note}", f"      id: 0x{s.id:X}"]
    lines.append(f"      byte: {s.byte}")
    if s.length > 1:
        lines.append(f"      length: {s.length}")
    if s.mask != (1 << 8 * s.length) - 1:
        lines.append(f"      mask: 0x{s.mask:X}")
    if s.multiply != 1:
        lines.append(f"      multiply: {_number(s.multiply)}")
    if s.offset:
        lines.append(f"      offset: {_number(s.offset)}")
    lines.append(f"      max_step: {_number(s.max_step)}")
    return lines


def analyse(text: str, body: str = "") -> dict:
    cap = parse(text)
    form = issue_fields(body)
    make, model = clean(form.get("make", "")), clean(form.get("model", ""))
    year = re.search(r"\b(?:19|20)\d\d\b", form.get("model year", ""))
    name = " ".join(x for x in (year[0] if year else "", make, model) if x)
    slug = "-".join(
        x for x in (clean(make), clean(model), year[0] if year else "") if x
    )
    slug = re.sub(r"[^a-z0-9]+", "-", slug.lower()).strip("-")
    miles = "mile" in form.get("odometer unit", "").lower()
    dash_km = number(form.get("odometer after the drive"))
    if dash_km and miles:
        dash_km *= MPH

    speed = find_speed(cap)
    odometer, against = find_odometer(cap, dash_km)
    battery = find_battery(
        cap,
        number(form.get("battery before the drive")),
        number(form.get("battery after the drive")),
    )
    car_on = find_car_on(cap, speed)
    vin = find_vin(cap)

    lines: list[str] = []
    missing: list[str] = []
    title = name or "This car"
    answered = [what for pid, what in VALUES.items() if cap.supports(pid)]
    if cap.modules:
        lines.append(
            f"- **It answers standard requests** ({cap.modules} modules), so "
            "`packages/obd-read.yaml` works on it as it is. It gives: "
            f"{', '.join(answered) or 'none of the values that file reads'}."
        )
    else:
        missing.append(
            "The asking didn't finish, or nothing answered: it needs the car standing "
            "still with the ignition on for about 3 minutes, away from home."
        )
    if speed:
        lines.append(
            f"- **Speed:** `{speed.id:X}`, within {speed.error:.1f} km/h of the GPS."
        )
    if odometer:
        lines.append(
            f"- **Odometer:** `{odometer.id:X}`, {odometer.error:.1f} km from "
            f"{against}."
        )
    if battery:
        lines.append(
            f"- **Battery:** `{battery.id:X}`, {battery.error:.1f} % from the "
            "dashboard. Less sure than the others: it's checked at two points only."
        )
    if vin:
        lines.append(f"- **VIN:** `{vin:X}`.")
    if car_on:
        lines.append(
            f"- **On or off:** `{car_on:X}` is heard only while the car is on."
        )

    out: str | None = None
    if not cap.frames and cap.modules:
        lines.append(
            "- **It broadcasts nothing on its OBD port,** as many cars, so it needs no "
            "file of its own: asking is all there is."
        )
    elif not cap.frames:
        missing.append("No broadcasts are in the log.")
    elif not car_on:
        missing.append(
            "Nothing showed when the car is off, which its file needs: switch the car "
            "off with the dongle still in, and leave it there for 5 minutes."
        )
    elif not (speed or odometer or battery):
        missing.append(
            "None of its broadcasts followed the GPS speed or the readings given: a "
            "drive of 10 minutes or more, some of it above 60 km/h (40 mph), helps."
        )
    elif slug and cap.bus:
        out = car_file(name, cap, car_on, vin, speed, odometer, battery)

    report = [MARKER, f"### {title}: what the capture shows", ""]
    report += lines or ["Nothing yet."]
    if missing:
        report += ["", "**Still open:**" if out else "**What's missing:**", ""]
        report += [f"- {m}" for m in missing]
    return {
        "name": name,
        "slug": slug,
        "file": out,
        "works_without": bool(cap.modules and not cap.frames),
        "report": "\n".join(report) + "\n" + _next_steps(out, bool(missing)),
    }


def _next_steps(file: str | None, missing: bool) -> str:
    if file:
        return (
            "\nYou don't have to wait for a release. Add `packages/obd-read.yaml` to "
            "your configuration if it isn't there, paste this at its end, install, and "
            "say here how it goes:\n\n"
            f"```yaml\n{file}```\n"
        )
    if missing:
        return (
            "\nAdd a new capture by editing the issue (docs/adding-a-car.md has the "
            "steps; a higher `capture_run` runs it again), and this is worked out "
            "again. `packages/obd-read.yaml` can be used meanwhile: without a car's "
            "file it asks for everything.\n"
        )
    return "\nSo there's nothing to add: `packages/obd-read.yaml` is all it needs.\n"


def car_file(name, cap, car_on, vin, speed, odometer, battery) -> str:
    out = [
        f"# What a {name} broadcasts on its OBD port, for packages/obd-read.yaml,",
        "# which then listens for these values and asks only for the rest. Written by",
        "# scripts/car_file.py from one drive (docs/adding-a-car.md); other cars of",
        "# the same model may differ.",
        "",
        "uart:",
        "  - id: !extend coproc",
        "    rx_buffer_size: 8192        # a busy bus is 8 kB a second",
        "",
        "freematics_link:",
        "  listen:",
        f"    bus: {cap.bus}",
        f"    car_on_id: 0x{car_on:X}",
    ]
    if vin:
        out.append(f"    vin_id: 0x{vin:X}")
    if speed:
        out += _signal(
            "speed", f"km/h, within {speed.error:.1f} km/h of the GPS", speed
        )
    if odometer:
        out += _signal("odometer", "km", odometer)
    if battery:
        out += _signal("hybrid_ev_battery", "%, checked at two points only", battery)
    return "\n".join(out) + "\n"


def add_changelog(text: str, name: str, slug: str) -> str:
    """One line under [Unreleased] -> Added, once."""
    line = f"- A file for the {name}, for `obd-read.yaml`: `packages/cars/{slug}.yaml`."
    if line in text:
        return text
    head, rest = text.split("## [Unreleased]\n", 1)
    section, *after = re.split(r"^(?=## \[)", rest, maxsplit=1, flags=re.MULTILINE)
    if "### Added\n\n" in section:
        section = section.replace("### Added\n\n", f"### Added\n\n{line}\n", 1)
    else:
        section = f"\n### Added\n\n{line}\n{section}"
    return head + "## [Unreleased]\n" + section + "".join(after)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("log", type=Path, nargs="?")
    parser.add_argument("--issue", type=Path)
    parser.add_argument("--out", type=Path, default=Path("."))
    parser.add_argument(
        "--attachment", action="store_true", help="print the issue's capture URL"
    )
    parser.add_argument(
        "--without-attachment",
        action="store_true",
        help="print the issue without its capture",
    )
    parser.add_argument(
        "--apply", type=Path, help="a result directory: add its file to this checkout"
    )
    args = parser.parse_args(argv)
    body = args.issue.read_text(encoding="utf-8") if args.issue else ""
    if args.attachment:
        url = attachment(body)
        print(url or "")
        return 0 if url else 1
    if args.without_attachment:
        print(without_capture(body), end="")
        return 0
    if args.apply:
        result = json.loads((args.apply / "result.json").read_text(encoding="utf-8"))
        if not re.fullmatch(r"[a-z0-9-]{3,100}", result["slug"]):
            raise ValueError("not a file name")
        path = ROOT / "packages" / "cars" / f"{result['slug']}.yaml"
        path.write_text(result["file"], encoding="utf-8")
        changelog = ROOT / "CHANGELOG.md"
        changelog.write_text(
            add_changelog(
                changelog.read_text(encoding="utf-8"), result["name"], result["slug"]
            ),
            encoding="utf-8",
        )
        return 0
    if args.log is None:
        parser.error("no log given")
    result = analyse(args.log.read_text(encoding="utf-8", errors="replace"), body)
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "result.json").write_text(json.dumps(result), encoding="utf-8")
    (args.out / "report.md").write_text(result["report"], encoding="utf-8")
    if result["file"]:
        name = f"{result['slug']}.yaml"
        (args.out / name).write_text(result["file"], encoding="utf-8")
    print(result["report"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
