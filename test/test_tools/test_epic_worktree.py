"""Pinned behavior for the epic worktree setup tool.

The tool exists because `gh issue develop` branches from the REMOTE ref while an
epic's integration branch advances locally, so every worktree it makes starts at
the wrong commit. Two things must not regress: the verdict has to fail on a
mismatch rather than warn about it, and the unpushed gap has to be reported on
every run so the divergence stays visible instead of becoming background noise.

Run via `make test-tools` or `python3 -m unittest discover -s test/test_tools`.
"""

import contextlib
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import epic_worktree  # noqa: E402


class Verdict(unittest.TestCase):
    def test_matching_head_passes(self):
        ok, line = epic_worktree.verdict("a" * 40, "a" * 40)
        self.assertTrue(ok)
        self.assertIn("OK", line)

    def test_mismatched_head_fails_rather_than_warns(self):
        ok, line = epic_worktree.verdict("a" * 40, "b" * 40)
        self.assertFalse(ok)
        self.assertIn("FAIL", line)
        # Both shas belong in the line: the reader has to see which is which.
        self.assertIn("aaaaaaaa", line)
        self.assertIn("bbbbbbbb", line)


class DivergenceNote(unittest.TestCase):
    def test_behind_says_how_far_and_why_it_matters(self):
        note = epic_worktree.divergence_note("epic/x", 2)
        self.assertIn("2 commits behind", note)

    def test_one_commit_is_singular(self):
        self.assertIn("1 commit behind", epic_worktree.divergence_note("epic/x", 1))

    def test_level_says_gh_would_have_been_right(self):
        note = epic_worktree.divergence_note("epic/x", 0)
        self.assertIn("level", note)

    def test_absent_remote_is_reported_not_crashed_on(self):
        self.assertIn("no epic/x", epic_worktree.divergence_note("epic/x", None))


