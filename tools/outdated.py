#!/usr/bin/env python3
"""List every toolchain and library pin beside the newest stable release of each.

Dependabot reads GitHub Actions and npm here, never PlatformIO, so the ESP32
platform, the libraries and PlatformIO itself went unnoticed while they fell
behind (#696). This is the check that notices: run it before a release
(`make outdated`).

It only reports. Every row is printed, a lookup that fails says why in its own
row and is counted apart from the pins that are behind, and the exit status is
0 whatever it found, an answer of an unexpected shape included: a pin may be
held back on purpose, and the reason is written beside that pin, not here.

Each row shows the newest stable release and the newest stable release on the
pin's own line, the releases that share its first number. A pin held below a
new major (the platform below 61.x) is behind only when its own line has moved:
a 55.03.x after 55.03.313 shows there even once a 61.x came out later.

What it reads, and where the newest release comes from:

  platform  `platform = <url>` in platformio.ini, a pioarduino release ->
            GitHub releases of pioarduino/platform-espressif32, prereleases left out
  library   `owner/name @ version` in any lib_deps -> the PlatformIO registry
  core      `pip install platformio==X` in .github/actions/setup/action.yml -> PyPI
            `platformio`; PINNED_PIO_VERSION in tools/pio_lock.py, the penv's
            Core -> PyPI `pioarduino`. They are two distributions with their own
            release numbers, so each is compared with its own.

GITHUB_TOKEN, when set, is sent to the GitHub API only.
"""

from __future__ import annotations

import json
import os
import re
import sys
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

import pio_lock  # noqa: E402

PLATFORMIO_INI = ROOT / "platformio.ini"
SETUP_ACTION = ROOT / ".github" / "actions" / "setup" / "action.yml"
TIMEOUT_SECONDS = 20

PLATFORM_RE = re.compile(
    r"^platform\s*=\s*https://github\.com/(?P<repo>[^/]+/[^/]+)/releases/download/(?P<tag>[^/]+)/",
    re.M,
)
LIBRARY_RE = re.compile(r"^\s*(?:lib_deps\s*=\s*)?(?P<owner>[\w.-]+)/(?P<name>[^@;\n]+?)\s*@\s*(?P<version>[^\s;]+)\s*$", re.M)
PIP_PIN_RE = re.compile(r"pip install platformio==(?P<version>[\w.]+)")


class OddAnswer(LookupError):
    """A response that is not the shape this report reads."""


def fetch_json(url: str) -> object:
    headers = {"Accept": "application/json", "User-Agent": "protor2-outdated"}
    token = os.environ.get("GITHUB_TOKEN")
    if token and urllib.parse.urlsplit(url).hostname == "api.github.com":
        headers["Authorization"] = f"Bearer {token}"
    request = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(request, timeout=TIMEOUT_SECONDS) as response:
        return json.load(response)


def _expect(value: object, kind: type, what: str) -> object:
    if not isinstance(value, kind):
        raise OddAnswer(f"{what} is a {type(value).__name__}, not a {kind.__name__}")
    return value


def _numbers(version: str) -> tuple[int, ...] | None:
    """A stable release's numbers, or None for a pre-release or a name this
    report does not order (pioarduino's 55.03.312-1 orders as 55.03.312.1)."""
    match = re.fullmatch(r"v?(\d+(?:\.\d+)*)(?:[-.]?(?:post)?(\d+))?", version)
    if not match:
        return None
    numbers = tuple(int(part) for part in match.group(1).split("."))
    return numbers + ((int(match.group(2)),) if match.group(2) else ())


def newest_on_line(versions: list[str], pinned: str) -> str:
    """The newest stable release among `versions` that shares the pin's first
    number, "-" when none does. Ordered by number only inside one line: across
    lines pioarduino's old 2024.07.00 tags would outrank 55.03.313, so the
    newest release overall is the service's own answer, not this order."""
    mine = _numbers(pinned)
    line = sorted((n, v) for v in versions
                  if (n := _numbers(v)) is not None and mine and n[0] == mine[0])
    return line[-1][1] if line else "-"


def github_releases(repo: str) -> tuple[str, list[str]]:
    """(the stable release published last, every stable release's tag)."""
    releases = _expect(fetch_json(f"https://api.github.com/repos/{repo}/releases?per_page=100"),
                       list, f"{repo} releases")
    stable = [r for r in releases if isinstance(r, dict)
              and not r.get("prerelease") and not r.get("draft")
              and isinstance(r.get("tag_name"), str) and isinstance(r.get("published_at"), str)]
    if not stable:
        raise OddAnswer(f"{repo} lists no stable release")
    newest = max(stable, key=lambda r: r["published_at"])["tag_name"]
    return newest, [r["tag_name"] for r in stable]


