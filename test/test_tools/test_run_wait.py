"""tools/run_wait.py reads the line that sizes a Verification run."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import run_wait  # noqa: E402


class Headline(unittest.TestCase):
    def test_reads_each_kind_through_log_prefixes_and_colour(self):
        for line in ("**Full run:** `tools/ci_changes.py` defines how Verification itself runs",
                     "**Light run:** no class needed, only the always-on checks.",
                     "**Runs:** `tools`."):
            log = f"changes\tDecide\t2026-12-01T00:00:00Z \x1b[36m{line}\x1b[0m\n"
            m = run_wait.HEADLINE.search(run_wait.ANSI.sub("", log))
            self.assertEqual(m.group(0), line)

    def test_no_headline_no_match(self):
        self.assertIsNone(run_wait.HEADLINE.search("- `boards`: skipped"))


if __name__ == "__main__":
    unittest.main()
