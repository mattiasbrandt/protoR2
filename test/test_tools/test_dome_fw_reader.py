#!/usr/bin/env python3
"""No code compares the dome's firmware word outside the dome peer module.

The body asks the dome what it can do, never which product it is (ADR 0072
point 16): src/dome_peer.cpp is the one body reader of the heartbeat's fw, and
include/dome_link_lines.h the one definition of the word. A comparison against
"p2a" anywhere else - firmware, a tool, a test helper - is a product check of
its own, so this walks every source file and fails on one.

An assertion that a written heartbeat reads as expected is not a comparison
the code decides on, so TEST_ASSERT lines are left out.
"""

from __future__ import annotations

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SEARCHED = ("src", "include", "astropixels", "test", "tools")
SOURCE_SUFFIXES = {".c", ".cpp", ".h", ".hpp", ".inc", ".js", ".py"}
ALLOWED = {ROOT / "src" / "dome_peer.cpp", ROOT / "include" / "dome_link_lines.h"}
WORD = re.compile(r'"p2a"|\bkDomeLinkFwProtoR2Astropixels\b|fw=p2a')
COMPARISON = re.compile(r"\bstr(n|case)?cmp\b|\bmemcmp\b|\bstrstr\b|==|!=|\bdomeLinkKeyIs\b|\bcompare\(|\bstartswith\(|\bincludes\(")


def comparisons() -> list[str]:
    found: list[str] = []
    for top in SEARCHED:
        for path in sorted((ROOT / top).rglob("*")):
            if not path.is_file() or path.suffix not in SOURCE_SUFFIXES or path.resolve() in ALLOWED:
                continue
            if path.resolve() == Path(__file__).resolve():
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            for number, line in enumerate(text.splitlines(), 1):
                if WORD.search(line) and COMPARISON.search(line) and "TEST_ASSERT" not in line:
                    found.append(f"{path.relative_to(ROOT)}:{number}: {line.strip()}")
    return found


class DomeFirmwareWordHasOneReader(unittest.TestCase):
    def test_no_p2a_comparison_outside_the_dome_peer_module(self) -> None:
        self.assertEqual([], comparisons())

    def test_the_dome_peer_module_is_the_reader(self) -> None:
        text = (ROOT / "src" / "dome_peer.cpp").read_text(encoding="utf-8")
        self.assertRegex(text, r"strcmp\([^;]*kDomeLinkFwProtoR2Astropixels")

    def test_the_check_sees_a_comparison(self) -> None:
        line = 'if (strcmp(hb.fw, "p2a") == 0) {'
        self.assertTrue(WORD.search(line) and COMPARISON.search(line))


if __name__ == "__main__":
    unittest.main()
