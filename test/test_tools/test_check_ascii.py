"""The ASCII check on added lines (tools/check_ascii.py, #594).

Drives real git: the check is only as good as its reading of the diff
against the merge base, so a stubbed diff would prove nothing.
"""

import contextlib
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import check_ascii  # noqa: E402

EM_DASH = "\u2014"  # the character itself, as #586 shipped it in a log string


class AddedLines(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self.tmp.name)
        self.git("init", "-q", "-b", "main")
        (self.repo / "src").mkdir()
        # A non-ASCII line already on the base: not this branch's to answer for.
        self.write("src/a.cpp", f'// old {EM_DASH} comment\nint a = 1;\n')
        self.git("add", "src/a.cpp")
        self.git("commit", "-qm", "base")
        self.git("checkout", "-qb", "work")

    def tearDown(self):
        self.tmp.cleanup()

    def git(self, *args):
        subprocess.run(["git", "-c", "user.email=t@example.invalid", "-c", "user.name=t", *args],
                       cwd=self.repo, check=True, capture_output=True)

    def write(self, rel, text):
        (self.repo / rel).write_text(text, encoding="utf-8")

    def append_and_commit(self, line):
        with (self.repo / "src/a.cpp").open("a", encoding="utf-8") as fh:
            fh.write(line + "\n")
        self.git("commit", "-qam", "work")

    def run_check(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = check_ascii.main(["--base", "main", "--repo", str(self.repo)])
        return code, out.getvalue()

    def test_a_literal_em_dash_on_an_added_line_fails(self):
        self.append_and_commit(f'PA_LOG_INFO("dome {EM_DASH} ready");')
        code, out = self.run_check()
        self.assertEqual(code, 1, out)
        self.assertIn("src/a.cpp:3", out)
        self.assertIn("U+2014", out)

    def test_an_escaped_em_dash_passes(self):
        self.append_and_commit(r'PA_LOG_INFO("dome \u2014 ready");')
        code, out = self.run_check()
        self.assertEqual(code, 0, out)

    def test_an_existing_line_that_was_not_added_passes(self):
        self.append_and_commit("int b = 2;")
        code, out = self.run_check()
        self.assertEqual(code, 0, out)

    def test_untracked_binary_and_non_regular_files_are_skipped_and_named(self):
        # git skips a tracked binary ("Binary files differ"); an untracked one
        # must not be read line by line either, and a broken symlink must not
        # crash the read. Both are named, never dropped silently.
        (self.repo / "src/blob.bin").write_bytes(b"\xff\x00\xfe")
        (self.repo / "src/dangling").symlink_to(self.repo / "nowhere")
        code, out = self.run_check()
        self.assertEqual(code, 0, out)
        self.assertNotIn("0xFF", out)
        self.assertIn("src/blob.bin", out)
        self.assertIn("src/dangling", out)


if __name__ == "__main__":
    unittest.main()
