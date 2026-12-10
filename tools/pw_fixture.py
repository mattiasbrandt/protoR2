#!/usr/bin/env python3
"""Run one folder of fixture Playwright scripts with the env they need.

    make pw-fixture DIR=seq

Starts tools/serve_editor_fixture.py on a free port and runs every script in
test/playwright/<DIR>/ whose `// bench-auto: fixture <page>.html` line names a
page. Each run gets FIXTURE=1, BASE_URL and TARGET_URL at that page, and
HEADLESS=true. A route override installed after the page has loaded does not
reach loadRehearsalFacts(); install it before goto, or page.reload() after.

A script without that line needs a droid (make bench-auto) and is skipped.
The skipped ones are named before the run, and the last line counts the run
against the whole folder ("ok 2 of 10"), so a short run never reads as all of
it. Every fixture script runs, whatever the one before it did, so a hand run
shows every red: each FAIL is printed as it happens and the last line names every script
that failed. The server is stopped when the folder finishes. Exit status is 1
when any script did not exit 0, and 0 when all of them did.
"""

from __future__ import annotations

import argparse
import os
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PLAYWRIGHT = ROOT / "test" / "playwright"
# The path test/playwright/README.md gives. NODE_PATH wins when set.
NODE_PATH_DEFAULT = Path.home() / ".npm" / "_npx" / "e41f203b7505f1fb" / "node_modules"


def _free_port() -> int:
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def _fixture_page(script: Path) -> str | None:
    for line in script.read_text(encoding="utf-8").splitlines():
        text = line.strip()
        if text.startswith("// bench-auto: fixture "):
            page = text.split()[-1]
            if page.endswith(".html"):
                return page
    return None


def _fixture_scripts(folder: Path) -> list[tuple[Path, str]]:
    """(script, page) for every script in `folder` that names a fixture page."""
    return [(script, page) for script in sorted(folder.glob("*.js"))
            if (page := _fixture_page(script))]


def _partition(folder: Path) -> tuple[list[tuple[Path, str]], list[Path]]:
    """The folder's scripts split into (script, page) for every fixture script,
    and the scripts that name no fixture page, which need a droid."""
    fixture = _fixture_scripts(folder)
    named = {script for script, _ in fixture}
    return fixture, [script for script in sorted(folder.glob("*.js")) if script not in named]


def _fixture_folders() -> list[str]:
    """The folders under test/playwright that hold a fixture script: the valid --dir values."""
    return sorted(folder.name for folder in PLAYWRIGHT.iterdir()
                  if folder.is_dir() and _fixture_scripts(folder))


def _folder_name(arg: str) -> str:
    """--dir as a folder name: `test/playwright/configuration` and `configuration/`
    both mean `configuration`, the form a pin is likely to write (#592)."""
    name = arg.strip().rstrip("/")
    for prefix in ("./", "test/playwright/"):
        if name.startswith(prefix):
            name = name[len(prefix):]
    return name


def _node_env(base: str, page: str) -> dict[str, str]:
    env = dict(os.environ)
    env["FIXTURE"] = "1"
    env["HEADLESS"] = "true"
    env["BASE_URL"] = base
    env["TARGET_URL"] = f"{base}/{page}"
    if "NODE_PATH" not in env and NODE_PATH_DEFAULT.is_dir():
        env["NODE_PATH"] = str(NODE_PATH_DEFAULT)
    return env


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--dir", required=True,
                   help="folder under test/playwright, for example seq (a leading"
                        " test/playwright/ is accepted)")
    args = p.parse_args(argv)
    args.dir = _folder_name(args.dir)
    folder = PLAYWRIGHT / args.dir
    scripts, skipped = _partition(folder) if folder.is_dir() else ([], [])
    total = len(scripts) + len(skipped)
    if not scripts:
        why = "no fixture scripts in" if folder.is_dir() else "no such folder:"
        print(f"{why} {folder}", file=sys.stderr)
        print(f"folders with fixture scripts: {', '.join(_fixture_folders())}", file=sys.stderr)
        return 2

    if skipped:
        print(f"skipped {len(skipped)} of {total} with no `// bench-auto: fixture <page>.html` line"
              f" (they need a droid: make bench-auto): {', '.join(s.name for s in skipped)}",
              flush=True)

    port = _free_port()
    base = f"http://127.0.0.1:{port}"
    server = subprocess.Popen(
        [sys.executable, str(ROOT / "tools" / "serve_editor_fixture.py")],
        env={**os.environ, "PA_FIXTURE_PORT": str(port)},
        cwd=ROOT,
    )
    try:
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if server.poll() is not None:
                print("fixture server exited before it listened", file=sys.stderr)
                return 1
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                    break
            except OSError:
                time.sleep(0.1)
        else:
            print("fixture server did not listen", file=sys.stderr)
            return 1
        failed: list[str] = []
        for script, page in scripts:
            print(f"== {script.relative_to(ROOT)}  {page}", flush=True)
            r = subprocess.run(["node", str(script)], cwd=ROOT, env=_node_env(base, page))
            if r.returncode != 0:
                failed.append(script.name)
                print(f"FAIL {script.name} exit {r.returncode}", file=sys.stderr, flush=True)
        if failed:
            print(f"FAIL {len(failed)} of {len(scripts)} run ({total} in {args.dir}):"
                  f" {', '.join(failed)}", file=sys.stderr)
            return 1
        print(f"ok {len(scripts)} of {total} {args.dir}"
              + (f" ({len(skipped)} skipped, they need a droid)" if skipped else ""))
        return 0
    finally:
        server.terminate()
        try:
            server.wait(timeout=5)
        except subprocess.TimeoutExpired:
            server.kill()


if __name__ == "__main__":
    raise SystemExit(main())
