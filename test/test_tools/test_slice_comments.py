"""tools/slice_comments.py: the protocol of a slice's Pin and Status Comment (#612).

Driven through the module's interface against the one in-memory fake.
"""

import sys
import unittest
from datetime import datetime, timezone
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from slice_comments_fake import FakeGitHub  # noqa: E402
import slice_comments as sc  # noqa: E402

ISSUE, SLUG = 612, "slice-comments"
PIN = sc.pin_marker(SLUG)
STATUS = sc.status_marker(ISSUE, SLUG)

PIN_BODY = f"""{PIN}
## Pin

--fenced src,include

### Attempt log
- 2026-12-10 dispatched on abc.

//Claude Code Opus 5.5
"""


class Markers(unittest.TestCase):
    def test_the_status_marker_pattern_reads_back_what_status_marker_writes(self):
        match = sc.STATUS_MARKER_RE.fullmatch(STATUS)
        self.assertEqual((int(match[1]), match[2]), (ISSUE, SLUG))
        self.assertIsNone(sc.STATUS_MARKER_RE.fullmatch(PIN))


class Pin(unittest.TestCase):
    def setUp(self):
        self.gh = FakeGitHub().install(self)
        self.gh.add(ISSUE, "unrelated")

    def test_the_one_pin_is_found_and_another_slices_pin_is_not_it(self):
        self.gh.add(ISSUE, PIN_BODY.replace(PIN, sc.pin_marker("syren-pair")))
        with self.assertRaises(sc.PinError) as none:
            sc.find_pin(ISSUE, SLUG)
        self.assertIn(f"no comment on #{ISSUE} starts with {PIN}", str(none.exception))
        cid = self.gh.add(ISSUE, PIN_BODY)
        self.assertEqual(sc.find_pin(ISSUE, SLUG).id, cid)

    def test_a_second_pin_is_refused_naming_both(self):
        first, second = self.gh.add(ISSUE, PIN_BODY), self.gh.add(ISSUE, PIN_BODY)
        for call in (lambda: sc.find_pin(ISSUE, SLUG), lambda: sc.pin_fences(ISSUE, SLUG),
                     lambda: sc.append_attempt(ISSUE, SLUG, "- a line")):
            with self.subTest(call=call), self.assertRaises(sc.PinError) as raised:
                call()
            self.assertIn(f"2 comments on #{ISSUE} start with {PIN}", str(raised.exception))
            self.assertIn(str(first), str(raised.exception))
            self.assertIn(str(second), str(raised.exception))
        self.assertEqual(self.gh.patches, [])

    def test_the_fenced_lines_are_read_in_order(self):
        self.gh.add(ISSUE, f"{PIN}\n`--fenced src/a.cpp,include/b.h`\n--fenced='data/*.js'\n")
        self.assertEqual(sc.pin_fences(ISSUE, SLUG), ["src/a.cpp", "include/b.h", "data/*.js"])

    def test_a_bare_fenced_line_fences_nothing(self):
        self.gh.add(ISSUE, f"{PIN}\n--fenced\n")
        self.assertEqual(sc.pin_fences(ISSUE, SLUG), [])

    def test_a_pin_without_a_usable_fenced_line_is_refused_with_the_fix(self):
        for text, why in (("Put `--fenced <pathspecs>` in the pin.", "the Pin has no --fenced line"),
                          ("--fenced src/a.cpp src/b.cpp", "separate pathspecs with commas")):
            with self.subTest(text=text):
                gh = FakeGitHub().install(self)
                gh.add(ISSUE, f"{PIN}\n{text}\n")
                with self.assertRaises(sc.PinError) as raised:
                    sc.pin_fences(ISSUE, SLUG)
                self.assertIn(why, str(raised.exception))
                self.assertIn("a bare `--fenced` when nothing is fenced", str(raised.exception))

    def test_a_failed_read_is_a_github_error_not_a_missing_pin(self):
        self.gh.fail_read = lambda n: True
        with self.assertRaises(sc.GitHubError):
            sc.pin_fences(ISSUE, SLUG)