class CountAheadAgainstRealGit(unittest.TestCase):
    """The count is the evidence the note is built from, so drive real git."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self.tmp.name)
        run = lambda *a: subprocess.run(a, cwd=self.repo, check=True, capture_output=True)
        run("git", "init", "-q", "-b", "main")
        run("git", "config", "user.email", "t@example.invalid")
        run("git", "config", "user.name", "t")
        (self.repo / "f").write_text("1\n")
        run("git", "add", "f")
        run("git", "commit", "-qm", "one")
        # Stand in for the remote-tracking ref without needing a remote.
        run("git", "branch", "origin/main")
        (self.repo / "f").write_text("2\n")
        run("git", "commit", "-qam", "two")

    def tearDown(self):
        self.tmp.cleanup()

    def test_counts_the_commits_the_remote_lacks(self):
        self.assertEqual(
            epic_worktree.count_ahead("main", "origin/main", cwd=self.repo), 1
        )

    def test_missing_ref_returns_none_rather_than_raising(self):
        self.assertIsNone(
            epic_worktree.count_ahead("main", "origin/nope", cwd=self.repo)
        )


class SyncBaseAgainstRealGit(unittest.TestCase):
    """origin ahead of the local base: a real remote, a real second pusher."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        top = Path(self.tmp.name)
        self.origin, self.mine, self.theirs = top / "origin.git", top / "mine", top / "theirs"
        self.git(top, "init", "-q", "--bare", "-b", "epic/x", str(self.origin))
        self.git(top, "clone", "-q", str(self.origin), str(self.mine))
        self.commit(self.mine, "one")
        self.git(self.mine, "push", "-q", "origin", "epic/x")
        self.git(top, "clone", "-q", str(self.origin), str(self.theirs))

    def tearDown(self):
        self.tmp.cleanup()

    def git(self, cwd, *args):
        return subprocess.run(["git", "-c", "user.email=t@example.invalid", "-c", "user.name=t", *args],
                              cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()

    def commit(self, repo, name):
        (repo / name).write_text(name)
        self.git(repo, "add", name)
        self.git(repo, "commit", "-qm", name)

    def push_from_another_session(self):
        self.commit(self.theirs, "theirs")
        self.git(self.theirs, "push", "-q", "origin", "epic/x")
        return self.git(self.theirs, "rev-parse", "HEAD")

    def test_a_clean_checkout_is_fast_forwarded_to_the_remote_tip(self):
        tip = self.push_from_another_session()
        ok, line = epic_worktree.sync_base("epic/x", cwd=self.mine)
        self.assertTrue(ok, line)
        self.assertIn("fast-forwarded epic/x by 1 commit", line)
        self.assertEqual(self.git(self.mine, "rev-parse", "epic/x"), tip)

    def test_a_dirty_checkout_is_refused_with_the_command(self):
        before = self.git(self.mine, "rev-parse", "epic/x")
        self.push_from_another_session()
        (self.mine / "one").write_text("edited")
        ok, line = epic_worktree.sync_base("epic/x", cwd=self.mine)
        self.assertFalse(ok)
        self.assertIn("merge --ff-only origin/epic/x", line)
        self.assertEqual(self.git(self.mine, "rev-parse", "epic/x"), before)

    def test_a_base_checked_out_nowhere_moves_by_ref(self):
        tip = self.push_from_another_session()
        self.git(self.mine, "checkout", "-q", "--detach")
        ok, line = epic_worktree.sync_base("epic/x", cwd=self.mine)
        self.assertTrue(ok, line)
        self.assertIn("checked out nowhere", line)
        self.assertEqual(self.git(self.mine, "rev-parse", "epic/x"), tip)

    def test_diverged_is_refused(self):
        self.push_from_another_session()
        self.commit(self.mine, "mine")
        ok, line = epic_worktree.sync_base("epic/x", cwd=self.mine)
        self.assertFalse(ok)
        self.assertIn("diverged (1 local-only, 1 remote-only", line)

    def test_level_or_local_ahead_changes_nothing(self):
        self.commit(self.mine, "mine")
        before = self.git(self.mine, "rev-parse", "epic/x")
        ok, line = epic_worktree.sync_base("epic/x", cwd=self.mine)
        self.assertTrue(ok, line)
        self.assertEqual(self.git(self.mine, "rev-parse", "epic/x"), before)

    def test_dry_run_moves_nothing(self):
        before = self.git(self.mine, "rev-parse", "epic/x")
        self.push_from_another_session()
        ok, line = epic_worktree.sync_base("epic/x", cwd=self.mine, dry_run=True)
        self.assertTrue(ok, line)
        self.assertIn("dry run", line)
        self.assertEqual(self.git(self.mine, "rev-parse", "epic/x"), before)

    def test_a_base_origin_does_not_have_stops_before_anything_is_created(self):
        # gh issue develop --base fails server-side on such a base, after the
        # tool used to print "using the local tip".
        self.git(self.mine, "branch", "epic/unpushed")
        with self.assertRaises(epic_worktree.BaseNotOnOrigin) as caught:
            epic_worktree.sync_base("epic/unpushed", cwd=self.mine)
        self.assertIn("push epic/unpushed first", str(caught.exception))

        calls = []
        real_run = epic_worktree.run

        def watched(cmd, *a, **kw):
            calls.append(cmd)
            if cmd[0] == "gh":
                raise AssertionError("gh reached past the refusal")
            return real_run(cmd, *a, **kw)

        here = os.getcwd()
        os.chdir(self.mine)
        epic_worktree.run = watched
        try:
            for extra in (["--dry-run"], []):
                err = io.StringIO()
                with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
                    code = epic_worktree.main(["9", "--base", "epic/unpushed", "--name", "feat/9-x",
                                               "--path", "../wt-9", *extra])
                self.assertEqual(code, 2, extra)
                self.assertEqual(err.getvalue().count("\n"), 1, err.getvalue())
                self.assertIn("push epic/unpushed first", err.getvalue())
        finally:
            epic_worktree.run = real_run
            os.chdir(here)
        self.assertFalse(any(c[:2] == ["git", "worktree"] and "add" in c for c in calls), calls)
        self.assertFalse((self.mine.parent / "wt-9").exists())


class Cli(unittest.TestCase):
    def test_create_requires_a_branch_name(self):
        self.assertEqual(epic_worktree.main(["338", "--base", "epic/x"]), 1)

    def test_push_is_the_default(self):
        args = epic_worktree.build_parser().parse_args(
            ["338", "--base", "epic/x", "--name", "feat/338-x"]
        )
        self.assertTrue(args.push)

    def test_default_path_follows_the_wt_convention(self):
        self.assertEqual(epic_worktree.default_path(338), "../wt-338")


class CopyLocalFiles(unittest.TestCase):
    """src/secrets.h and user.mk are gitignored, so a new worktree lacks them."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.root, self.wt = base / "primary", base / "wt"
        for d in (self.root, self.wt):
            (d / "src").mkdir(parents=True)
            subprocess.run(["git", "init", "-q"], cwd=d, check=True)
            (d / ".gitignore").write_text("src/secrets.h\nuser.mk\n")

    def tearDown(self):
        self.tmp.cleanup()

    def test_both_files_are_copied_and_stay_ignored(self):
        (self.root / "src" / "secrets.h").write_text("#define BENCH_SSID \"x\"\n")
        (self.root / "user.mk").write_text("OTA_IP=10.0.0.9\n")
        line = epic_worktree.copy_local_files(self.root, self.wt)
        self.assertIn("src/secrets.h", line)
        self.assertIn("user.mk", line)
        self.assertEqual((self.wt / "user.mk").read_text(), "OTA_IP=10.0.0.9\n")
        status = subprocess.run(
            ["git", "status", "--porcelain"], cwd=self.wt, capture_output=True, text=True
        ).stdout
        self.assertNotIn("secrets.h", status)
        self.assertNotIn("user.mk", status)

    def test_a_primary_without_them_copies_nothing_and_says_so(self):
        line = epic_worktree.copy_local_files(self.root, self.wt)
        self.assertIn("src/secrets.h MISSING", line)
        self.assertIn("WARNING", line)
        self.assertFalse((self.wt / "user.mk").exists())

    def test_an_existing_file_in_the_worktree_is_not_overwritten(self):
        (self.root / "user.mk").write_text("primary\n")
        (self.wt / "user.mk").write_text("mine\n")
        epic_worktree.copy_local_files(self.root, self.wt)
        self.assertEqual((self.wt / "user.mk").read_text(), "mine\n")

    def test_a_file_git_would_not_ignore_is_noted_and_the_other_still_copied(self):
        (self.wt / ".gitignore").write_text("src/secrets.h\n")
        (self.root / "src" / "secrets.h").write_text("#define BENCH_SSID \"x\"\n")
        (self.root / "user.mk").write_text("x\n")
        line = epic_worktree.copy_local_files(self.root, self.wt)
        self.assertIn("user.mk NOT copied (not gitignored", line)
        self.assertFalse((self.wt / "user.mk").exists())
        self.assertIn("src/secrets.h copied", line)
        self.assertTrue((self.wt / "src" / "secrets.h").exists())

    def test_a_secrets_h_git_would_not_ignore_is_noted_and_warned_about(self):
        # The primary has it, so the warning must not say it is missing there.
        (self.wt / ".gitignore").write_text("user.mk\n")
        (self.root / "src" / "secrets.h").write_text("#define BENCH_SSID \"x\"\n")
        line = epic_worktree.copy_local_files(self.root, self.wt)
        self.assertIn("src/secrets.h NOT copied (not gitignored", line)
        self.assertIn("WARNING: the new worktree has no src/secrets.h", line)
        self.assertNotIn("neither", line)
        self.assertFalse((self.wt / "src" / "secrets.h").exists())

    def test_a_check_ignore_that_fails_outright_stops_the_step(self):
        # Not a repository: check-ignore exits 128, which is not "not ignored".
        shutil.rmtree(self.wt / ".git")
        (self.root / "user.mk").write_text("x\n")
        with self.assertRaises(epic_worktree.StepFailed) as raised:
            epic_worktree.copy_local_files(self.root, self.wt)
        self.assertIn("exit 128", str(raised.exception))
        self.assertFalse((self.wt / "user.mk").exists())



class PrimaryRootFromALinkedWorktree(unittest.TestCase):
    """create() runs from whichever worktree the coordinator stands in. From a
    linked worktree, the files come from the primary checkout, not from it."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.primary = base / "primary"
        (self.primary / "src").mkdir(parents=True)
        git = lambda *a, cwd=self.primary: subprocess.run(
            ["git", *a], cwd=cwd, check=True, capture_output=True)
        git("init", "-q")
        (self.primary / ".gitignore").write_text("src/secrets.h\nuser.mk\n")
        git("add", ".gitignore")
        git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "init")
        (self.primary / "src" / "secrets.h").write_text("#define BENCH_SSID \"x\"\n")
        (self.primary / "user.mk").write_text("OTA_IP=10.0.0.9\n")
        # The worktree the coordinator stands in, which lacks both files,
        # and the new one being created.
        self.here, self.new = base / "wt-here", base / "wt-new"
        git("worktree", "add", "-q", "--detach", str(self.here))
        git("worktree", "add", "-q", "--detach", str(self.new))

    def tearDown(self):
        self.tmp.cleanup()

    def test_the_primary_is_resolved_not_the_current_worktree(self):
        self.assertEqual(epic_worktree.primary_root(self.here).resolve(),
                         self.primary.resolve())

    def test_files_reach_the_new_worktree_from_the_primary(self):
        line = epic_worktree.copy_local_files(epic_worktree.primary_root(self.here), self.new)
        self.assertNotIn("MISSING", line)
        self.assertEqual((self.new / "user.mk").read_text(), "OTA_IP=10.0.0.9\n")
        self.assertTrue((self.new / "src" / "secrets.h").is_file())


