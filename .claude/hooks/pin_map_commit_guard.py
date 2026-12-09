#!/usr/bin/env python3
"""PreToolUse hook: a commit carrying the pin map runs its drift checks first.

When a `git commit` in this project would carry docs/pin_map.md or
include/config.h, this runs `make check-pin-drift check-board-label-drift` in
the commit's worktree and denies the commit when they fail (#605 fix 13). The
two files are each other's truth (AGENTS.md, docs/pin_map.md), and a commit that
moves one without the other otherwise reaches the gate or CI first.

Which files the commit carries: the index, from `git diff --cached
--name-only` in the directory the commit runs in. The hook runs before the
whole Bash call, though, so `git add docs/pin_map.md && git commit -m ...` -
the explicit per-file add the slice workflow teaches - has not staged anything
yet when it looks. So when the command also stages (a `git add` anywhere in the
line, `commit -a`/`--all`, or either path named in the command), the files
that differ from HEAD in the working tree count too. The commit's message is
words, not options: `-a` or a pin path inside it stages nothing, so every
`-m`/`--message` text is blanked before the rest of the command line is read.
The rest is read whole, not cut at the next command: a second `git commit`
later in the line (`... && git commit -am ...`) is not checked on its own, so
what it stages has to count here. Both drift tools read the working
tree, not the index, so that is also what they check.

A failure of the make call is never swallowed: a drift failure denies with the
checks' own output, and a make that cannot run (no such target, no make, a
timeout) denies with that error. A commit whose directory cannot be worked out
(a `cd $VAR`) is denied when the command also stages files (a `git add`,
`commit -a`, as above: the index they fill cannot be read), names a pin path,
the session directory's index holds one, or git fails there for any reason but
"not a git repository"; otherwise it passes. A commit that
provably lands in another repository is left alone, the rule
commit_message_guard.py applies to the commit format.

Every subprocess has a timeout, and their worst case sits under the 60 s
.claude/settings.json gives this hook, since a hook that times out does not
block and the commit would go through unchecked: two 5 s git calls in
commit_message_guard._targets_other_repo(), at most three 5 s git calls here
(GIT_TIMEOUT_S) and the 25 s make (MAKE_TIMEOUT_S), 50 s in all. A timeout
here denies; one in _targets_other_repo() only means the commit is checked as
this repository's.
"""

import json
import os
import re
import subprocess
import sys
from pathlib import Path

# The sibling hook owns the parsing of a git commit command: where it runs and
# which repository it lands in. Run as a hook this directory is already on
# sys.path; imported from elsewhere (a test) it is not.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from commit_message_guard import (  # noqa: E402
    COMMIT_CMD_PATTERN,
    HEREDOC_MSG_PATTERN,
    MESSAGE_ARG_PATTERN,
    _git_args_and_cwd,
    _targets_other_repo,
)

PIN_FILES = ("docs/pin_map.md", "include/config.h")
CHECKS = ("check-pin-drift", "check-board-label-drift")
# The two checks take about 1.5 s. The sum with the git calls is in the
# docstring: keep it under settings.json's 60 s for this hook.
MAKE_TIMEOUT_S = 25
GIT_TIMEOUT_S = 5
# A `git add` earlier in the same command line.
GIT_ADD_PATTERN = re.compile(r"(^|[;&|(]\s*|\s)git(\s+-\S+(\s+\S+)?)*\s+add(\s|$)")
# The option that carries a message, at the start of a message match.
MESSAGE_OPTION_PATTERN = re.compile(r"\s*(--message|-[A-Za-z]*m)")
# commit -a / --all, alone or in a short cluster (-am, -qam).
COMMIT_ALL_PATTERN = re.compile(r"(?:^|\s)(?:--all|-[A-Za-z]*a[A-Za-z]*)(?=\s|$|=|[\"'])")
OUTPUT_TAIL_LINES = 20


def _deny(reason: str) -> None:
    print(json.dumps({
        "hookSpecificOutput": {
            "hookEventName": "PreToolUse",
            "permissionDecision": "deny",
            "permissionDecisionReason": reason,
        }
    }))


class GitError(Exception):
    """A git call this hook needs failed."""


def _git(git_args: list[str], cwd: str, *args: str) -> str:
    try:
        # LC_ALL=C: _unresolved_may_carry_pins() matches git's "not a git
        # repository", which a translated locale would reword (review L2).
        proc = subprocess.run(["git", *git_args, *args], cwd=cwd, capture_output=True,
                              text=True, timeout=GIT_TIMEOUT_S, env=dict(os.environ, LC_ALL="C"))
    except (OSError, subprocess.SubprocessError) as err:
        raise GitError(f"git {' '.join(args)}: {err}") from err
    if proc.returncode != 0:
        # The first line: outside a repository git answers a usage error with
        # its whole option list.
        first = ((proc.stderr or proc.stdout).strip().splitlines() or [""])[0]
        raise GitError(f"git {' '.join(args)} in {cwd} exited {proc.returncode}: {first}")
    return proc.stdout


