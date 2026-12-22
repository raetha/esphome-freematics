#!/usr/bin/env python3
"""Build ESPHome components with this project's pending changes applied.

ESPHome reviews each change on a branch of the owner's fork, and its maintainers
push their adjustments to that same branch. This takes the newest ESPHome release's
own copy of each component in esphome-pending.json and applies every listed branch's
change to it, so the result builds with the released ESPHome:

    python3 scripts/esphome_pending.py build/pending

writes build/pending/components/<name>/ and build/pending/README.md. Needs git and the
network. A change that no longer applies stops it, naming the branch. With --release
before the folder it prints the ESPHome release that a finished one was made from.

packages/esphome-pending.yaml uses the result, from the esphome-pending branch that
.github/workflows/esphome-pending.yml publishes.
"""

from __future__ import annotations

import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
UPSTREAM = "https://github.com/esphome/esphome"
FORK = "https://github.com/raetha/esphome"
_RELEASE = re.compile(r"refs/tags/(\d+)\.(\d+)\.(\d+)$")


def load_changes(path: Path = ROOT / "esphome-pending.json") -> list[dict]:
    """The pending changes, in the order they are applied."""
    changes = json.loads(path.read_text())["changes"]
    for change in changes:
        if missing := {"request", "branch", "component", "pr"} - change.keys():
            raise SystemExit(f"esphome-pending.json: {change} lacks {sorted(missing)}")
    return changes


def newest_release(refs: str) -> str:
    """The newest release tag in `git ls-remote --tags` output, betas left out."""
    found = [
        tuple(map(int, m.groups()))
        for m in map(_RELEASE.search, refs.splitlines())
        if m
    ]
    if not found:
        raise SystemExit("No ESPHome release found")
    year, month, patch = max(found)
    return f"{year}.{month}.{patch}"


def readme(release: str, applied: list[tuple[dict, str]]) -> str:
    """What the branch holds, for whoever opens it on GitHub."""
    lines = [
        "# ESPHome components with pending changes",
        "",
        f"Made by `scripts/esphome_pending.py` from ESPHome {release} for "
        "`packages/esphome-pending.yaml`; replaced whole each time, so don't edit it. "
        f"The files are ESPHome's, under [its licence]({UPSTREAM}/blob/dev/LICENSE).",
        "",
        "| Request | Component | Change | Commit |",
        "| --- | --- | --- | --- |",
    ]
    for change, commit in applied:
        where = (
            f"esphome/esphome#{change['pr']}" if change["pr"] else "not submitted yet"
        )
        link = f"[`{commit[:9]}`]({FORK}/commit/{commit})"
        cells = (
            change["request"],
            f"`{change['component']}`",
            f"`{change['branch']}` ({where})",
            link,
        )
        lines.append(f"| {' | '.join(cells)} |")
    return "\n".join(lines) + "\n"


def _git(repo: Path, *args: str, stdin: bytes | None = None) -> bytes:
    done = subprocess.run(
        ["git", "-C", str(repo), *args], input=stdin, capture_output=True, check=False
    )
    if done.returncode:
        raise SystemExit(f"git {' '.join(args)} failed:\n{done.stderr.decode()}")
    return done.stdout


def build(out: Path, work: Path, changes: list[dict]) -> str:
    """Write the patched components to out; returns the release they are based on."""
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    _git(work, "init", "-q")
    release = newest_release(_git(work, "ls-remote", "--tags", UPSTREAM).decode())
    # Commits and trees only; git fetches the few files it needs
    _git(work, "remote", "add", "origin", UPSTREAM)
    _git(work, "remote", "add", "fork", FORK)
    _git(
        work,
        "fetch",
        "-q",
        "--filter=blob:none",
        "origin",
        "dev",
        f"refs/tags/{release}:refs/tags/{release}",
    )
    _git(
        work,
        "fetch",
        "-q",
        "--filter=blob:none",
        "fork",
        *(f"{c['branch']}:refs/remotes/fork/{c['branch']}" for c in changes),
    )
    _git(work, "checkout", "-q", release)

    applied = []
    for change in changes:
        branch = f"fork/{change['branch']}"
        folder = f"esphome/components/{change['component']}"
        base = _git(work, "merge-base", "origin/dev", branch).decode().strip()
        patch = _git(work, "diff", "--binary", base, branch, "--", folder)
        if patch:  # empty once ESPHome has merged it and the branch was updated
            try:
                _git(work, "apply", "--3way", "--index", stdin=patch)
            except SystemExit as err:
                raise SystemExit(
                    f"{change['branch']} doesn't apply to ESPHome {release}: {err}"
                ) from err
        applied.append((change, _git(work, "rev-parse", branch).decode().strip()))

    shutil.rmtree(out, ignore_errors=True)
    for component in sorted({c["component"] for c in changes}):
        shutil.copytree(
            work / "esphome/components" / component, out / "components" / component
        )
    (out / "README.md").write_text(readme(release, applied))
    return release


def release_of(out: Path) -> str:
    """The ESPHome release a finished folder was made from."""
    found = re.search(
        r"from ESPHome (\d+\.\d+\.\d+) for", (out / "README.md").read_text()
    )
    if not found:
        raise SystemExit(f"{out}/README.md doesn't name its ESPHome release")
    return found.group(1)


def main(argv: list[str]) -> int:
    if len(argv) == 3 and argv[1] == "--release":
        print(release_of(Path(argv[2])))
        return 0
    if len(argv) != 2:
        print(__doc__)
        return 2
    out = Path(argv[1]).resolve()
    release = build(out, out.with_name(out.name + "-work"), load_changes())
    print(f"{out}: ESPHome {release} with the pending changes")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
