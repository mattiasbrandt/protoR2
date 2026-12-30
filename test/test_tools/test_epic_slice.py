"""tools/epic_slice.py close: one call merges an accepted slice and does its bookkeeping (#594).

git is real: a bare origin, the coordinator's clone with the base checked out,
and the slice's worktree beside it, the way test_epic_worktree.py drives git.
The issue's comments (the Pin, its Attempt Log, the close comment) are the one
in-memory fake behind slice_comments, as every tool's comment tests use. The
rest of gh (the issue body, its labels, posting a comment) and herdr are stood
in for by swapping `epic_slice.run`, the tool's one subprocess seam, the way
that file stands in for `gh issue develop`.
"""

import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import epic_slice  # noqa: E402
import slice_comments  # noqa: E402
from slice_comments_fake import FakeGitHub  # noqa: E402

GIT_ENV = {
    "GIT_CONFIG_GLOBAL": os.devnull,
    "GIT_CONFIG_NOSYSTEM": "1",
    "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t",
    "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t",
}

BODY = """## Outcome
A thing.

- [ ] not a criterion: above the Acceptance heading

## Acceptance
- [ ] one
- [ ] two
  - a note under two, not a box
- [ ] three
- [ ] four

//Claude Code Claude Opus 5.5
"""

PIN = """<!-- coordinator-pin-x -->
## Coordinator pin

### Attempt log
- 2026-12-10 w9 (claude-opus-5-5, medium): dispatched on abc.

//Claude Code Claude Opus 5.5
"""


class FakeIssue:
    """Issue 9 as gh would show it, and every gh call made against it. Its
    comments are `store`, the fake behind slice_comments; posting one through
    `gh issue comment` lands there too."""

    def __init__(self, store: FakeGitHub):
        self.body = BODY
        self.labels = ["in-progress", "chore"]
        self.store = store
        store.add(9, "unrelated")
        self.pin = store.add(9, PIN)
        self.calls = []
        self.fail_on = None
        self.error = epic_slice.StepFailed

    def writes(self):
        return [c for c in self.calls if c[1:3] != ["issue", "view"]] + self.store.patches

    def comments(self):
        return self.store.bodies(9)

    def __call__(self, cmd):
        self.calls.append(cmd)
        if self.fail_on and self.fail_on(cmd):
            raise self.error(f"{' '.join(cmd)} exited 1\nHTTP 502")
        args = cmd[1:]
        if args[:2] == ["issue", "view"]:
            return json.dumps({"body": self.body, "state": "OPEN",
                               "labels": [{"name": n} for n in self.labels]})
        if args[:2] == ["issue", "edit"] and "--body-file" in args:
            self.body = Path(args[args.index("--body-file") + 1]).read_text()
            return ""
        if args[:2] == ["issue", "edit"] and "--remove-label" in args:
            self.labels.remove(args[args.index("--remove-label") + 1])
            return ""
        if args[:2] == ["issue", "comment"]:
            self.store.add(9, Path(args[args.index("--body-file") + 1]).read_text())
            return ""
        raise AssertionError(f"unexpected gh call: {cmd}")


class FakeHerdr:
    def __init__(self):
        self.tabs = [{"tab_id": "w1:t1", "label": "me", "workspace_id": "w1"},
                     {"tab_id": "w1:t2", "label": "w9", "workspace_id": "w1"},
                     {"tab_id": "w2:t1", "label": "w9", "workspace_id": "w2"}]
        self.closed = []

    def __call__(self, cmd):
        args = cmd[1:]
        if args[:2] == ["pane", "get"]:
            return json.dumps({"result": {"pane": {"pane_id": "w1:p1", "tab_id": "w1:t1",
                                                   "workspace_id": "w1"}}})
        if args[:2] == ["tab", "list"]:
            ws = args[args.index("--workspace") + 1]
            return json.dumps({"result": {"tabs": [t for t in self.tabs
                                                   if t["workspace_id"] == ws]}})
        if args[:2] == ["tab", "close"]:
            self.closed.append(args[2])
            return ""
        raise AssertionError(f"unexpected herdr call: {cmd}")


