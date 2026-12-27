#!/usr/bin/env python3
"""Turn an example device config into one that uses this checkout instead of GitHub.

The examples fetch the packages and components from GitHub (`url:` packages and a
`github://` external component), so users can paste them into ESPHome Device
Builder. CI and local testing need the files in this checkout instead:

    python3 scripts/localize.py examples/tracking-server.yaml build/local

writes build/local/tracking-server.yaml with the remote package files as `!include`s
of packages/ and the external components from components/. Copy the secrets file
next to it (CI copies examples/secrets.example.yaml).

With --optional it also writes build/local/car-optional.yaml, with the
package files the example lists commented out ("# - packages/sd-logs.yaml")
included as well, so CI builds the optional packages too, and the settings an
optional package needs from the device config (REQUIRED below) filled in when
the example doesn't set them.

With --networks (on an example that loads both network packages) it also
writes <example>-wifi-only.yaml and <example>-cellular-only.yaml: the example as it is
(without its optional packages, which the optional build covers), with
packages/network-cellular.yaml left out, and with packages/network-wifi.yaml
and the device config's wifi: block left out, so CI builds each network alone.

With --listen it also writes <example>-listen.yaml: with its optional packages, but
a car's file (packages/cars/) after packages/obd-read.yaml.

With --pending=<dir> it writes only <example>-pending.yaml: the example with its
optional packages and packages/esphome-pending.yaml, whose ESPHome components come
from <dir>/components (scripts/esphome_pending.py), not from the published branch.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO_URL = "https://github.com/raetha/esphome-freematics"
_TOP = re.compile(r"^([A-Za-z_][\w-]*):")


def _blocks(text: str) -> list[tuple[str | None, list[str]]]:
    """Split a YAML file into its top-level blocks: (key, lines)."""
    blocks: list[tuple[str | None, list[str]]] = [(None, [])]
    for line in text.splitlines():
        top = _TOP.match(line)
        if top:
            blocks.append((top.group(1), [line]))
        else:
            blocks[-1][1].append(line)
    return blocks


# What an optional package needs from the device config, for the optional build.
REQUIRED = {
    "packages/uplink-ha-webhook.yaml": {"ha_webhook_url": "!secret car1_webhook_url"},
    "packages/uplink-ha-firmware.yaml": {
        "ha_firmware_key": "!secret car1_firmware_key"
    },
    "packages/wireguard.yaml": {
        "wireguard_address": "!secret car1_wg_address",
        "wireguard_private_key": "!secret car1_wg_private_key",
        "wireguard_peer_endpoint": "!secret wg_endpoint",
        "wireguard_peer_public_key": "!secret wg_peer_public_key",
        "wireguard_allowed_ip": "!secret wg_allowed_ip",
    },
}

_OPTIONAL = re.compile(r"^\s+#\s*-\s+(packages/\S+\.yaml)\s*$")


def _package_files(lines: list[str], optional: bool = False) -> list[str]:
    body = "\n".join(lines)
    if REPO_URL not in body:
        raise ValueError("packages: doesn't fetch from this repository")
    inline = re.search(r"files:\s*\[([^\]]*)\]", body)
    if inline:
        return [f.strip() for f in inline.group(1).split(",") if f.strip()]
    files, in_files = [], False
    for line in lines:
        if re.match(r"^\s+files:\s*$", line):
            in_files = True
        elif in_files:
            item = re.match(r"^\s+-\s+(\S+)", line) or (
                _OPTIONAL.match(line) if optional else None
            )
            if item:
                files.append(item.group(1))
            elif line.strip() and not line.strip().startswith("#"):
                in_files = False
    if not files:
        raise ValueError("packages: lists no files")
    return files


def has_optional(text: str) -> bool:
    return any(_OPTIONAL.match(line) for line in text.splitlines())


def localize(text: str, root: Path = ROOT, optional: bool = False) -> str:
    out: list[str] = []
    needed: dict[str, str] = {}
    if optional:
        for key, lines in _blocks(text):
            if key == "packages":
                for f in _package_files(lines, optional=True):
                    needed.update(REQUIRED.get(f, {}))
    for key, lines in _blocks(text):
        if key == "substitutions" and needed:
            out.extend(lines[:1])
            for name, value in needed.items():
                if not re.search(rf"^\s+{name}:", "\n".join(lines), re.MULTILINE):
                    out.append(f"  {name}: {value}")
            out.extend(lines[1:])
            continue
        if key == "packages":
            out.append("packages:")
            for f in _package_files(lines, optional):
                out.append(f"  {Path(f).stem}: !include {root / f}")
        elif key == "external_components":
            body = "\n".join(lines)
            if "github://raetha/esphome-freematics" not in body:
                out.extend(lines)
                continue
            comps = re.search(r"components:\s*(\[[^\]]*\])", body)
            if not comps:
                raise ValueError("external_components: lists no components")
            out += [
                "external_components:",
                "  - source:",
                "      type: local",
                f"      path: {root / 'components'}",
                f"    components: {comps.group(1)}",
            ]
        else:
            out.extend(lines)
    return "\n".join(out) + "\n"


NETWORK_WIFI = "packages/network-wifi.yaml"
NETWORK_CELLULAR = "packages/network-cellular.yaml"


def without(text: str, package: str) -> str:
    """The config without one package file (and, for Wi-Fi, its wifi: block)."""
    out: list[str] = []
    for key, lines in _blocks(text):
        if key == "wifi" and package == NETWORK_WIFI:
            continue
        item = re.compile(rf"^\s+-\s+{re.escape(package)}\s*$")
        out.extend(line for line in lines if not item.match(line))
    return "\n".join(out) + "\n"


PENDING = "packages/esphome-pending.yaml"
_PENDING_SOURCE = re.compile(r"^      type: git\n(?:      \S.*\n)+", re.MULTILINE)


def with_pending(text: str, components: Path, outdir: Path, root: Path = ROOT) -> str:
    """The config with its optional packages and ESPHome's pending changes."""
    package = (root / PENDING).read_text(encoding="utf-8")
    local, found = _PENDING_SOURCE.subn(
        f"      type: local\n      path: {components}\n", package
    )
    if found != 1:
        raise ValueError(f"{PENDING}: its external_components source has changed")
    copy = outdir / "esphome-pending-local.yaml"
    copy.write_text(local, encoding="utf-8")
    # Last, as the owner lists it: a later package's settings win
    package_line = re.compile(r"(^packages:\n(?:  \S.*\n)+)", re.MULTILINE)
    return package_line.sub(
        lambda m: f"{m.group(1)}  esphome-pending: !include {copy.name}\n",
        localize(text, root, optional=True),
        count=1,
    )