def _after_commit(cmd: str, commit: re.Match) -> str:
    """The command line after `git commit`, every message text blanked. The
    option that carries a message stays, so `-am` still reads as `-a`, and
    `git commit -m "msg" -a`, which git accepts, still counts."""
    rest = cmd[commit.end():]
    for pattern in (HEREDOC_MSG_PATTERN, MESSAGE_ARG_PATTERN):
        rest = pattern.sub(lambda m: f" {MESSAGE_OPTION_PATTERN.match(m.group(0))[1]} ''", rest)
    return rest


def _stages_in_command(cmd: str, commit: re.Match) -> bool:
    """True when this command line can stage files before its commit runs."""
    before = cmd[: commit.start()]
    after = _after_commit(cmd, commit)
    # A `git add` after this commit stages for a later one on the same line,
    # which is not checked on its own.
    if GIT_ADD_PATTERN.search(before) or GIT_ADD_PATTERN.search(after):
        return True
    if COMMIT_ALL_PATTERN.search(after):
        return True
    return any(path in before or path in after for path in PIN_FILES)


def _pin_files_in_commit(cmd: str, commit: re.Match, git_args: list[str], cwd: str) -> list[str]:
    names = set(_git(git_args, cwd, "diff", "--cached", "--name-only").splitlines())
    if _stages_in_command(cmd, commit):
        names |= set(_git(git_args, cwd, "diff", "HEAD", "--name-only").splitlines())
    return [path for path in PIN_FILES if path in names]


def _unresolved_may_carry_pins(cmd: str, session_cwd: str) -> bool:
    """For a commit whose directory cannot be resolved: does the command name
    a pin path, or does the session directory's index hold one? Otherwise it
    passes, as commit_message_guard.py lets such a commit through (#605
    review F5). A session directory outside any repository has no index to
    hold one; any other git failure is not "nothing staged" and raises
    GitError (review N2). Asked with rev-parse first, because outside a
    repository `git diff --cached` answers with a usage error instead."""
    if any(path in cmd for path in PIN_FILES):
        return True
    try:
        _git([], session_cwd, "rev-parse", "--git-dir")
    except GitError as err:
        if "not a git repository" in str(err):
            return False
        raise
    staged = _git([], session_cwd, "diff", "--cached", "--name-only").splitlines()
    return any(path in staged for path in PIN_FILES)


def _tail(text: str) -> str:
    return "\n".join(text.strip().splitlines()[-OUTPUT_TAIL_LINES:])


def main() -> int:
    try:
        data = json.load(sys.stdin)
    except json.JSONDecodeError:
        return 0
    if data.get("tool_name") != "Bash":
        return 0
    cmd = str(data.get("tool_input", {}).get("command", "")).strip()
    commit = COMMIT_CMD_PATTERN.search(cmd)
    if not commit:
        return 0

    session_cwd = str(data.get("cwd") or os.getcwd())
    if _targets_other_repo(cmd, commit, session_cwd):
        return 0
    located = _git_args_and_cwd(cmd, commit, session_cwd)
    if located is None:
        try:
            # A command that stages files fills an index this hook cannot
            # find, so the session's own index says nothing about it.
            may_carry = (_stages_in_command(cmd, commit)
                         or _unresolved_may_carry_pins(cmd, session_cwd))
        except GitError as err:
            _deny("Commit blocked: the pin map guard could not work out the directory this "
                  "commit runs in, and could not read the session directory's index either: "
                  f"{err}")
            return 0
        if may_carry:
            _deny("Commit blocked: the pin map guard could not work out the directory this "
                  "commit runs in (a `cd` or `-C` with an unresolved variable), and "
                  f"{' or '.join(PIN_FILES)} may be in it. Commit from a literal path.")
        return 0
    git_args, cwd = located

    try:
        pin_files = _pin_files_in_commit(cmd, commit, git_args, cwd)
        if not pin_files:
            return 0
        toplevel = _git(git_args, cwd, "rev-parse", "--show-toplevel").strip()
    except GitError as err:
        _deny(f"Commit blocked: the pin map guard could not list the commit's files: {err}")
        return 0

    make = ["make", "-C", toplevel, *CHECKS]
    try:
        proc = subprocess.run(make, capture_output=True, text=True, timeout=MAKE_TIMEOUT_S)
    except subprocess.TimeoutExpired:
        _deny(f"Commit blocked: `{' '.join(make)}` did not finish in {MAKE_TIMEOUT_S} s, so "
              f"{' and '.join(pin_files)} went unchecked. Run it yourself and commit when it passes.")
        return 0
    except OSError as err:
        _deny(f"Commit blocked: could not run `{' '.join(make)}` for {' and '.join(pin_files)}: {err}")
        return 0
    if proc.returncode != 0:
        # Not "in this commit": with a staging command on the line, a pin
        # file edited in the working tree counts whether or not it is added.
        _deny(f"Commit blocked: {' and '.join(pin_files)} is staged, or edited in the working "
              f"tree while this command stages files, and `make {' '.join(CHECKS)}` exited "
              f"{proc.returncode}. Fix what it reports, then commit:\n"
              f"{_tail(proc.stdout + proc.stderr)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
