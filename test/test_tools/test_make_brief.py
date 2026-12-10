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

sys.path.insert(0, str(Path(__file__).resolve().parent))

import make_brief  # noqa: E402
import slice_comments  # noqa: E402
from slice_comments_fake import FakeGitHub  # noqa: E402


def _pin(slug, *lines):
    return "\n".join([f"<!-- coordinator-pin-{slug} -->", "Attempt log.", *lines, ""])


class _StubbedPin(unittest.TestCase):
    """make_brief reads the pin through slice_comments, answered here by the one
    fake, and the issue body with gh, handed over here. #355 carries a pin."""
    body = "A ticket."

    def setUp(self):
        self.gh = FakeGitHub().install(self)
        self.gh.add(355, _pin("355rr", "--fenced"))
        patcher = mock.patch.object(make_brief, "_issue_body", lambda issue: self.body)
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
        # The coordinator's wait names the slice, not a marker it would retype.
        self.assertIn("tools/wait_worker.py --issue 355 --slug 355rr`", brief)
        # The coordinator's header above the rule is not part of the prompt.
        self.assertNotIn("make_brief.py", brief)

    def test_refuses_to_write_a_brief_with_a_leftover_placeholder(self):
        self.gh.add(1, _pin("a", "--fenced"))  # refused for the placeholder, not the pin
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


class TestsFirst(_StubbedPin):
    """--tests-first swaps the #464 no-test banner for the tests-first rule (#605)."""

    def render(self, *extra):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "brief.md"
            with contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()):
                rc = make_brief.main(["--issue", "355", "--slug", "355rr", "--worktree", "w",
                                      "--base", "b", "--out", str(out), *extra])
            self.assertEqual(rc, 0)
            return out.read_text()

    def test_the_flag_replaces_the_banner(self):
        brief = self.render("--tests-first")
        self.assertIn("Write the tests the ticket names first", brief)
        self.assertNotIn("DO NOT ADD A TEST", brief)
        self.assertNotIn("or to add a test or a mutation patch", brief)
        self.assertEqual(make_brief.leftover_placeholders(brief), [])

    def refused(self, template_body, *extra):
        with tempfile.TemporaryDirectory() as tmp:
            template = Path(tmp) / "t.md"
            template.write_text("header\n\n---\n\n" + template_body)
            out = Path(tmp) / "brief.md"
            with contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()) as err:
                rc = make_brief.main(["--issue", "355", "--slug", "355rr", "--worktree", "w",
                                      "--base", "b", "--out", str(out),
                                      "--template", str(template), *extra])
            self.assertEqual(rc, 1)
            self.assertFalse(out.exists())
            return err.getvalue()

    def test_a_block_missing_a_marker_is_refused_in_both_modes(self):
        # Followed by a good block, a broken one once swallowed the text
        # between them in one mode and left no marker behind (#605 review F1).
        good = "{IF_TESTS_FIRST}\nb1\n{ELSE}\nb2\n{END_IF}\n"
        for missing, broken, word in (
                ("{ELSE}", "{IF_TESTS_FIRST}\na1\n{END_IF}\n", "{END_IF}"),
                ("{END_IF}", "{IF_TESTS_FIRST}\na1\n{ELSE}\na2\n", "{IF_TESTS_FIRST}")):
            for extra in ((), ("--tests-first",)):
                with self.subTest(missing=missing, flag=extra):
                    err = self.refused("pre\n" + broken + "BETWEEN\n" + good + "post\n", *extra)
                    self.assertIn(word, err)

    def test_without_the_flag_the_banner_stays(self):
        brief = self.render()
        self.assertIn("DO NOT ADD A TEST OR A MUTATION PATCH", brief)
        self.assertNotIn("Write the tests the ticket names first", brief)
        self.assertEqual(make_brief.leftover_placeholders(brief), [])


class PinFences(_StubbedPin):
    def brief(self, *comments):
        """Brief #543 slice 543pwm with `comments` as the issue's only comments."""
        self.gh = FakeGitHub().install(self)
        for body in comments:
            self.gh.add(543, body)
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
        self.assertIn("the Pin has no --fenced line", err)
        self.assertIn("a bare `--fenced` when nothing is fenced", err)

    def test_no_pin_or_another_slices_pin_is_refused(self):
        rc, brief, err = self.brief(_pin("543other", "--fenced"), "<!-- worker-status-543-543pwm -->")
        self.assertEqual((rc, brief), (1, None))
        self.assertIn("no comment on #543 starts with <!-- coordinator-pin-543pwm -->", err)

    def test_space_separated_pathspecs_are_refused(self):
        rc, brief, err = self.brief(_pin("543pwm", "--fenced src/a.cpp src/b.cpp"))
        self.assertEqual((rc, brief), (1, None))
        self.assertIn("separate pathspecs with commas", err)

    def test_a_failed_read_is_refused(self):
        self.gh.fail_read = lambda n: True
        with contextlib.redirect_stderr(io.StringIO()) as err:
            rc = make_brief.main(["--issue", "543", "--slug", "543pwm", "--worktree", "w",
                                  "--base", "b", "--out", "/nonexistent/brief.md"])
        self.assertEqual(rc, 1)
        self.assertIn("HTTP 502", err.getvalue())


