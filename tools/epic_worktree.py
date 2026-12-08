#!/usr/bin/env python3
"""Set up a worker's branch and worktree for an epic sub-issue, at the RIGHT commit.

WHY THIS EXISTS
---------------
`gh issue develop <n> --base <branch>` creates the branch **server-side**, from
the **remote** ref: "the new development branch will be created from the
specified remote branch" (gh's own help). An epic's integration branch, however,
advances **locally** - the coordinator merges each accepted slice into it and
AGENTS.md "Push and remote policy" makes pushing a shared integration branch an
operator-approved act. So `origin/<base>` sits N merges behind `<base>`, and
every worktree made this way starts life at the wrong commit.

The answer used to be a sentence in the coordinate-epic skill telling the
coordinator to remember a `reset --hard` after every single worktree. It was
remembered - and it is still the wrong shape, because a rule that must be
remembered on every repetition is a defect waiting for the repetition where it
is not. This script does it instead, and refuses to hand over a worktree it
could not put on the base sha.

It also fixes the *linked* branch rather than leaving it lying. After the reset,
the local branch is ahead of the remote branch `gh` just created, and the remote
one still points at the stale base - so the branch shown under the issue's
Development section describes a base the work is not on. Pushing the branch
fast-forwards it onto the true base (no force: the stale base is an ancestor),
and AGENTS.md prices that push at "Free - no approval" for a branch you own.

THE OTHER DIRECTION: ORIGIN AHEAD
---------------------------------
Since #175 granted a standing approval to push the integration branch, other
sessions push it too, so origin/<base> can also be AHEAD of the local <base>.
Branching from the local tip then puts the slice on a stale base, and its first
push is rejected. That is the same defect in the other direction, so the script
fetches first and brings the local <base> level before it creates anything:

  * origin only ahead, <base> checked out nowhere: move the ref (fast-forward).
  * origin only ahead, <base> checked out in a worktree with a clean tracked
    tree: `git merge --ff-only origin/<base>` there.
  * that worktree is dirty, or the two have diverged: refuse, and print the
    exact command, rather than merge into someone's work in progress.

A BASE ORIGIN DOES NOT HAVE
---------------------------
`gh issue develop --base` branches on the server, so it needs `<base>` on
origin. When origin has no `<base>`, the script stops before creating anything
and exits 2, with one line saying to push `<base>` first. `--dry-run` reports
the same refusal.

GITIGNORED BUILD INPUTS
-----------------------
`src/secrets.h` and `user.mk` are gitignored, so `git worktree add` leaves them
behind, and a build without `src/secrets.h` falls back to placeholder Wi-Fi
credentials with no error (the #558 bench image booted with no home Wi-Fi).
After the reset, the script copies each from the primary checkout - found
through the common git dir, not the worktree it runs in - when the primary has
it, the new worktree does not, and git ignores it there. It prints one line
saying what it did with each, plus a warning when the worktree ends up with no
`src/secrets.h`. A repository with no primary checkout (a `--separate-git-dir`
clone, a bare repository) copies nothing and says "NOT copied (no primary
checkout found)"; the worktree, the push and `worktree ready` still happen.
`--dry-run` and `--check` copy nothing.

WHAT IT DOES NOT DO
-------------------
It does not push `<base>` itself. The first push of a new integration branch
needs the operator's approval, once per epic; after it, the epic's standing
push approval covers later pushes (AGENTS.md "Push and remote policy"). The
script reports the gap instead, every run, so the decision stays visible.

USAGE
    python3 tools/epic_worktree.py <issue> --base <branch> --name <branch-name>
                                   [--path ../wt-<issue>] [--no-push] [--dry-run]
    python3 tools/epic_worktree.py --check <path> --base <branch>

Exit codes: 0 = the worktree is on the base tip; 1 = it is not, or a step failed;
2 = origin has no <base>, nothing created.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
from pathlib import Path


class StepFailed(RuntimeError):
    """A git or gh step exited non-zero; the message carries its output."""


class BaseNotOnOrigin(RuntimeError):
    """origin has no <base>, so `gh issue develop --base` cannot branch from it."""

    def __init__(self, base: str):
        super().__init__(
            f"origin has no {base}: push {base} first (its first push needs the operator's "
            f"approval, once per epic); nothing created"
        )


def run(cmd: list[str], cwd: Path | None = None, check: bool = True) -> str:
    proc = subprocess.run(
        cmd, cwd=str(cwd) if cwd else None, capture_output=True, text=True
    )
    if check and proc.returncode != 0:
        raise StepFailed(
            f"{' '.join(cmd)} exited {proc.returncode}\n"
            f"{(proc.stdout + proc.stderr).strip()}"
        )
    return proc.stdout.strip()


def rev_parse(ref: str, cwd: Path | None = None) -> str:
    return run(["git", "rev-parse", ref], cwd=cwd)


def count_ahead(base: str, remote_ref: str, cwd: Path | None = None) -> int | None:
    """How many commits <base> has that <remote_ref> does not.

    None when the remote ref does not exist, which is the ordinary state for a
    branch that has never been pushed - not an error.
    """
    try:
        out = run(["git", "rev-list", "--count", f"{remote_ref}..{base}"], cwd=cwd)
    except StepFailed:
        return None
    return int(out)


def left_right(base: str, remote_ref: str, cwd: Path | None = None) -> tuple[int, int] | None:
    """(commits only <base> has, commits only <remote_ref> has), or None without the ref."""
    try:
        out = run(["git", "rev-list", "--left-right", "--count", f"{base}...{remote_ref}"], cwd=cwd)
    except StepFailed:
        return None
    local_only, remote_only = (int(n) for n in out.split())
    return local_only, remote_only


def checked_out_in(base: str, cwd: Path | None = None) -> Path | None:
    """The worktree that has <base> checked out, if any."""
    current: Path | None = None
    for line in run(["git", "worktree", "list", "--porcelain"], cwd=cwd).splitlines():
        if line.startswith("worktree "):
            current = Path(line[len("worktree "):])
        elif line == f"branch refs/heads/{base}":
            return current
    return None


def origin_lacks(base: str, cwd: Path | None = None) -> bool:
    """True only when origin answers and has no branch <base>.

    `git ls-remote --exit-code` exits 2 for "no matching ref"; any other
    failure (a network error) is not evidence the branch is absent.
    """
    proc = subprocess.run(
        ["git", "ls-remote", "--exit-code", "--heads", "origin", f"refs/heads/{base}"],
        cwd=str(cwd) if cwd else None, capture_output=True, text=True,
    )
    return proc.returncode == 2


def sync_base(base: str, cwd: Path | None = None, dry_run: bool = False) -> tuple[bool, str]:
    """Fetch origin/<base> and fast-forward the local <base> onto it when it is ahead.

    Returns (ok, the line that says what happened). Not ok means the worktree
    must not be created: the base it would start from is not the epic's tip.
    Raises BaseNotOnOrigin when origin has no <base>.
    """
    remote_ref = f"origin/{base}"
    fetch = subprocess.run(
        ["git", "fetch", "-q", "origin", base],
        cwd=str(cwd) if cwd else None, capture_output=True, text=True,
    )
    if fetch.returncode != 0:
        if origin_lacks(base, cwd=cwd):
            raise BaseNotOnOrigin(base)
        # Anything else (a network error) is worth reading, but the local tip
        # is still a base the script can stand on.
        detail = (fetch.stdout + fetch.stderr).strip().splitlines()
        return True, f"fetch origin {base} failed ({detail[-1] if detail else 'no output'}); using the local tip"
    counts = left_right(base, remote_ref, cwd=cwd)
    if counts is None:
        if origin_lacks(base, cwd=cwd):
            raise BaseNotOnOrigin(base)
        return True, f"no origin/{base} ref after the fetch; using the local tip"
    local_only, remote_only = counts
    if remote_only == 0:
        return True, f"origin/{base} has nothing {base} lacks"
    if local_only:
        return False, (
            f"{base} and origin/{base} have diverged ({local_only} local-only, "
            f"{remote_only} remote-only commits). Merge origin/{base} into {base} "
            f"where it is checked out, then re-run"
        )
    commits = "commit" if remote_only == 1 else "commits"
    where = checked_out_in(base, cwd=cwd)
    if where is None:
        if dry_run:
            return True, f"dry run: would fast-forward {base} by {remote_only} {commits} to origin/{base}"
        old, new = rev_parse(base, cwd=cwd), rev_parse(remote_ref, cwd=cwd)
        run(["git", "update-ref", f"refs/heads/{base}", new, old], cwd=cwd)
        return True, f"fast-forwarded {base} by {remote_only} {commits} to origin/{base} (checked out nowhere)"
    command = f"git -C {where} merge --ff-only origin/{base}"
    # Re-read, not trusted from the listing: a session switched the primary
    # checkout's branch mid-epic once (2026-10-02).
    if run(["git", "branch", "--show-current"], cwd=where) != base:
        return False, f"{where} no longer has {base} checked out; fast-forward it by hand: {command}"
    dirty = run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=where)
    if dirty:
        return False, (
            f"origin/{base} is {remote_only} {commits} ahead of {base}, and {where} has "
            f"uncommitted tracked changes, so it was not touched. Clean it, then: {command}"
        )
    if dry_run:
        return True, f"dry run: would run {command} ({remote_only} {commits})"
    run(["git", "merge", "-q", "--ff-only", remote_ref], cwd=where)
    return True, f"fast-forwarded {base} by {remote_only} {commits} in {where}"


def divergence_note(base: str, ahead: int | None) -> str:
    """The line that keeps the unpushed gap visible on every single run."""
    if ahead is None:
        return f"origin has no {base}; nothing to compare"
    if ahead == 0:
        return f"origin/{base} is level with {base}; gh would have branched correctly"
    commits = "commit" if ahead == 1 else "commits"
    return (
        f"origin/{base} is {ahead} {commits} behind {base} - "
        f"which is exactly why the worktree needed moving"
    )


def verdict(head: str, base_sha: str) -> tuple[bool, str]:
    """Whether a worktree sits on the base tip, and the line that says so."""
    if head == base_sha:
        return True, f"OK   HEAD {head[:8]} == {base_sha[:8]}"
    return False, f"FAIL HEAD {head[:8]} != base tip {base_sha[:8]}"


# Gitignored files a build needs and a fresh worktree therefore lacks. Without
# src/secrets.h the build silently falls back to placeholder Wi-Fi credentials
# (AGENTS.md "Flashing and Monitoring"); user.mk carries the bench overrides.
LOCAL_ONLY_FILES = ("src/secrets.h", "user.mk")


def copy_local_files(root: Path | None, wt: Path) -> str:
    """Copy the primary checkout's gitignored build inputs into a new worktree.

    `root` is the primary checkout (primary_root()), never the worktree the
    coordinator happens to stand in: linked worktrees are exactly the ones that
    lack these files. None means there is no primary checkout to read from (a
    --separate-git-dir clone, a bare repository): each absent file is a
    "NOT copied" note, and nothing raises - the copy is a convenience, and the
    worktree is already made. Returns the one line that says what happened, naming the
    checkout it read from. A file is copied only when the
    primary has it, never over one the worktree already has, and never when git
    would not ignore it at the destination (a copy that shows up in `git status`
    is one `git add` away from a commit). A file git would not ignore is a
    "NOT copied" note and the other file is still copied: the worktree exists by
    now, and raising here would skip the push and the `worktree ready` line too.
    Only a `git check-ignore` that fails outright (exit other than 0 or 1)
    raises StepFailed.
    """
    notes: list[str] = []
    for rel in LOCAL_ONLY_FILES:
        dst = wt / rel
        src = root / rel if root is not None else None
        if dst.exists():
            notes.append(f"{rel} already present")
            continue
        if root is None:
            notes.append(f"{rel} NOT copied (no primary checkout found)")
            continue
        if not src.is_file():
            notes.append(f"{rel} MISSING (the primary checkout {root} has none)")
            continue
        ignored = subprocess.run(
            ["git", "check-ignore", "-q", rel], cwd=str(wt), capture_output=True, text=True
        )
        if ignored.returncode == 1:
            notes.append(f"{rel} NOT copied (not gitignored in {wt}; a copy would show "
                         f"in git status)")
            continue
        if ignored.returncode != 0:
            raise StepFailed(
                f"git check-ignore {rel} failed in {wt} (exit {ignored.returncode}): "
                f"{ignored.stderr.strip()}"
            )
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        notes.append(f"{rel} copied from the primary checkout {root} "
                     f"(gitignored, stays out of commits)")
    line = "; ".join(notes)
    if not (wt / "src/secrets.h").exists():
        # The per-file note above says why (missing in the primary, or not
        # ignored here); this line only says what it costs.
        line += ("\n[epic-worktree] WARNING: the new worktree has no src/secrets.h; "
                 "a build here uses placeholder Wi-Fi credentials")
    return line


def primary_root(cwd: Path | None = None) -> Path | None:
    """The primary checkout, from whichever worktree `cwd` is in, or None when
    there is none to find.

    `--show-toplevel` names the current worktree; the common git dir is the
    primary's `.git`, so its parent is the primary. A common dir not named
    `.git` (a --separate-git-dir clone, a bare repository with worktrees) has
    no checkout beside it: None, and the copy step says so rather than the
    whole run failing over a convenience. No fallback to the current worktree:
    that is the guess that made "the primary checkout has none" a false line
    on #593.
    """
    common = Path(run(["git", "rev-parse", "--path-format=absolute", "--git-common-dir"], cwd=cwd))
    if common.name != ".git":
        return None
    return common.parent


def default_path(issue: int) -> str:
    return f"../wt-{issue}"


def create(args: argparse.Namespace) -> int:
    root = Path(run(["git", "rev-parse", "--show-toplevel"]))
    # Resolved before anything is created, from where the coordinator stands.
    # None (no primary checkout) only costs the copy step, never the worktree.
    primary = primary_root()
    synced, sync_line = sync_base(args.base, dry_run=args.dry_run)
    print(f"[epic-worktree] {sync_line}")
    if not synced:
        print("[epic-worktree] nothing created", file=sys.stderr)
        return 1
    base_sha = rev_parse(args.base)
    ahead = count_ahead(args.base, f"origin/{args.base}")
    path = Path(args.path or default_path(args.issue))

    print(f"[epic-worktree] base {args.base} @ {base_sha[:8]}")
    print(f"[epic-worktree] {divergence_note(args.base, ahead)}")

    if args.dry_run:
        print(f"[epic-worktree] dry run: would create {args.name} and {path}")
        return 0

    # gh creates this on the remote, from origin/<base> - stale by construction.
    print(f"[epic-worktree] gh issue develop {args.issue} --name {args.name}")
    run(
        [
            "gh", "issue", "develop", str(args.issue),
            "--base", args.base, "--name", args.name,
        ],
        cwd=root,
    )
    run(["git", "worktree", "add", str(path), args.name], cwd=root)

    # The whole point: put it where the coordinator's base actually is.
    wt = (root / path).resolve()
    run(["git", "reset", "--hard", base_sha], cwd=wt)
    ok, line = verdict(rev_parse("HEAD", cwd=wt), base_sha)
    print(f"[epic-worktree] {line}")
    if not ok:
        return 1

    # Before the push: a failed push must not leave the tree without its inputs.
    print(f"[epic-worktree] {copy_local_files(primary, wt)}")

    if args.push:
        # Fast-forward, never a force: origin/<name> is at the stale base, which
        # is an ancestor of base_sha. AGENTS.md prices this push as free.
        run(["git", "push", "origin", f"HEAD:{args.name}"], cwd=wt)
        print(f"[epic-worktree] pushed {args.name} -> the linked branch now names the real base")
    else:
        print(
            f"[epic-worktree] --no-push: the linked branch on origin still points at "
            f"the stale base, so the issue's Development section will misdescribe it"
        )

    print(f"[epic-worktree] worktree ready: {wt}")
    return 0


def check(args: argparse.Namespace) -> int:
    wt = Path(args.check).resolve()
    base_sha = rev_parse(args.base)
    ok, line = verdict(rev_parse("HEAD", cwd=wt), base_sha)
    print(f"[epic-worktree] {wt}")
    print(f"[epic-worktree] {line}")
    return 0 if ok else 1


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Create an epic sub-issue's linked branch and worktree at the local base tip.",
    )
    p.add_argument("issue", nargs="?", type=int, help="sub-issue number")
    p.add_argument("--base", required=True, help="the epic's integration branch")
    p.add_argument("--name", help="branch name to create, e.g. feat/338-addressed-rows")
    p.add_argument("--path", help="worktree path (default ../wt-<issue>)")
    p.add_argument(
        "--check", metavar="PATH",
        help="verify an existing worktree sits on the base tip, and do nothing else",
    )
    p.add_argument(
        "--no-push", dest="push", action="store_false",
        help="leave the linked branch on origin pointing at the stale base",
    )
    p.add_argument("--dry-run", action="store_true", help="report, create nothing")
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        if args.check:
            return check(args)
        if args.issue is None or not args.name:
            print("epic_worktree: <issue> and --name are required to create", file=sys.stderr)
            return 1
        return create(args)
    except StepFailed as exc:
        print(f"[epic-worktree] {exc}", file=sys.stderr)
        return 1
    except BaseNotOnOrigin as exc:
        print(f"[epic-worktree] {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