class AttemptLog(unittest.TestCase):
    def setUp(self):
        self.gh = FakeGitHub().install(self)
        self.pin = self.gh.add(ISSUE, PIN_BODY)

    def test_a_line_lands_last_in_the_log_above_the_signature(self):
        said = sc.append_attempt(ISSUE, SLUG, "- 2026-12-10 w1 abc ACCEPT 5/5")
        self.assertIn("appended to the Attempt Log", said)
        self.assertEqual(self.gh.body(self.pin), PIN_BODY.replace(
            "on abc.\n", "on abc.\n- 2026-12-10 w1 abc ACCEPT 5/5\n"))
        self.assertEqual(sc.attempt_lines(self.gh.body(self.pin)),
                         ["- 2026-12-10 dispatched on abc.", "- 2026-12-10 w1 abc ACCEPT 5/5"])

    def test_an_entry_with_the_same_key_is_replaced_in_place_and_a_repeat_writes_nothing(self):
        sc.append_attempt(ISSUE, SLUG, "- x merged as m1, NOT pushed.")
        said = sc.append_attempt(ISSUE, SLUG, "- x merged as m1, pushed.", key="merged as m1,")
        self.assertIn("replaced the entry in", said)
        self.assertEqual(sc.attempt_lines(self.gh.body(self.pin))[1:], ["- x merged as m1, pushed."])
        patches = len(self.gh.patches)
        self.assertIn("already in", sc.append_attempt(ISSUE, SLUG, "- x merged as m1, pushed."))
        self.assertEqual(len(self.gh.patches), patches)

    def test_a_pin_without_the_attempt_log_heading_is_refused(self):
        self.gh.set_body(self.pin, f"{PIN}\n--fenced\n")
        with self.assertRaises(sc.PinError) as raised:
            sc.append_attempt(ISSUE, SLUG, "- a line")
        self.assertIn("### Attempt log", str(raised.exception))
        self.assertEqual(self.gh.patches, [])

    def test_a_failed_read_before_the_patch_says_nothing_was_written(self):
        self.gh.fail_read = lambda n: True
        with self.assertRaises(sc.GitHubError) as raised:
            sc.append_attempt(ISSUE, SLUG, "- a line")
        self.assertIn("nothing written", str(raised.exception))
        self.assertEqual(self.gh.body(self.pin), PIN_BODY)

    def test_a_failed_patch_says_the_edit_may_not_have_gone_through(self):
        self.gh.fail_patch = True
        with self.assertRaises(sc.GitHubError) as raised:
            sc.append_attempt(ISSUE, SLUG, "- a line")
        self.assertIn("may not have gone through", str(raised.exception))
        self.assertNotIn("nothing written", str(raised.exception))

    def test_a_patch_the_read_back_does_not_show_is_edited_but_unconfirmed(self):
        self.gh.drop_patches = True
        with self.assertRaises(sc.UnconfirmedEdit) as raised:
            sc.append_attempt(ISSUE, SLUG, "- a line")
        self.assertIn("edited, but unconfirmed", str(raised.exception))
        self.assertNotIn("nothing written", str(raised.exception))

    def test_a_read_back_that_fails_is_edited_but_unconfirmed(self):
        self.gh.fail_read = lambda n: n == 2  # the read after the PATCH
        with self.assertRaises(sc.UnconfirmedEdit) as raised:
            sc.append_attempt(ISSUE, SLUG, "- a line")
        self.assertIn("edited, but unconfirmed", str(raised.exception))
        self.assertIn("reading it back failed", str(raised.exception))


class StatusComment(unittest.TestCase):
    def setUp(self):
        self.gh = FakeGitHub().install(self)

    def test_the_token_is_the_last_line_and_a_signature_does_not_count(self):
        self.assertEqual(sc.done_token("WORKER_DONE: ok\n//Grok Build Grok 4.7\n"), "ok")
        self.assertEqual(sc.done_token("WORKER_DONE: blocked\n"), "blocked")
        self.assertIsNone(sc.done_token("WORKER_DONE: ok\n\nGate restarted; still running.\n"))
        self.assertIsNone(sc.done_token("WORKER_DONE: ok\nGate restarted.\n//sig\n"))

    def test_no_status_comment_yet_is_not_done(self):
        self.gh.add(ISSUE, PIN_BODY)
        self.assertIsNone(sc.find_status(ISSUE, SLUG))
        self.assertIsNone(sc.status_done(ISSUE, SLUG))

    def test_a_second_status_comment_is_refused_naming_both(self):
        first = self.gh.add(ISSUE, f"{STATUS}\nWORKER_DONE: ok\n")
        second = self.gh.add(ISSUE, f"{STATUS}\nstarting\n")
        for call in (lambda: sc.status_done(ISSUE, SLUG), lambda: sc.clear_done(ISSUE, SLUG)):
            with self.subTest(call=call), self.assertRaises(sc.StatusCommentError) as raised:
                call()
            self.assertIn(f"2 comments on #{ISSUE} start with {STATUS}", str(raised.exception))
            self.assertIn(str(first), str(raised.exception))
            self.assertIn(str(second), str(raised.exception))
        self.assertEqual(self.gh.patches, [])

    def test_since_counts_only_an_edit_strictly_after_it(self):
        self.gh.add(ISSUE, f"{STATUS}\nWORKER_DONE: ok\n", updated_at="2026-10-08T15:00:00Z")
        at = datetime(2026, 10, 8, 15, 0, 0, tzinfo=timezone.utc)
        self.assertIsNone(sc.status_done(ISSUE, SLUG, since=at))
        self.assertEqual(sc.status_done(ISSUE, SLUG, since=sc.instant("2026-10-08T14:59:59Z")), "ok")
        self.assertEqual(sc.status_done(ISSUE, SLUG), "ok")

    def test_clear_done_drops_the_token_and_a_signature_after_it(self):
        cid = self.gh.add(ISSUE, f"{STATUS}\nRework 1 notes.\n\nWORKER_DONE: blocked\n\n//Claude\n")
        self.assertIn("cleared", sc.clear_done(ISSUE, SLUG))
        self.assertEqual(self.gh.body(cid), f"{STATUS}\nRework 1 notes.\n")
        self.assertIsNone(sc.status_done(ISSUE, SLUG))

    def test_clear_done_leaves_a_comment_whose_last_line_is_not_the_token(self):
        cid = self.gh.add(ISSUE, f"{STATUS}\nWORKER_DONE: ok\nGate restarted.\n")
        self.assertIn("left as is", sc.clear_done(ISSUE, SLUG))
        self.assertIn("nothing to clear", sc.clear_done(ISSUE, "another-slice"))
        self.assertEqual(self.gh.patches, [])
        self.assertEqual(self.gh.body(cid), f"{STATUS}\nWORKER_DONE: ok\nGate restarted.\n")

    def test_a_clear_the_read_back_does_not_show_is_edited_but_unconfirmed(self):
        self.gh.add(ISSUE, f"{STATUS}\nWORKER_DONE: ok\n")
        self.gh.drop_patches = True
        with self.assertRaises(sc.UnconfirmedEdit) as raised:
            sc.clear_done(ISSUE, SLUG)
        self.assertIn("edited, but unconfirmed", str(raised.exception))


if __name__ == "__main__":
    unittest.main()