class NoPrimaryCheckout(unittest.TestCase):
    """A --separate-git-dir clone: the common git dir is not a checkout's
    `.git`, so there is no primary to copy from. That costs the copy, never
    the worktree (#595 rework 6)."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.checkout, self.new = base / "checkout", base / "wt-new"
        git = lambda *a, cwd=base: subprocess.run(
            ["git", *a], cwd=cwd, check=True, capture_output=True)
        git("init", "-q", "--separate-git-dir", str(base / "store"), str(self.checkout))
        (self.checkout / ".gitignore").write_text("src/secrets.h\nuser.mk\n")
        (self.checkout / "user.mk").write_text("OTA_IP=10.0.0.9\n")
        git("add", ".gitignore", cwd=self.checkout)
        git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "init",
            cwd=self.checkout)
        git("worktree", "add", "-q", "--detach", str(self.new), cwd=self.checkout)

    def tearDown(self):
        self.tmp.cleanup()

    def test_there_is_no_primary_and_that_is_not_a_failure(self):
        self.assertIsNone(epic_worktree.primary_root(self.checkout))

    def test_the_copy_says_so_and_warns_without_raising(self):
        line = epic_worktree.copy_local_files(epic_worktree.primary_root(self.checkout), self.new)
        self.assertIn("src/secrets.h NOT copied (no primary checkout found)", line)
        self.assertIn("user.mk NOT copied (no primary checkout found)", line)
        self.assertIn("WARNING: the new worktree has no src/secrets.h", line)
        self.assertFalse((self.new / "user.mk").exists())


if __name__ == "__main__":
    unittest.main()
