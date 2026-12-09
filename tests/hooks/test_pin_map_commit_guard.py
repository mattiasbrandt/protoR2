#!/usr/bin/env python3
"""pin_map_commit_guard.py: a commit carrying docs/pin_map.md or
include/config.h runs the pin drift checks first, and is denied when they fail
or cannot run (#605 fix 13).

Each case runs the real hook against a throwaway git repository whose
Makefile stands in for the two drift targets, so the make call, the staged
file list and the deny payload are the real ones.
"""

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HOOK = Path(__file__).resolve().parents[2] / ".claude" / "hooks" / "pin_map_commit_guard.py"

# check-pin-drift fails while a file named DRIFT exists in the repo.
MAKEFILE = (
    "check-pin-drift:\n"
    "\t@if [ -f DRIFT ]; then echo 'GPIO 5 in config.h is not in pin_map.md'; exit 1; fi\n"
    "check-board-label-drift:\n"
    "\t@echo 'Board label check passed'\n"
)


def git(repo, *args):
    subprocess.run(["git", *args], cwd=repo, check=True, capture_output=True, text=True)


class PinMapCommitGuard(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self._tmp.name)
        git(self.repo, "init", "-q")
        git(self.repo, "config", "user.email", "t@example.invalid")
        git(self.repo, "config", "user.name", "t")
        (self.repo / "Makefile").write_text(MAKEFILE)
        (self.repo / "docs").mkdir()
        (self.repo / "include").mkdir()
        (self.repo / "docs" / "pin_map.md").write_text("pins\n")
        (self.repo / "include" / "config.h").write_text("#define PIN 4\n")
        (self.repo / "README.md").write_text("readme\n")
        git(self.repo, "add", ".")
        git(self.repo, "commit", "-q", "-m", "base")

    def tearDown(self):
        self._tmp.cleanup()

    def decide(self, command, cwd=None):
        env = dict(os.environ, CLAUDE_PROJECT_DIR=str(self.repo))
        payload = {"tool_name": "Bash", "tool_input": {"command": command},
                   "cwd": str(cwd or self.repo)}
        proc = subprocess.run([sys.executable, str(HOOK)], input=json.dumps(payload), text=True,
                              capture_output=True, env=env, check=False)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        return json.loads(proc.stdout)["hookSpecificOutput"] if proc.stdout.strip() else None

    def edit(self, path, text="changed\n"):
        (self.repo / path).write_text(text)

    def test_a_staged_pin_map_with_drift_is_denied_with_the_checks_output(self):
        self.edit("docs/pin_map.md")
        git(self.repo, "add", "docs/pin_map.md")
        (self.repo / "DRIFT").write_text("")
        out = self.decide('git commit -m "fix(hw): move a pin"')
        self.assertEqual(out["permissionDecision"], "deny")
        self.assertIn("GPIO 5 in config.h is not in pin_map.md", out["permissionDecisionReason"])

    def test_a_staged_config_h_with_clean_checks_is_allowed(self):
        self.edit("include/config.h")
        git(self.repo, "add", "include/config.h")
        self.assertIsNone(self.decide('git commit -m "fix(hw): move a pin"'))

    def test_a_commit_without_either_file_does_not_run_the_checks(self):
        self.edit("README.md")
        git(self.repo, "add", "README.md")
        (self.repo / "DRIFT").write_text("")
        self.assertIsNone(self.decide('git commit -m "docs(plan): words"'))

    def test_a_pin_map_added_in_the_same_command_is_checked(self):
        # The hook runs before the whole Bash call, so the index does not
        # hold the file yet: the form the briefs teach (explicit add, then
        # commit) must still be caught.
        self.edit("docs/pin_map.md")
        (self.repo / "DRIFT").write_text("")
        out = self.decide('git add docs/pin_map.md && git commit -m "fix(hw): move a pin"')
        self.assertEqual(out["permissionDecision"], "deny")

    def test_a_message_containing_dash_a_with_an_unstaged_pin_edit_is_not_denied(self):
        # ` -a ` inside the message is words, not `commit -a`: the unstaged
        # pin map edit is not in this commit (#605 review of PR #608, 4).
        self.edit("docs/pin_map.md")
        (self.repo / "DRIFT").write_text("")
        self.edit("README.md")
        git(self.repo, "add", "README.md")
        self.assertIsNone(self.decide('git commit -m "docs(plan): say what -a stages"'))

    def test_a_git_add_between_two_commits_on_one_line_is_counted(self):
        # The second commit is not checked on its own, so what the `git add`
        # before it stages counts here.
        self.edit("docs/pin_map.md")
        (self.repo / "DRIFT").write_text("")
        self.edit("README.md")
        git(self.repo, "add", "README.md")
        out = self.decide('git commit -m "docs(plan): a" && git add -A && git commit -m "fix(hw): b"')
        self.assertEqual(out["permissionDecision"], "deny")

    def test_an_unresolved_directory_denies_only_when_a_pin_path_may_be_in_it(self):
        self.edit("README.md")
        git(self.repo, "add", "README.md")
        self.assertIsNone(self.decide('cd "$NO_SUCH_VAR_605" && git commit -m "docs(plan): x"'))
        self.edit("docs/pin_map.md")
        git(self.repo, "add", "docs/pin_map.md")
        out = self.decide('cd "$NO_SUCH_VAR_605" && git commit -m "fix(hw): x"')
        self.assertEqual(out["permissionDecision"], "deny")

    def test_an_unresolved_directory_with_a_git_add_before_the_commit_is_denied(self):
        # The index the add fills cannot be read: the directory is unknown,
        # and the session's own index does not hold the edit yet.
        self.edit("docs/pin_map.md")
        out = self.decide('cd "$NO_SUCH_VAR_605" && git add -A && git commit -m "fix(hw): x"')
        self.assertEqual(out["permissionDecision"], "deny")
        self.assertIn("Commit from a literal path", out["permissionDecisionReason"])

    def test_an_unresolved_directory_passes_outside_a_repo_and_denies_a_git_failure(self):
        cmd = 'cd "$NO_SUCH_VAR_605" && git commit -m "docs(plan): x"'
        with tempfile.TemporaryDirectory() as outside:
            self.assertIsNone(self.decide(cmd, cwd=outside))
        # Inside a repository, a git that fails (here, an unreadable index)
        # is not "nothing staged": it denies with git's error line (review N2).
        (self.repo / ".git" / "index").write_bytes(b"not an index")
        out = self.decide(cmd)
        self.assertEqual(out["permissionDecision"], "deny")
        self.assertIn("index", out["permissionDecisionReason"])

    def test_checks_that_cannot_run_deny_with_the_error(self):
        (self.repo / "Makefile").write_text("other:\n\t@true\n")
        self.edit("docs/pin_map.md")
        git(self.repo, "add", "docs/pin_map.md")
        out = self.decide('git commit -m "fix(hw): move a pin"')
        self.assertEqual(out["permissionDecision"], "deny")
        self.assertIn("check-pin-drift", out["permissionDecisionReason"])


if __name__ == "__main__":
    unittest.main()