class NewSettingWarning(_StubbedPin):
    """A new Setting with data/web_api.js fenced is warned about, not refused (#592)."""
    brief = PinFences.brief

    def test_a_setting_macro_with_data_fenced_warns_and_still_writes(self):
        self.body = 'PA_MEMBER("domeRotationMember", "components.domeRotation.member", ...)'
        rc, brief, err = self.brief(_pin("543pwm", "--fenced src/a.cpp,data/"))
        self.assertEqual(rc, 0)
        self.assertIsNotNone(brief)
        self.assertIn("declares a new Setting", err)
        self.assertIn("SETTING_WORDS", err)

    def test_an_audio_setting_macro_and_lowercase_words_warn(self):
        for body in ('PA_OPTIONAL_TRACK("chirp", "snd_chirp", Immediate, snd_chirp),',
                     'PA_AUDIO("x", "k", Immediate, m, 0, 9, 0, AudioTracks)',
                     "adds a new setting for the dome", "a member setting for the dome",
                     "adds two new Settings", "adds a new droid Setting"):
            with self.subTest(body=body):
                self.body = body
                _, _, err = self.brief(_pin("543pwm", "--fenced data/"))
                self.assertIn("SETTING_WORDS", err)

    def test_the_words_with_the_file_itself_fenced_warn(self):
        self.body = "Adds a new Setting for the dome."
        _, _, err = self.brief(_pin("543pwm", "--fenced data/web_api.js"))
        self.assertIn("SETTING_WORDS", err)

    def test_no_warning_when_data_is_open_or_no_setting_is_declared(self):
        self.body = "Adds a new Setting for the dome."
        _, _, err = self.brief(_pin("543pwm", "--fenced src/,data/web_api_other.js"))
        self.assertNotIn("SETTING_WORDS", err)
        self.body = "Changes the dome task."
        _, _, err = self.brief(_pin("543pwm", "--fenced data/"))
        self.assertNotIn("SETTING_WORDS", err)

    def test_a_dot_slash_glob_fence_warns(self):
        # The fence is read as the gate's `git diff -- <fences>` reads it.
        self.body = "Adds a new Setting for the dome."
        rc, brief, err = self.brief(_pin("543pwm", "--fenced ./data/*.js"))
        self.assertEqual(rc, 0)
        self.assertIsNotNone(brief)
        self.assertIn("SETTING_WORDS", err)

    def test_a_fence_that_cannot_cover_the_file_never_reads_the_body(self):
        def unreachable(issue):
            raise slice_comments.GitHubError("reading the body failed: HTTP 502")
        with mock.patch.object(make_brief, "_issue_body", side_effect=unreachable) as body:
            rc, brief, err = self.brief(_pin("543pwm", "--fenced src/"))
        self.assertEqual(rc, 0)
        self.assertIsNotNone(brief)
        body.assert_not_called()
        self.assertNotIn("warning", err)

    def test_a_failed_body_read_warns_and_still_writes(self):
        def unreachable(issue):
            raise slice_comments.GitHubError("reading the body failed: HTTP 502")
        with mock.patch.object(make_brief, "_issue_body", side_effect=unreachable):
            rc, brief, err = self.brief(_pin("543pwm", "--fenced data/"))
        self.assertEqual(rc, 0)
        self.assertIsNotNone(brief)
        self.assertIn("could not check", err)

    def test_a_dot_fence_covers_every_path(self):
        for spec in (".", "./"):
            with self.subTest(spec=spec):
                self.assertTrue(make_brief.fences_cover([spec], "data/web_api.js"))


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
        self.assertIn("Write /tmp/review-545-545builder.md", brief)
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

    def test_two_slices_of_one_issue_write_different_review_files(self):
        # One file per issue made two reviewers of #605 share one path (#605).
        briefs = {}
        for slug in ("skill", "tools"):
            with tempfile.TemporaryDirectory() as tmp:
                focus = Path(tmp) / "focus.md"
                focus.write_text(self.FOCUS)
                out = Path(tmp) / "brief.md"
                with contextlib.redirect_stdout(io.StringIO()), \
                        contextlib.redirect_stderr(io.StringIO()):
                    rc = make_brief.main(["--review", "--issue", "605", "--slug", slug,
                                          "--worktree", "w", "--base", "b",
                                          "--focus", str(focus), "--out", str(out)])
                self.assertEqual(rc, 0)
                briefs[slug] = out.read_text()
        self.assertIn("Write /tmp/review-605-skill.md", briefs["skill"])
        self.assertIn("Write /tmp/review-605-tools.md", briefs["tools"])
        self.assertNotIn("/tmp/review-605-tools.md", briefs["skill"])

    def test_a_deeper_heading_stays_in_its_section(self):
        sections = make_brief.focus_sections(
            "## What the slice does\nChanges the gate.\n\n## Check specifically\n"
            "Inspect the change.\n### Safety\nDo not bypass estop.\n## Notes\nnot ours\n")
        self.assertEqual(sections["{CHECK_SPECIFICALLY}"],
                         "Inspect the change.\n### Safety\nDo not bypass estop.")
        self.assertEqual(sections["{SLICE_DOES}"], "Changes the gate.")

    def test_a_line_opening_with_an_issue_number_is_not_a_heading(self):
        sections = make_brief.focus_sections(
            "## What the slice does\nAdds the row.\n\n## Check specifically\n"
            "#584: with the row added, the gate still passes.\n")
        self.assertEqual(sections["{CHECK_SPECIFICALLY}"],
                         "#584: with the row added, the gate still passes.")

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
