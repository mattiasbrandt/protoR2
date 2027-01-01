#!/usr/bin/env python3
"""List every toolchain and library pin beside the newest stable release of each.

Dependabot reads GitHub Actions and npm here, never PlatformIO, so the ESP32
platform, the libraries and PlatformIO itself went unnoticed while they fell
behind (#696). This is the check that notices: run it before a release
(`make outdated`).

It only reports. Every row is printed, a lookup that fails says why in its own
row, and the exit status is 0 whatever it found: a pin may be held back on
purpose, and the reason is written beside that pin, not here.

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


def fetch_json(url: str) -> object:
    headers = {"Accept": "application/json", "User-Agent": "protor2-outdated"}
    token = os.environ.get("GITHUB_TOKEN")
    if token and urllib.parse.urlsplit(url).hostname == "api.github.com":
        headers["Authorization"] = f"Bearer {token}"
    request = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(request, timeout=TIMEOUT_SECONDS) as response:
        return json.load(response)


def newest_github_release(repo: str) -> str:
    releases = fetch_json(f"https://api.github.com/repos/{repo}/releases?per_page=30")
    stable = [r for r in releases if not r.get("prerelease") and not r.get("draft")]
    if not stable:
        raise LookupError(f"{repo} lists no stable release")
    return max(stable, key=lambda r: r["published_at"])["tag_name"]


def newest_registry_library(owner: str, name: str) -> str:
    path = "/".join(urllib.parse.quote(part) for part in (owner, "library", name))
    return fetch_json(f"https://api.registry.platformio.org/v3/packages/{path}")["version"]["name"]


def newest_pypi(dist: str) -> str:
    return fetch_json(f"https://pypi.org/pypi/{urllib.parse.quote(dist)}/json")["info"]["version"]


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
        add("platform", repo, tag, lambda repo=repo: newest_github_release(repo))
    for line in ini.splitlines():
        if line.lstrip().startswith(";"):
            continue
        match = LIBRARY_RE.match(line)
        if match and "://" not in line:
            owner, name, version = match.group("owner"), match.group("name").strip(), match.group("version")
            add("library", f"{owner}/{name}", version,
                lambda owner=owner, name=name: newest_registry_library(owner, name))
    for match in PIP_PIN_RE.finditer(SETUP_ACTION.read_text()):
        add("core", "platformio (PATH, CI)", match.group("version"), lambda: newest_pypi("platformio"))
    add("core", "pioarduino (penv)", ".".join(map(str, pio_lock.PINNED_PIO_VERSION)),
        lambda: newest_pypi("pioarduino"))
    return rows


def main() -> int:
    table = []
    for kind, what, pinned, lookup in pins():
        try:
            newest = lookup()
            state = "current" if newest == pinned else "newer release out"
        except (OSError, ValueError, KeyError, TypeError, LookupError) as err:
            # Network, HTTP and response-shape faults: reported in the row, and
            # the other rows still print.
            newest, state = "?", f"lookup failed: {type(err).__name__}: {err}"
        table.append((kind, what, pinned, newest, state))
    widths = [max(len(str(row[i])) for row in table + [("kind", "pin", "pinned", "newest", "")])
              for i in range(4)]
    print("  ".join(h.ljust(w) for h, w in zip(("kind", "pin", "pinned", "newest"), widths)))
    for row in table:
        print("  ".join(str(cell).ljust(w) for cell, w in zip(row[:4], widths)) + "  " + row[4])
    behind = sum(1 for row in table if row[4] == "newer release out")
    print(f"\n{behind} of {len(table)} pins have a newer release. A pin held back on purpose "
          "carries its reason beside it (AGENTS.md, Change Hygiene).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