class Close(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        env = mock.patch.dict(os.environ, {**GIT_ENV, "HERDR_PANE_ID": "w1:p1"})
        env.start()
        self.addCleanup(env.stop)
        top = Path(self._tmp.name).resolve()
        self.origin, self.main, self.wt = top / "origin.git", top / "main", top / "wt-9"
        self.git(top, "init", "-q", "--bare", "-b", "epic/x", str(self.origin))
        self.git(top, "clone", "-q", str(self.origin), str(self.main))
        self.git(self.main, "checkout", "-q", "-b", "epic/x")
        for path in ("data/fw-version.json", "data/fs-version.json", "src/a.txt"):
            self.write(self.main, path, f"{path}\n")
        self.commit(self.main, "base")
        self.git(self.main, "push", "-q", "origin", "epic/x")
        self.git(self.main, "worktree", "add", "-q", "-b", "feat/9-x", str(self.wt))
        self.write(self.wt, "src/a.txt", "the slice\n")
        self.commit(self.wt, "the slice")
        self.slice_head = self.git(self.wt, "rev-parse", "HEAD")
        self.base_before = self.git(self.main, "rev-parse", "epic/x")
        self.comment = top / "close.md"
        self.comment.write_text("Merged.\n\n//Claude Code Claude Opus 5.5\n")

        self.gh, self.herdr = FakeIssue(FakeGitHub().install(self)), FakeHerdr()
        real_run = epic_slice.run

        def run(cmd, *a, **kw):
            if cmd[0] == "gh":
                return self.gh(cmd)
            if cmd[0] == "herdr":
                return self.herdr(cmd)
            return real_run(cmd, *a, **kw)

        patch = mock.patch.object(epic_slice, "run", run)
        patch.start()
        self.addCleanup(patch.stop)
        today = mock.patch.object(slice_comments, "today", lambda: "2026-12-10")
        today.start()
        self.addCleanup(today.stop)
        here = os.getcwd()
        os.chdir(self.main)
        self.addCleanup(os.chdir, here)
        self.log(self.approved(self.slice_head))

    def approved(self, head):
        return f"- 2026-12-10 r9 {head[:8]} review round 1: APPROVE"

    def log(self, *lines):
        """Make these the attempt log's lines after the dispatch one."""
        first = "dispatched on abc.\n"
        self.gh.store.set_body(self.gh.pin, PIN.replace(first, first + "".join(f"{t}\n" for t in lines)))

    def review(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = epic_slice.main(["review", "9", "--slug", "x", *args])
        return rc, out.getvalue() + err.getvalue()

    def git(self, cwd, *args):
        return subprocess.run(["git", *args], cwd=cwd, check=True,
                              capture_output=True, text=True).stdout.strip()

    def write(self, repo, path, text):
        target = repo / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text)

    def commit(self, repo, message):
        self.git(repo, "add", "-A")
        self.git(repo, "commit", "-q", "-m", message)

    def close(self, *extra, met="1,3"):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = epic_slice.main(["close", "9", "--base", "epic/x", "--branch", "feat/9-x",
                                  "--slug", "x", "--met", met,
                                  "--comment-file", str(self.comment), *extra])
        return rc, out.getvalue() + err.getvalue()

    def assert_nothing_happened(self, out):
        self.assertEqual(self.git(self.main, "rev-parse", "epic/x"), self.base_before, out)
        self.assertEqual(self.gh.writes(), [], out)
        self.assertEqual(self.herdr.closed, [], out)
        self.assertTrue(self.wt.is_dir(), out)

    def test_a_dirty_base_checkout_is_refused_before_the_merge(self):
        self.write(self.main, "src/a.txt", "uncommitted on the base\n")
        rc, out = self.close()
        self.assertEqual(rc, 2, out)
        self.assertIn("src/a.txt", out)
        self.assert_nothing_happened(out)

    def test_a_head_the_log_does_not_show_approved_is_refused(self):
        rejected = self.approved(self.slice_head).replace("APPROVE", "REJECT")
        logs = {
            "no line": [],
            "another head": [self.approved(self.base_before)],
            "only the gate's verdict": [f"- 2026-12-10 w9 {self.slice_head[:8]} ACCEPT 5/5"],
            "a reject": [rejected],
            "an approve, then a reject": [self.approved(self.slice_head), rejected],
            "an approve, then a hand-edited reject": [
                self.approved(self.slice_head), rejected.replace("REJECT", "**REJECT**")],
        }
        for name, lines in logs.items():
            with self.subTest(name):
                self.log(*lines)
                rc, out = self.close()
                self.assertEqual(rc, 2, out)
                self.assertIn("review", out)
                self.assert_nothing_happened(out)

    def test_a_review_is_logged_by_round_and_opens_the_close(self):
        self.log()
        file = self.comment.with_name("review.md")
        old, new = self.base_before, self.slice_head
        for head, verdict in ((old, "REJECT"), (new, "APPROVE"), (new, "APPROVE")):
            file.write_text(f"1. a finding\n\nHEAD: {head}\nVERDICT: {verdict}\nREVIEW_DONE\n")
            rc, out = self.review("--agent", "r9", "--file", str(file))
            self.assertEqual(rc, 0, out)
        lines = slice_comments.attempt_lines(self.gh.store.body(self.gh.pin))[1:]
        self.assertEqual(lines, [f"- 2026-12-10 r9 {old[:8]} review round 1: REJECT",
                                 f"- 2026-12-10 r9 {new[:8]} review round 2: APPROVE"])
        rc, out = self.close()
        self.assertEqual(rc, 0, out)

    def test_an_unfinished_review_file_is_refused(self):
        file = self.comment.with_name("review.md")
        for text in ("VERDICT: APPROVE\nREVIEW_DONE\n",
                     f"HEAD: {self.slice_head}\nVERDICT: APPROVE\n",
                     f"HEAD: {'0' * 40}\nVERDICT: APPROVE\nREVIEW_DONE\n"):
            with self.subTest(text):
                file.write_text(text)
                rc, out = self.review("--agent", "r9", "--file", str(file))
                self.assertEqual(rc, 2, out)
                self.assertEqual(self.gh.writes(), [], out)

    def test_a_merge_without_a_pane_review_says_so_in_the_log(self):
        self.log(self.approved(self.base_before))
        none = ("--none", "fold-in of two nits, read by hand", "--head", "feat/9-x")
        rc, out = self.review(*none)
        self.assertEqual(rc, 0, out)
        self.assertIn(f"- 2026-12-10 {self.slice_head[:8]} no pane review: fold-in of two nits,"
                      " read by hand\n", self.gh.store.body(self.gh.pin))
        rc, out = self.close()
        self.assertEqual(rc, 0, out)
        # Not a way past a pane's REJECT.
        self.log(self.approved(self.slice_head).replace("APPROVE", "REJECT"))
        rc, out = self.review(*none)
        self.assertEqual(rc, 2, out)
        # Nor is a rework of it, on another head.
        self.log(self.approved(self.base_before).replace("APPROVE", "REJECT"))
        rc, out = self.review(*none)
        self.assertEqual(rc, 2, out)

    def test_a_capitalised_review_line_is_refused_not_skipped(self):
        self.log(self.approved(self.slice_head),
                 self.approved(self.slice_head).replace("APPROVE", "REJECT").replace("review", "Review"))
        rc, out = self.close()
        self.assertNotEqual(rc, 0, out)
        self.assertIn("does not read as a review", out)

    def test_a_note_that_mentions_a_review_round_does_not_block_the_close(self):
        self.log(self.approved(self.slice_head), "- polling rejected: review round 2 found it slow")
        rc, out = self.close()
        self.assertEqual(rc, 0, out)

    def test_a_partial_met_ticks_only_those_boxes(self):
        rc, out = self.close("--tabs", "w9", "--push")
        self.assertEqual(rc, 0, out)
        acceptance = self.gh.body.split("## Acceptance", 1)[1]
        self.assertIn("- [x] one", acceptance)
        self.assertIn("- [ ] two", acceptance)
        self.assertIn("- [x] three", acceptance)
        self.assertIn("- [ ] four", acceptance)
        self.assertIn("- [ ] not a criterion", self.gh.body)
        # The rest of the close, in the same call.
        tip = self.git(self.main, "rev-parse", "epic/x")
        self.git(self.main, "merge-base", "--is-ancestor", self.slice_head, tip)
        self.assertEqual(self.git(self.main, "rev-parse", "origin/epic/x"), tip)
        self.assertEqual(self.gh.comments()[-1], self.comment.read_text())
        pin = self.gh.store.body(self.gh.pin)
        line = f"- 2026-12-10 {self.slice_head[:8]}: merged into epic/x as {tip[:8]}"
        self.assertIn(line, pin)
        self.assertLess(pin.index(line), pin.index("//Claude Code"))
        self.assertEqual(pin.count("//Claude Code"), 1, pin)
        # Criteria 2 and 4 are open, so another slice may still be in flight.
        self.assertIn("in-progress", self.gh.labels)
        self.assertIn("kept in-progress: criteria 2,4 are open", out)
        self.assertEqual(self.herdr.closed, ["w1:t2"])
        self.assertFalse(self.wt.exists(), out)

    def test_a_bad_met_is_refused_before_any_merge(self):
        for met in ("5", "0", "1,x", ""):
            with self.subTest(met=met):
                rc, out = self.close(met=met)
                self.assertEqual(rc, 2, out)
                self.assertIn("--met", out)
                self.assert_nothing_happened(out)

    def test_a_failed_merge_is_reported_and_stops_what_depends_on_it(self):
        self.write(self.main, "src/a.txt", "the base changed the same line\n")
        self.commit(self.main, "conflicting base work")
        self.base_before = self.git(self.main, "rev-parse", "epic/x")
        rc, out = self.close("--tabs", "w9")
        self.assertEqual(rc, 1, out)
        self.assertIn("FAIL merge", out)
        self.assertEqual(self.git(self.main, "status", "--porcelain"), "", out)
        self.assert_nothing_happened(out)

    def test_a_rerun_after_a_failed_push_records_the_merge_once(self):
        # Run 1: origin is unreachable, so the push fails and the rest runs.
        hidden = self.origin.with_name("origin-away.git")
        self.origin.rename(hidden)
        rc, out = self.close("--tabs", "w9", "--push")
        self.assertEqual(rc, 1, out)
        self.assertIn("FAIL push", out)
        merge = self.git(self.main, "rev-parse", "epic/x")
        # Before the re-run another slice merges, so HEAD is not this merge.
        hidden.rename(self.origin)
        self.git(self.main, "checkout", "-q", "-b", "feat/10-y", self.base_before)
        self.write(self.main, "src/b.txt", "another slice\n")
        self.commit(self.main, "another slice")
        self.git(self.main, "checkout", "-q", "epic/x")
        self.git(self.main, "merge", "-q", "--no-ff", "-m", "Merge #10", "feat/10-y")
        rc, out = self.close("--push")
        self.assertEqual(rc, 0, out)
        self.assertIn(f"merged as {merge[:8]}", out)
        log = [line for line in self.gh.store.body(self.gh.pin).splitlines() if "merged into" in line]
        self.assertEqual(log, [f"- 2026-12-10 {self.slice_head[:8]}: merged into epic/x as"
                               f" {merge[:8]}, pushed; met 1,3 of 4."], out)
        posted = [c for c in self.gh.comments() if c == self.comment.read_text()]
        self.assertEqual(len(posted), 1, out)

    def test_a_fenced_block_under_acceptance_is_not_a_heading_or_a_box(self):
        self.gh.body = ("## Acceptance\n- [ ] one\n```python\n# a comment\n- [ ] in fence\n"
                        "```\n- [ ] two\n")
        rc, out = self.close(met="1")
        self.assertEqual(rc, 0, out)
        self.assertIn("- [x] one", self.gh.body)
        self.assertIn("- [ ] in fence", self.gh.body)
        self.assertIn("- [ ] two", self.gh.body)
        self.assertIn("in-progress", self.gh.labels)
        self.assertIn("kept in-progress: criteria 2 are open", out)

    def test_an_unexpected_error_in_a_step_is_its_fail_and_the_rest_still_run(self):
        self.gh.error = OSError
        self.gh.fail_on = lambda cmd: cmd[1:3] == ["issue", "comment"]
        rc, out = self.close("--tabs", "w9")
        self.assertEqual(rc, 1, out)
        self.assertIn("FAIL comment: OSError", out)
        self.assertIn("OK   pin:", out)
        self.assertEqual(self.herdr.closed, ["w1:t2"])
        self.assertFalse(self.wt.exists(), out)
        self.assertIn("left to do by hand or by a re-run: comment", out)

    def test_a_branch_already_in_the_base_without_a_merge_commit_is_recorded_at_its_tip(self):
        # A slice with no commits of its own: nothing to merge, no merge commit.
        self.git(self.wt, "reset", "-q", "--hard", self.base_before)
        self.slice_head = self.base_before
        self.log(self.approved(self.slice_head))
        rc, out = self.close("--push")
        self.assertEqual(rc, 0, out)
        self.assertIn("already in epic/x with no merge commit", out)
        self.assertEqual(self.git(self.main, "rev-parse", "epic/x"), self.base_before, out)
        self.assertIn(f"- 2026-12-10 {self.base_before[:8]}: merged into epic/x as"
                      f" {self.base_before[:8]}, pushed; met 1,3 of 4.",
                      self.gh.store.body(self.gh.pin))
        self.assertIn("- [x] one", self.gh.body)

    def test_no_push_without_push(self):
        rc, out = self.close()
        self.assertEqual(rc, 0, out)
        tip = self.git(self.main, "rev-parse", "epic/x")
        self.assertNotEqual(tip, self.base_before, out)
        self.assertEqual(self.git(self.origin, "rev-parse", "epic/x"), self.base_before, out)
        self.assertIn("OK   push: not pushed (no --push)", out)
        self.assertIn(f"as {tip[:8]}, NOT pushed; met 1,3 of 4.", self.gh.store.body(self.gh.pin))

    def test_a_rerun_after_a_fast_forward_does_not_name_a_later_slices_merge(self):
        # Slice A reaches the base by a fast-forward: no merge commit of its own.
        self.git(self.main, "merge", "-q", "--ff-only", "feat/9-x")
        rc, out = self.close()
        self.assertEqual(rc, 0, out)
        # Slice B forks after A's tip and merges with a merge commit.
        self.git(self.main, "checkout", "-q", "-b", "feat/10-y")
        self.write(self.main, "src/b.txt", "another slice\n")
        self.commit(self.main, "another slice")
        self.git(self.main, "checkout", "-q", "epic/x")
        self.git(self.main, "merge", "-q", "--no-ff", "-m", "Merge #10", "feat/10-y")
        rc, out = self.close()
        self.assertEqual(rc, 0, out)
        self.assertIn(f"recorded as its tip {self.slice_head[:8]}", out)
        log = [line for line in self.gh.store.body(self.gh.pin).splitlines() if "merged into" in line]
        self.assertEqual(log, [f"- 2026-12-10 {self.slice_head[:8]}: merged into epic/x as"
                               f" {self.slice_head[:8]}, NOT pushed; met 1,3 of 4."], out)

    def test_the_default_branch_is_refused_as_a_base(self):
        # origin/HEAD names the default branch; with none, it is main.
        self.git(self.main, "symbolic-ref", "refs/remotes/origin/HEAD",
                 "refs/remotes/origin/epic/x")
        rc, out = self.close()
        self.assertEqual(rc, 2, out)
        self.assertIn("default branch", out)
        self.assert_nothing_happened(out)
        self.git(self.main, "symbolic-ref", "--delete", "refs/remotes/origin/HEAD")
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = epic_slice.main(["close", "9", "--base", "main", "--branch", "feat/9-x",
                                  "--slug", "x", "--met", "1",
                                  "--comment-file", str(self.comment)])
        self.assertEqual(rc, 2, out.getvalue() + err.getvalue())
        self.assertIn("default branch", err.getvalue())
        self.assert_nothing_happened(out.getvalue())

    def test_an_origin_head_that_names_no_branch_of_origin_is_refused(self):
        # Neither names a branch the guard could compare --base with, so the
        # guard would not fire; refused rather than read as "main".
        ref = "refs/remotes/origin/HEAD"
        for setup in (lambda: self.git(self.main, "symbolic-ref", ref, "refs/heads/epic/x"),
                      lambda: self.git(self.main, "update-ref", "--no-deref", ref,
                                       self.base_before)):
            with self.subTest(setup=setup):
                self.git(self.main, "update-ref", "--no-deref", "-d", ref)
                setup()
                rc, out = self.close()
                self.assertEqual(rc, 2, out)
                self.assertIn("not a branch of origin", out)
                self.assert_nothing_happened(out)


if __name__ == "__main__":
    unittest.main()