def registry_versions(owner: str, name: str) -> tuple[str, list[str]]:
    """(the registry's current version, every version it lists)."""
    path = "/".join(urllib.parse.quote(part) for part in (owner, "library", name))
    answer = _expect(fetch_json(f"https://api.registry.platformio.org/v3/packages/{path}"),
                     dict, f"{owner}/{name}")
    current = _expect(_expect(answer.get("version"), dict, f"{owner}/{name} version").get("name"),
                      str, f"{owner}/{name} version name")
    versions = _expect(answer.get("versions"), list, f"{owner}/{name} versions")
    return current, [v["name"] for v in versions if isinstance(v, dict) and isinstance(v.get("name"), str)]


def pypi_versions(dist: str) -> tuple[str, list[str]]:
    """(PyPI's latest stable release, every release not wholly yanked)."""
    answer = _expect(fetch_json(f"https://pypi.org/pypi/{urllib.parse.quote(dist)}/json"),
                     dict, dist)
    latest = _expect(_expect(answer.get("info"), dict, f"{dist} info").get("version"),
                     str, f"{dist} version")
    releases = _expect(answer.get("releases"), dict, f"{dist} releases")
    # A release whose every file is yanked is not one to move to.
    return latest, [v for v, files in releases.items()
                    if isinstance(files, list) and files
                    and not all(isinstance(f, dict) and f.get("yanked") for f in files)]


def pins() -> list[tuple[str, str, str, object]]:
    """(kind, what, pinned, lookup) for every pin, each listed once."""
    rows: list[tuple[str, str, str, object]] = []
    seen: set[tuple[str, str]] = set()
    ini = PLATFORMIO_INI.read_text()

    def add(kind: str, what: str, pinned: str, lookup: object) -> None:
        if (what, pinned) not in seen:
            seen.add((what, pinned))
            rows.append((kind, what, pinned, lookup))

    for match in PLATFORM_RE.finditer(ini):
        repo, tag = match.group("repo"), match.group("tag")
        add("platform", repo, tag, lambda repo=repo: github_releases(repo))
    for line in ini.splitlines():
        if line.lstrip().startswith(";"):
            continue
        match = LIBRARY_RE.match(line)
        if match and "://" not in line:
            owner, name, version = match.group("owner"), match.group("name").strip(), match.group("version")
            add("library", f"{owner}/{name}", version,
                lambda owner=owner, name=name: registry_versions(owner, name))
    for match in PIP_PIN_RE.finditer(SETUP_ACTION.read_text()):
        add("core", "platformio (PATH, CI)", match.group("version"), lambda: pypi_versions("platformio"))
    add("core", "pioarduino (penv)", ".".join(map(str, pio_lock.PINNED_PIO_VERSION)),
        lambda: pypi_versions("pioarduino"))
    return rows


BEHIND = "newer line out"
BEHIND_ON_LINE = "newer release on its line"


def main() -> int:
    table = []
    for kind, what, pinned, lookup in pins():
        try:
            newest, versions = lookup()
            on_line = newest_on_line(versions, pinned)
            if on_line not in ("-", pinned):
                state = BEHIND_ON_LINE
            elif newest != pinned:
                state = BEHIND
            else:
                state = "current"
        except (OSError, ValueError, LookupError) as err:
            # Network, HTTP and response-shape faults (OddAnswer is a
            # LookupError): reported in the row and counted apart, and the
            # other rows still print.
            newest, on_line, state = "?", "?", f"lookup failed: {type(err).__name__}: {err}"
        table.append((kind, what, pinned, newest, on_line, state))
    heads = ("kind", "pin", "pinned", "newest", "newest on its line")
    widths = [max(len(str(row[i])) for row in table + [heads]) for i in range(5)]
    print("  ".join(h.ljust(w) for h, w in zip(heads, widths)))
    for row in table:
        print("  ".join(str(cell).ljust(w) for cell, w in zip(row[:5], widths)) + "  " + row[5])
    on_line = sum(1 for row in table if row[5] == BEHIND_ON_LINE)
    behind = sum(1 for row in table if row[5] == BEHIND)
    failed = sum(1 for row in table if row[5].startswith("lookup failed"))
    print(f"\n{len(table)} pins: {on_line} behind on their own line, {behind} behind only a newer line, "
          f"{failed} not looked up. A pin held back on purpose carries its reason beside it "
          "(AGENTS.md, Change Hygiene).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
