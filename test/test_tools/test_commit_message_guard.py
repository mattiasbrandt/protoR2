"""The commit message guard enforces the format in this repo only.

Runs the hook as Claude Code does: JSON on stdin, CLAUDE_PROJECT_DIR in the
environment, a deny decision on stdout or nothing.
"""

import importlib.util
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
HOOK = REPO / ".claude" / "hooks" / "commit_message_guard.py"
CONTRIBUTING = REPO / "CONTRIBUTING.md"
GOOD = 'docs(plan): record the decision'
BAD = 'claude: another repo convention'


def _git(*args, cwd):
    subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True)


def _init_repo(path: Path) -> None:
    path.mkdir(parents=True)
    _git("init", "-q", cwd=path)
    _git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "--allow-empty", "-m", "init", cwd=path)


class CommitMessageGuard(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        root = Path(self._tmp.name)
        self.project = root / "project"
        self.other = root / "other"
        self.worktree = root / "wt-1"
        _init_repo(self.project)
        _init_repo(self.other)
        _git("worktree", "add", "-q", str(self.worktree), cwd=self.project)

    def tearDown(self):
        self._tmp.cleanup()

    def decide(self, command, cwd=None, project_dir="project"):
        env = dict(os.environ)
        env.pop("CLAUDE_PROJECT_DIR", None)
        if project_dir:
            env["CLAUDE_PROJECT_DIR"] = str(self.project)
        payload = {"tool_name": "Bash", "tool_input": {"command": command},
                   "cwd": str(cwd or self.project)}
        r = subprocess.run([sys.executable, str(HOOK)], input=json.dumps(payload),
                           capture_output=True, text=True, env=env, check=True)
        if not r.stdout.strip():
            return "allow"
        return json.loads(r.stdout)["hookSpecificOutput"]["permissionDecision"]

    def reason(self, command):
        env = dict(os.environ, CLAUDE_PROJECT_DIR=str(self.project))
        payload = {"tool_name": "Bash", "tool_input": {"command": command},
                   "cwd": str(self.project)}
        r = subprocess.run([sys.executable, str(HOOK)], input=json.dumps(payload),
                           capture_output=True, text=True, env=env, check=True)
        return json.loads(r.stdout)["hookSpecificOutput"]["permissionDecisionReason"]

    # The refusal carries both tables, so nobody greps CONTRIBUTING.md (#592).
    def test_a_scope_refusal_names_the_scope_and_lists_the_tables(self):
        reason = self.reason('git commit -m "fix(tools): x"')
        self.assertIn("Scope 'tools' is not in CONTRIBUTING.md's scope table", reason)
        self.assertIn("Allowed scopes: drive|sbus|", reason)
        self.assertIn("Allowed types: feat|fix|", reason)

    def test_a_type_refusal_names_the_type(self):
        self.assertIn("Type 'feature' is not allowed", self.reason('git commit -m "feature(ci): x"'))

    # This repo: the format rule holds exactly as before.
    def test_project_commit_keeps_the_format_rule(self):
        self.assertEqual(self.decide(f'git commit -m "{GOOD}"'), "allow")
        self.assertEqual(self.decide(f'git commit -m "{BAD}"'), "deny")

    def test_project_worktree_keeps_the_format_rule(self):
        self.assertEqual(self.decide(f'cd {self.worktree} && git commit -m "{BAD}"'), "deny")
        self.assertEqual(self.decide(f'git commit -m "{BAD}"', cwd=self.worktree), "deny")

    def test_project_named_by_git_dash_c_keeps_the_format_rule(self):
        self.assertEqual(self.decide(f'git -C {self.project} commit -m "{BAD}"', cwd=self.other), "deny")

    def test_unparseable_message_is_still_denied_here(self):
        self.assertEqual(self.decide("git commit -F msg.txt"), "deny")

    # Another repo: its own convention passes.
    def test_other_repo_by_cd_is_not_held_to_this_format(self):
        self.assertEqual(self.decide(f'cd {self.other} && git commit -m "{BAD}"'), "allow")
        self.assertEqual(self.decide(f'(cd ../other; git commit -m "{BAD}")'), "allow")

    def test_a_cd_after_a_newline_counts(self):
        # A multi-line command (a heredoc, then `cd`) is commands split by
        # newlines; the cd was skipped and the commit judged in the wrong repo (#605).
        self.assertEqual(self.decide(f'echo x\ncd {self.other}\ngit commit -m "{BAD}"'), "allow")

    def test_other_repo_by_git_dash_c_is_not_held_to_this_format(self):
        self.assertEqual(self.decide(f'git -C {self.other} commit -m "{BAD}"'), "allow")
        self.assertEqual(self.decide(f'git -C ../other commit -m "{BAD}"'), "allow")

    def test_other_repo_as_session_cwd_is_not_held_to_this_format(self):
        self.assertEqual(self.decide(f'git commit -m "{BAD}"', cwd=self.other), "allow")

    def test_co_author_is_denied_in_every_repo(self):
        trailer = "Co-Authored-By: Someone <x@y>"
        self.assertEqual(self.decide(f'git -C {self.other} commit -m "{BAD}\n\n{trailer}"'), "deny")
        self.assertEqual(self.decide(f'git commit -m "{GOOD}\n\n{trailer}"'), "deny")

    # Anything the hook cannot resolve falls back to enforcing.
    def test_unresolved_target_keeps_the_format_rule(self):
        self.assertEqual(self.decide(f'cd $NO_SUCH_VAR_X/other && git commit -m "{BAD}"'), "deny")
        self.assertEqual(self.decide(f'git -C /no/such/dir commit -m "{BAD}"'), "deny")

    def test_without_a_project_dir_the_format_rule_applies_everywhere(self):
        self.assertEqual(self.decide(f'git -C {self.other} commit -m "{BAD}"', project_dir=None), "deny")

    def test_non_commit_commands_pass(self):
        self.assertEqual(self.decide("git status"), "allow")

    def test_short_cluster_ending_in_m_is_a_message(self):
        self.assertEqual(self.decide(f'git commit -qam "{GOOD}"'), "allow")
        self.assertEqual(self.decide(f'git commit -qam "{BAD}"'), "deny")

    def test_no_edit_needs_a_merge_in_progress(self):
        self.assertEqual(self.decide("git commit --no-edit"), "deny")
        _git("config", "user.email", "t@t", cwd=self.project)
        _git("config", "user.name", "t", cwd=self.project)
        side = self.project / "side.txt"
        mainf = self.project / "main.txt"
        side.write_text("side\n")
        _git("checkout", "-q", "-b", "side", cwd=self.project)
        _git("add", "side.txt", cwd=self.project)
        _git("commit", "-q", "-m", "side", cwd=self.project)
        _git("checkout", "-q", "-", cwd=self.project)
        mainf.write_text("main\n")
        _git("add", "main.txt", cwd=self.project)
        _git("commit", "-q", "-m", "main", cwd=self.project)
        subprocess.run(
            ["git", "merge", "--no-commit", "side"],
            cwd=self.project, check=True, capture_output=True,
        )
        self.assertEqual(self.decide("git commit --no-edit"), "allow")
        self.assertEqual(
            self.decide(f'git commit --no-edit -F {self.project / "message.txt"}'),
            "deny",
        )
        self.assertEqual(self.decide("git commit --no-edit -Fmessage.txt"), "deny")
        self.assertEqual(self.decide("git commit --no-edit -qF message.txt"), "deny")
        self.assertEqual(self.decide("git commit --no-edit -qFmessage.txt"), "deny")
        msg = self.project / ".git" / "MERGE_MSG"
        original = msg.read_text()
        msg.write_text(original + "\nCo-Authored-By: X <x@y>\n")
        self.assertEqual(self.decide("git commit --no-edit"), "deny")
        msg.write_text(original)
        self.assertEqual(self.decide("git commit --no-edit"), "allow")
        self.assertEqual(
            self.decide(f"git -C {self.project} commit --no-edit", cwd=self.other),
            "allow",
        )

    def test_no_edit_with_a_message_still_needs_a_merge(self):
        self.assertEqual(
            self.decide(f'git commit -m "{GOOD}" --no-edit'),
            "deny",
        )


class ScopesMatchContributing(unittest.TestCase):
    """The hook's scope list is a copy of CONTRIBUTING.md's table, so the two are compared."""

    def test_hook_scopes_equal_the_contributing_table(self):
        spec = importlib.util.spec_from_file_location("commit_message_guard", HOOK)
        hook = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(hook)
        text = CONTRIBUTING.read_text(encoding="utf-8")
        table = text.split("### Scopes", 1)[1].split("\n### ", 1)[0]
        documented = re.findall(r"^\| `([a-z0-9-]+)` \|", table, re.MULTILINE)
        self.assertTrue(documented, "no scope rows found under CONTRIBUTING.md ### Scopes")
        self.assertEqual(sorted(hook.ALLOWED_SCOPES.split("|")), sorted(documented))


if __name__ == "__main__":
    unittest.main()
