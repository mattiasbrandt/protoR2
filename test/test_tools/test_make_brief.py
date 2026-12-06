#!/usr/bin/env python3
"""tools/make_brief.py renders the real worker-brief template with both markers (#470)."""

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import make_brief  # noqa: E402


def _pin(slug, *lines):
    return "\n".join([f"<!-- coordinator-pin-{slug} -->", "Attempt log.", *lines, ""])


class _StubbedPin(unittest.TestCase):
    """make_brief reads the pin with gh; these tests hand it the comments."""
    comments = [_pin("355rr", "--fenced")]

    def setUp(self):
        patcher = mock.patch.object(make_brief, "_comment_bodies", lambda issue: list(self.comments))
        patcher.start()
        self.addCleanup(patcher.stop)


class RenderTemplate(_StubbedPin):
    def test_no_placeholder_survives_and_both_markers_appear(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "brief.md"
            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout):
                rc = make_brief.main(["--issue", "355", "--slug", "355rr",
                                      "--worktree", "../wt-355rr",
                                      "--base", "epic/operator-experience",
                                      "--out", str(out)])
            self.assertEqual(rc, 0)
            self.assertEqual(stdout.getvalue().strip(), str(out))
            brief = out.read_text()

        self.assertEqual(make_brief.leftover_placeholders(brief), [])
        self.assertIn("<!-- coordinator-pin-355rr -->", brief)
        self.assertIn("<!-- worker-status-355-355rr -->", brief)
        self.assertIn("--json /tmp/slice-355rr.json`", brief)  # a bare --fenced adds nothing
        # The coordinator's header above the rule is not part of the prompt.
        self.assertNotIn("make_brief.py", brief)

    def test_refuses_to_write_a_brief_with_a_leftover_placeholder(self):
        self.comments = [_pin("a", "--fenced")]  # refused for the placeholder, not the pin
        with tempfile.TemporaryDirectory() as tmp:
            template = Path(tmp) / "t.md"
            template.write_text("header\n\n---\n\n#{ISSUE} {Issue}\n")
            out = Path(tmp) / "brief.md"
            with contextlib.redirect_stderr(io.StringIO()) as err:
                rc = make_brief.main(["--issue", "1", "--slug", "a", "--worktree", "w",
                                      "--base", "b", "--out", str(out),
                                      "--template", str(template)])
            self.assertEqual(rc, 1)
            self.assertIn("unfilled placeholders: {Issue}", err.getvalue())
            self.assertFalse(out.exists())

    def test_refuses_a_numbered_placeholder_in_an_argument(self):
        for flag, value in (("--worktree", "{WORKTREE_2}"), ("--base", "{BASE2}")):
            args = {"--worktree": "../wt-1", "--base": "main", flag: value}
            with self.subTest(flag=flag), tempfile.TemporaryDirectory() as tmp:
                out = Path(tmp) / "brief.md"
                with contextlib.redirect_stderr(io.StringIO()), \
                        self.assertRaises(SystemExit) as raised:
                    make_brief.main(["--issue", "1", "--slug", "a",
                                     "--worktree", args["--worktree"],
                                     "--base", args["--base"], "--out", str(out)])
                self.assertEqual(raised.exception.code, 2)
                self.assertFalse(out.exists())

    def test_finds_a_numbered_placeholder_left_in_a_brief(self):
        self.assertEqual(make_brief.leftover_placeholders("{BASE2} {owner}/{repo}"), ["{BASE2}"])


