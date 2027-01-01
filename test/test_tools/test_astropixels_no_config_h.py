#!/usr/bin/env python3
"""No file under astropixels/ reaches include/config.h or include/robot_state.h.

protoR2astropixels is a second firmware, not a Board Variant (ADR 0072): it
has no PA_BOARD, and config.h refuses to compile without one, while
robot_state.h is the body's shared state. A dome source that includes either,
directly or through a header it includes, would either fail the dome build or
tie the dome to the body's pin map, so the rule is checked here on every
quoted include, followed through include/ and astropixels/ as the compiler
would.
"""

from __future__ import annotations

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DOME = ROOT / "astropixels"
INCLUDE_DIRS = (ROOT / "include",)
FORBIDDEN = ("config.h", "robot_state.h")
SOURCE_SUFFIXES = {".c", ".cpp", ".h", ".hpp", ".inc"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)


def resolve(name: str, including: Path) -> Path | None:
    for directory in (including.parent, *INCLUDE_DIRS):
        candidate = (directory / name).resolve()
        if candidate.is_file():
            return candidate
    return None


def forbidden_chains(start: Path) -> list[list[str]]:
    """Every include chain from start that reaches a forbidden header."""
    chains: list[list[str]] = []
    seen: set[Path] = set()

    def walk(path: Path, chain: list[str]) -> None:
        if path in seen:
            return
        seen.add(path)
        for name in INCLUDE_RE.findall(path.read_text(encoding="utf-8", errors="replace")):
            target = resolve(name, path)
            if target is None:
                continue
            step = chain + [str(target.relative_to(ROOT))]
            if target.name in FORBIDDEN:
                chains.append(step)
                continue
            walk(target, step)

    walk(start, [str(start.relative_to(ROOT))])
    return chains


class AstropixelsReachesNoBodyConfig(unittest.TestCase):
    def test_no_dome_source_reaches_config_h_or_robot_state_h(self):
        sources = [p for p in DOME.rglob("*") if p.suffix in SOURCE_SUFFIXES and p.is_file()]
        self.assertTrue(sources, "no sources found under astropixels/")
        found = [" -> ".join(chain) for source in sources for chain in forbidden_chains(source)]
        self.assertEqual(found, [], "dome sources that reach a body-only header:\n" + "\n".join(found))

    def test_the_check_sees_a_chain_through_a_header(self):
        # Proves the walk follows includes rather than only reading the first
        # file: include/web_server.h reaches config.h, so a dome file that
        # included it would be reported.
        self.assertTrue(forbidden_chains(ROOT / "include" / "web_server.h"))


if __name__ == "__main__":
    unittest.main()
