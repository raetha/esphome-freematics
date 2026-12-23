#!/usr/bin/env python3
"""Write the example configs' substitutions, one section per package.

Each example lists, under its substitutions, every substitution the packages it
can load define, grouped by package, with the package's default and comment,
so users see what they can change without reading the packages. A setting a
package requires has no default: the package writes it as a comment with an
example value. In the example it's set (uncommented) when the example loads the
package, and left commented, with the package to uncomment named in the
section's heading, when the package is one of its optional ones. The block sits
between two marker lines; this script rewrites it from the packages. A setting
the example gives its own value (an optional one uncommented in its section) is
kept as the example has it, in its section, so a user starting from any example
finds every package's settings together. Lines the example sets above the block
are its own too, and are left out of the block.

    scripts/example_settings.py            rewrite the examples
    scripts/example_settings.py --check    fail if an example is out of date
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BEGIN = (
    "  # Settings by package. Uncommented lines must be set;"
    " uncomment any other to change its default."
)
END = "  # End of the settings."

# Set by one package for another, never by users: left out of the examples.
INTERNAL = {"api_entities_internal"}

# A heading for each package's group of settings.
TITLES = {
    "freematics-oneplus-b.yaml": "The device and the board: pins, beeps, logs, trips",
    "network-wifi.yaml": "Wi-Fi (network-wifi.yaml)",
    "network-cellular.yaml": "Cellular (network-cellular.yaml)",
    "uplink-tracking-server.yaml": (
        "A tracking server such as Traccar (uplink-tracking-server.yaml)"
    ),
    "uplink-home-assistant.yaml": "Home Assistant over the native API",
    "uplink-ha-webhook.yaml": (
        "Home Assistant's Compact GPS Tracker integration (uplink-ha-webhook.yaml)"
    ),
    "sd-tracking-server.yaml": (
        "SD card: the tracking server's records (sd-tracking-server.yaml)"
    ),
    "sd-ha-webhook.yaml": ("SD card: Home Assistant's records (sd-ha-webhook.yaml)"),
    "sd-logs.yaml": "SD card: log (sd-logs.yaml)",
    "sd-logs-upload.yaml": "SD card: log upload (sd-logs-upload.yaml)",
    "wireguard.yaml": "WireGuard tunnel home (wireguard.yaml)",
    "obd-read.yaml": (
        "The car's own values over OBD-II, not on a Volvo plug-in hybrid from 2022"
        " (obd-read.yaml)"
    ),
    "crash-detection.yaml": "Crash and rollover detection (crash-detection.yaml)",
    "standby.yaml": "Sleep while parked (standby.yaml)",
}


def package_settings(path: Path) -> list[str]:
    """The lines of a package's substitutions block, as written there."""
    lines, inside = [], False
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("substitutions:"):
            inside = True
            continue
        if inside and line and not line.startswith(" "):
            break
        if inside and line.strip() and _key(line.strip()) not in INTERNAL:
            lines.append(line)
    return lines


def packages_of(example: str) -> list[tuple[str, bool]]:
    """The package files an example lists, its commented-out optional ones
    included, each with whether it's loaded."""
    pattern = r"^\s*(#?)\s*- packages/([\w.-]+\.yaml)\s*$"
    found = re.findall(pattern, example, re.MULTILINE)
    return [(name, not hashed) for hashed, name in found]


def _key(commented: str) -> str:
    """The setting a commented-out line names: "# key: value" -> "key"."""
    return commented.lstrip("# ").split(":", 1)[0]


def _own(example: str) -> str:
    """The example's substitutions above the block: what it sets itself."""
    lines = example.splitlines()
    own = []
    for line in lines[lines.index("substitutions:") + 1 :]:
        if line == BEGIN or (line and not line.startswith(" ")):
            break
        own.append(line)
    return "\n".join(own)


def _chosen(example: str) -> dict[str, str]:
    """Settings the example has uncommented in its block, by name."""
    lines = example.splitlines()
    if BEGIN not in lines:
        return {}
    inside = lines[lines.index(BEGIN) + 1 : lines.index(END)]
    return {
        _key(line): line
        for line in inside
        if line.startswith("  ") and not line.lstrip().startswith("#")
    }


def block(example: str) -> list[str]:
    own = _own(example)
    chosen = _chosen(example)
    out = [BEGIN]
    for name, loaded in packages_of(example):
        settings = package_settings(ROOT / "packages" / name)
        if not settings:
            continue
        out.append("")
        title = TITLES.get(name, name)
        if not loaded:
            title += ": to use it, uncomment it under packages: below"
        out.append(f"  # {title}")
        for line in settings:
            text = line.strip()
            if re.search(rf"^  {re.escape(_key(text))}:", own, re.MULTILINE):
                continue  # the example sets it itself
            if not text.startswith("#"):
                # Optional: the example's own value if it gives one
                out.append(chosen.get(_key(text), f"  # {text}"))
            elif loaded:
                # Required by a package the example loads: set.
                out.append(f"  {text[1:].lstrip()}")
            else:
                out.append(f"  {text}")
    out.append(END)
    return out


def updated(text: str) -> str:
    lines = text.splitlines()
    if BEGIN in lines:
        start, end = lines.index(BEGIN), lines.index(END)
        del lines[start : end + 1]
    else:
        # After the example's own substitutions, before the next top-level key.
        start = lines.index("substitutions:") + 1
        while start < len(lines) and (lines[start].startswith(" ") or not lines[start]):
            start += 1
        while not lines[start - 1].strip():
            start -= 1
    lines[start:start] = block(text)
    return "\n".join(lines) + "\n"


def main() -> int:
    check = "--check" in sys.argv[1:]
    stale = []
    for path in sorted((ROOT / "examples").glob("*.yaml")):
        text = path.read_text(encoding="utf-8")
        if BEGIN not in text.splitlines():
            continue  # the bench tools and secrets have no settings list
        new = updated(text)
        if new != text:
            stale.append(path.name)
            if not check:
                path.write_text(new, encoding="utf-8")
    if check and stale:
        print(f"Out of date: {', '.join(stale)}; run scripts/example_settings.py")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
