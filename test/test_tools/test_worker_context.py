"""worker_context.py reads a worker's ctx percentage from its Herdr pane.

The pane texts below were captured with `herdr agent read <name> --source
recent-unwrapped --lines 20` on 2026-12-05: one from a full-width pane, one
from a narrow pane whose status line Claude Code cut short at "ctx …".
The status-line icon glyphs (private-use code points) are left out.
"""

import contextlib
import io
import os
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import worker_context  # noqa: E402

FULL = """\
● I'm agent wretro531; reading my own pane (read-only) to capture real status-line text.

● Running 1 shell command…

✽ Transmuting… (3m 5s · ↓ 20.0k tokens)

───────────────────────────────────────────────────────────────────────────────
❯
───────────────────────────────────────────────────────────────────────────────
    ~/Documents/GitHub/wt-retro-531 |   chore/retro-coordinator-tools | 󰚩  Opus 5.5 |   ctx 35% |   resets 5h:2h24m / 7d:3d12h
  ⏵⏵ auto mode on (shift+tab to cycle) · esc to interrupt
"""

# A chat line above mentions a percentage; the cut-short status line below
# must not fall back to it.
NARROW = """\
● The operator saw ctx 91% on #543 earlier.

✶ Beaming… (17m 49s · ↓ 40.9k tokens)

───────────────────────────────────────────────────────────────────────────────────────
❯
───────────────────────────────────────────────────────────────────────────────────────
    ~/Documents/GitHub/wt-543 |   feat/543-mk5-pwm-backend | 󰚩  Opus 5.5 |   ctx …
  ⏵⏵ auto mode on (shift+tab to cycle) · esc to interrupt
"""


class ContextPercent(unittest.TestCase):
    def test_reads_the_status_line(self):
        self.assertEqual(worker_context.context_percent(FULL), 35)

    def test_a_cut_short_status_line_is_unreadable_not_an_older_line(self):
        self.assertIsNone(worker_context.context_percent(NARROW))

    def test_a_chat_line_with_a_percentage_is_not_the_status_line(self):
        chat_only = "● The operator saw ctx 91% on #543 earlier.\n❯\u00a0\n"
        self.assertIsNone(worker_context.context_percent(chat_only))
        # Below the status line too: a redraw can leave chat text under it.
        self.assertEqual(worker_context.context_percent(FULL + "● ctx 91% was #543\n"), 35)

    def test_no_status_line_is_unreadable(self):
        self.assertIsNone(worker_context.context_percent("❯ \n"))


class Main(unittest.TestCase):
    def run_main(self, text, *args):
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.dict(os.environ, {"HERDR_ENV": "1"}), \
                mock.patch.object(worker_context, "read_pane", return_value=text), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = worker_context.main(["--agent", "w1", *args])
        return code, out.getvalue(), err.getvalue()

    def test_below_the_threshold_exits_0(self):
        code, out, _ = self.run_main(FULL)
        self.assertEqual((code, out.strip()), (0, "w1 ctx 35%"))

    def test_at_the_threshold_exits_3(self):
        code, out, _ = self.run_main(FULL, "--warn", "35")
        self.assertEqual(code, 3)
        self.assertIn("ctx 35%", out)

    def test_unreadable_exits_1(self):
        code, _, err = self.run_main(NARROW)
        self.assertEqual(code, 1)
        self.assertIn("cut short", err)

    def test_outside_the_herdr_tui_exits_1(self):
        with mock.patch.dict(os.environ, {"HERDR_ENV": ""}), \
                contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(worker_context.main(["--agent", "w1"]), 1)


if __name__ == "__main__":
    unittest.main()