LISTEN_CAR = "volvo-xc60-recharge-2023"


def with_listening(text: str, root: Path = ROOT, car: str = LISTEN_CAR) -> str:
    """The config with its optional packages, listening to the car too."""
    line = re.compile(r"^(\s+)\S+: !include (\S+)/obd-read\.yaml$", re.MULTILINE)
    out, found = line.subn(
        r"\g<0>\n"
        rf"\1car: !include \2/cars/{car}.yaml",
        localize(text, root, optional=True),
    )
    if found != 1:
        raise ValueError("obd-read.yaml isn't among the optional packages")
    return out


def main(argv: list[str]) -> int:
    pending = next((a[10:] for a in argv if a.startswith("--pending=")), None)
    argv = [a for a in argv if not a.startswith("--pending=")]
    optional = "--optional" in argv
    networks = "--networks" in argv
    listen = "--listen" in argv
    argv = [a for a in argv if a not in ("--optional", "--networks", "--listen")]
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    src, outdir = Path(argv[0]), Path(argv[1])
    outdir.mkdir(parents=True, exist_ok=True)
    text = src.read_text(encoding="utf-8")
    if pending is not None:
        out = outdir / f"{src.stem}-pending.yaml"
        components = Path(pending).resolve() / "components"
        out.write_text(with_pending(text, components, outdir), encoding="utf-8")
        print(out)
        return 0
    (outdir / src.name).write_text(localize(text), encoding="utf-8")
    print(outdir / src.name)
    if optional and has_optional(text):
        out = outdir / f"{src.stem}-optional.yaml"
        out.write_text(localize(text, optional=True), encoding="utf-8")
        print(out)
    if listen:
        out = outdir / f"{src.stem}-listen.yaml"
        out.write_text(with_listening(text), encoding="utf-8")
        print(out)
        # Every other car's file too, to be validated
        for path in sorted((ROOT / "packages" / "cars").glob("*.yaml")):
            if path.stem != LISTEN_CAR:
                out = outdir / f"{src.stem}-listen-{path.stem}.yaml"
                out.write_text(with_listening(text, car=path.stem), encoding="utf-8")
                print(out)
    if networks:
        if NETWORK_WIFI not in text or NETWORK_CELLULAR not in text:
            print(f"{src}: doesn't load both network packages", file=sys.stderr)
            return 1
        variants = (("wifi-only", NETWORK_CELLULAR), ("cellular-only", NETWORK_WIFI))
        for name, package in variants:
            out = outdir / f"{src.stem}-{name}.yaml"
            alone = localize(without(text, package))
            out.write_text(alone, encoding="utf-8")
            print(out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