class PinFences(_StubbedPin):
    def brief(self, *comments):
        self.comments = list(comments)
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "brief.md"
            with contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()) as err:
                rc = make_brief.main(["--issue", "543", "--slug", "543pwm", "--worktree", "../wt-543",
                                      "--base", "epic/mk5-foot-drive", "--out", str(out)])
            return rc, out.read_text() if out.exists() else None, err.getvalue()

    def test_the_pins_fences_go_into_the_gate_command(self):
        rc, brief, _ = self.brief(_pin("543pwm", "`--fenced src/drive_arbiter.cpp,include/failsafe_gate.h`",
                                       "--fenced=include/vesc_packet.h"))
        self.assertEqual(rc, 0)
        self.assertIn("--json /tmp/slice-543pwm.json --fenced "
                      "src/drive_arbiter.cpp,include/failsafe_gate.h,include/vesc_packet.h`", brief)

    def test_a_pathspec_that_needs_quoting_is_quoted(self):
        rc, brief, _ = self.brief(_pin("543pwm", "--fenced 'src/*.cpp'"))
        self.assertEqual(rc, 0)
        self.assertIn("--fenced 'src/*.cpp'`", brief)

    def test_a_prose_fence_is_refused_with_the_fix(self):
        # #543's pin as it was: a heading and a sentence, nothing the gate reads.
        rc, brief, err = self.brief(_pin("543pwm", "### Fences",
                                         "Do not touch `src/drive_arbiter.cpp` (#540 is in flight)."))
        self.assertEqual((rc, brief), (1, None))
        self.assertIn("the pin has no --fenced line", err)
        self.assertIn("a bare `--fenced` when nothing is fenced", err)

    def test_no_pin_or_another_slices_pin_is_refused(self):
        rc, brief, err = self.brief(_pin("543other", "--fenced"), "<!-- worker-status-543-543pwm -->")
        self.assertEqual((rc, brief), (1, None))
        self.assertIn("no comment on #543 starts with <!-- coordinator-pin-543pwm -->", err)

    def test_space_separated_pathspecs_are_refused(self):
        rc, brief, err = self.brief(_pin("543pwm", "--fenced src/a.cpp src/b.cpp"))
        self.assertEqual((rc, brief), (1, None))
        self.assertIn("separate pathspecs with commas", err)

    def test_a_sentence_mentioning_the_flag_is_not_the_line(self):
        with self.assertRaises(make_brief.PinError):
            make_brief.fences_from_pin("Put `--fenced <pathspecs>` in the pin.\n")

    def test_a_failed_read_is_refused(self):
        def refused(issue):
            raise make_brief.PinError("reading the comments of #543 failed: HTTP 502")
        with mock.patch.object(make_brief, "_comment_bodies", refused), \
                contextlib.redirect_stderr(io.StringIO()) as err:
            rc = make_brief.main(["--issue", "543", "--slug", "543pwm", "--worktree", "w",
                                  "--base", "b", "--out", "/nonexistent/brief.md"])
        self.assertEqual(rc, 1)
        self.assertIn("HTTP 502", err.getvalue())


class ReviewBrief(unittest.TestCase):
    FOCUS = ("## What the slice does\nThe status frame carries {runningFootDrive}.\n\n"
             "## Check specifically\n- `src/tasks/drive.cpp`: no heap on Core 1.\n")

    def render(self, focus_text, *extra):
        with tempfile.TemporaryDirectory() as tmp:
            focus = Path(tmp) / "focus.md"
            focus.write_text(focus_text)
            out = Path(tmp) / "brief.md"
            with contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()) as err:
                rc = make_brief.main(["--review", "--issue", "545", "--slug", "545builder",
                                      "--worktree", "../wt-545", "--base", "epic/mk5-foot-drive",
                                      "--focus", str(focus), "--out", str(out), *extra])
            return rc, out.read_text() if out.exists() else None, err.getvalue()

    def test_the_fixed_part_and_the_focus_both_land(self):
        rc, brief, _ = self.render(self.FOCUS)
        self.assertEqual(rc, 0)
        wt = str((Path.cwd() / "../wt-545").resolve())
        self.assertIn(f"git -C {wt} diff epic/mk5-foot-drive...HEAD", brief)
        self.assertIn("Write /tmp/review-545.md", brief)
        self.assertIn("<!-- coordinator-pin-545builder -->", brief)
        self.assertIn("<!-- worker-status-545-545builder -->", brief)
        self.assertIn(".claude/agents/code-reviewer.md", brief)
        self.assertIn("Do not judge test naming or structure", brief)
        self.assertTrue(brief.rstrip().endswith("the coordinator's wait ends on it."))
        self.assertIn("exactly `REVIEW_DONE`", brief)
        # Braces in the focus text are the slice's words, not placeholders.
        self.assertIn("The status frame carries {runningFootDrive}.", brief)
        self.assertIn("- `src/tasks/drive.cpp`: no heap on Core 1.", brief)
        self.assertNotIn("{SLICE_DOES}", brief)
        self.assertNotIn("{CHECK_SPECIFICALLY}", brief)
        self.assertNotIn("make_brief.py", brief)

    def test_a_deeper_heading_stays_in_its_section(self):
        sections = make_brief.focus_sections(
            "## What the slice does\nChanges the gate.\n\n## Check specifically\n"
            "Inspect the change.\n### Safety\nDo not bypass estop.\n## Notes\nnot ours\n")
        self.assertEqual(sections["{CHECK_SPECIFICALLY}"],
                         "Inspect the change.\n### Safety\nDo not bypass estop.")
        self.assertEqual(sections["{SLICE_DOES}"], "Changes the gate.")

    def test_a_focus_missing_a_section_is_refused(self):
        rc, brief, err = self.render("## What the slice does\nSomething.\n\n## Check specifically\n\n")
        self.assertEqual((rc, brief), (1, None))
        self.assertIn("'## Check specifically'", err)

    def test_review_needs_focus(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as raised:
            make_brief.main(["--review", "--issue", "1", "--slug", "a", "--worktree", "w",
                             "--base", "b", "--out", "/nonexistent/x.md"])
        self.assertEqual(raised.exception.code, 2)

if __name__ == "__main__":
    unittest.main()
