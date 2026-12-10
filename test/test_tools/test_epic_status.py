"""tools/epic_slice.py status: the epic's one evolving <!-- agent-status --> comment.

The comments are the in-memory fake behind slice_comments; posting a new one
(`gh issue comment`) goes through `epic_slice.run`, the tool's subprocess seam.
"""

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import epic_slice  # noqa: E402
from slice_comments_fake import FakeGitHub  # noqa: E402

MARKER = epic_slice.EPIC_STATUS_MARKER
SIGNED = "| slice | state |\n|---|---|\n| a | merged |\n\n//Claude Code Opus 5.5\n"


class Status(unittest.TestCase):
    def setUp(self):
        self.gh = FakeGitHub().install(self)
        self.gh.add(7, "someone else's comment")
        self.posted = []

        def run(cmd, *a, **kw):
            if cmd[:3] == ["gh", "issue", "comment"]:
                body = Path(cmd[cmd.index("--body-file") + 1]).read_text()
                self.posted.append(body)
                self.gh.add(int(cmd[3]), body)
                return "https://example.test/issues/7#issuecomment-1"
            raise AssertionError(f"unexpected call: {cmd}")

        patch = mock.patch.object(epic_slice, "run", run)
        patch.start()
        self.addCleanup(patch.stop)
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.file = Path(tmp.name) / "status.md"

    def status(self, text, rotate=False):
        self.file.write_text(text)
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = epic_slice.main(["status", "7", "--body-file", str(self.file),
                                  *(["--rotate"] if rotate else [])])
        return rc, out.getvalue() + err.getvalue()

    def test_with_none_it_posts_one_starting_with_the_marker(self):
        rc, out = self.status(SIGNED)
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.posted, [f"{MARKER}\n{SIGNED}"])
        self.assertIn("posted", out)

    def test_with_one_it_edits_it_and_reads_it_back(self):
        mine = self.gh.add(7, f"{MARKER}\nold frontier\n\n//Claude Code Opus 5.5\n")
        rc, out = self.status(f"{MARKER}\n{SIGNED}")
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.posted, [])
        self.assertEqual(self.gh.body(mine), f"{MARKER}\n{SIGNED}")
        self.assertIn("read it back", out)

    def test_the_same_text_is_left_alone(self):
        self.gh.add(7, f"{MARKER}\n{SIGNED}")
        rc, out = self.status(SIGNED)
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.gh.patches, [])
        self.assertIn("left as is", out)

    def test_an_edit_the_read_back_does_not_show_fails(self):
        self.gh.add(7, f"{MARKER}\nold\n\n//Claude Code Opus 5.5\n")
        self.gh.drop_patches = True
        rc, out = self.status(SIGNED)
        self.assertEqual(rc, 1, out)
        self.assertIn("unconfirmed", out)

    def test_rotate_keeps_the_old_body_as_history_and_the_live_comment_stays_unique(self):
        old = f"{MARKER}\nlong frontier\n\n//Claude Code Opus 5.5\n"
        live = self.gh.add(7, old)
        rc, out = self.status(f"{MARKER}\n{SIGNED}", rotate=True)
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.posted, [old.replace(MARKER, epic_slice.EPIC_HISTORY_MARKER, 1)])
        self.assertFalse(self.posted[0].startswith(MARKER))
        self.assertEqual(self.gh.body(live), f"{MARKER}\n{SIGNED}")
        # The next update still finds the one live comment and edits it.
        nxt = f"{MARKER}\nnext frontier\n\n//Claude Code Opus 5.5\n"
        rc, out = self.status(nxt)
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.gh.body(live), nxt)
        self.assertEqual(len(self.posted), 1)

    def test_a_failed_history_post_leaves_the_live_comment_as_it_was(self):
        old = f"{MARKER}\nlong frontier\n\n//Claude Code Opus 5.5\n"
        live = self.gh.add(7, old)

        def failing(cmd, *a, **kw):
            raise epic_slice.StepFailed("gh issue comment exited 1\nHTTP 502")

        with mock.patch.object(epic_slice, "run", failing):
            rc, out = self.status(SIGNED, rotate=True)
        self.assertEqual(rc, 1, out)
        self.assertEqual(self.gh.body(live), old)
        self.assertEqual(self.gh.patches, [])

    def test_the_size_refusal_names_rotate(self):
        rc, out = self.status("x" * (epic_slice.STATUS_SIZE_BYTES + 1) + "\n//sig\n")
        self.assertEqual(rc, 2, out)
        self.assertIn("--rotate", out)

    def test_refused_with_nothing_written(self):
        cases = {
            "unsigned": ("no signature here\n", None),
            "several": (SIGNED, lambda: [self.gh.add(7, f"{MARKER}\na\n"), self.gh.add(7, f"{MARKER}\nb\n")]),
            "too big": ("x" * (epic_slice.STATUS_SIZE_BYTES + 1) + "\n//sig\n", None),
        }
        for name, (text, arrange) in cases.items():
            with self.subTest(name):
                if arrange:
                    arrange()
                rc, out = self.status(text)
                self.assertEqual(rc, 2, out)
                self.assertIn("nothing was written", out)
                self.assertEqual(self.posted, [])
                self.assertEqual(self.gh.patches, [])


if __name__ == "__main__":
    unittest.main()
