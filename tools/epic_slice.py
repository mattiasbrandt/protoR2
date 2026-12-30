#!/usr/bin/env python3
"""Close an accepted epic slice in one call: merge, push, and its bookkeeping.

    python3 tools/epic_slice.py close <n> --base <base> --branch <branch> --slug <s>
                                --met <i,j,...|all> --comment-file <file>
                                [--tabs <label,...>] [--message <merge subject>] [--push]
    python3 tools/epic_slice.py review <n> --slug <s> --agent <reviewer> --file <review file>
    python3 tools/epic_slice.py review <n> --slug <s> --none "<reason>" --head <branch or sha>
    python3 tools/epic_slice.py status <n> --body-file <file> [--rotate]

WHY THIS EXISTS
---------------
The #558 coordinator spent about 85 GitHub write calls on per-slice
bookkeeping: pins written in heredocs, close comments, body edits, label and
status edits, tab closes, and every pin's attempt log back-filled at the end
of the day. One body edit was a blanket `sed 's/- \\[ \\]/- [x]/'` that ticked a
box #572 never met. The operator had to ask twice whether the tickets were
current (#594). This tool does the sequence the coordinate-epic skill's
Integration section describes, and says what it did at every step.

WHAT IT DOES, IN ORDER
----------------------
Before anything changes, it refuses (exit 2, nothing changed) when:
  - <base> is the repository's default branch (origin/HEAD, or main when
    origin/HEAD is not set): a slice merges into an epic's integration
    branch, and main takes only a pull request; or origin/HEAD is set but
    names no branch of origin, so the default branch cannot be read;
  - --met is not "all" or a list of criterion numbers the issue has. Criteria
    are the checkboxes under the issue body's Acceptance heading, numbered
    from 1 in order, nested boxes included and fenced code blocks skipped;
    the output lists them;
  - the comment file is missing, empty, or does not end with a `//`
    signature line (the tool cannot know the signer's harness and model);
  - <base> is checked out in no worktree, or that checkout has uncommitted
    tracked changes (the version stamps included: the message says how to
    restore them);
  - <branch> does not exist, or its worktree has changes beyond the two
    version stamps (what merges must be what was accepted);
  - the issue has no pin `<!-- coordinator-pin-<s> -->`, several, or one
    without a "### Attempt log" heading;
  - that attempt log has no review result for the branch tip, or its last one
    for that tip is a REJECT (REVIEW below writes them);
  - a line of that attempt log names a commit and a review ("review round",
    "no pane review") but does not read as one the REVIEW command writes;
  - a --tabs label does not name exactly one tab in the caller's own Herdr
    workspace, or names the caller's own tab.

Then the steps. Each prints OK or FAIL with what it did, and a step whose
prerequisite failed prints SKIP:
  merge     `git merge --no-ff <sha>` in the base checkout, the branch tip the
            preflight read (a commit pushed to the branch after it does not
            merge unreviewed); on a failure, `git merge --abort`, and the
            base is left as it was. A branch already in <base> merges
            nothing: its merge commit is found in <base>'s history, or, with
            none (a fast-forward, or no commits of its own), the branch tip
            is the commit recorded
  verify    `git merge-base --is-ancestor <branch> <base>`
  -- every step below needs merge and verify; they are independent of each
     other, so one failing does not stop the rest, except that worktree
     needs its tabs closed --
  push      only with --push: `git push origin <base>`, under the epic's
            standing push approval (AGENTS.md "Push and remote policy").
            Without it nothing is pushed and the pin line says NOT pushed
  tick      ticks only the --met criteria, then reads the body back
  comment   posts the comment file on the issue
  pin       appends "- <date> <slice head>: merged into <base> as <merge>,
            pushed|NOT pushed; met <list> of <count>." to the pin's attempt
            log. A line already there for that slice head and merge commit
            is left alone, or, when this run pushed and it says NOT pushed,
            rewritten in place to say pushed
  label     removes `in-progress` once no criterion of the issue is left
            unticked; with one open (another slice of the issue still
            running), keeps it and says which
  tabs      closes the --tabs tabs (Herdr TUI)
  worktree  restores the version stamps in the slice's worktree, then
            `git worktree remove` (no --force; the branch is kept). Skipped
            when a tab close failed: an agent may still be running in it

Any error inside a step is that step's FAIL, never a traceback, so the
remaining steps still run and the list of what is left always prints.

A re-run after a partial failure repeats nothing that already happened: an
already merged branch, ticked boxes, a comment with the same text and the pin
line for that merge are each reported OK and left alone (the pin line's NOT
pushed becomes pushed when the re-run pushes). Drop --tabs from a re-run whose
tabs were closed: a label that names no tab is refused.

It does not run the suites and it does not close the issue: the skill's
Integration section runs the suites on <base> after this, and closes the
ticket once they are green and every slice of the ticket has merged. The last
lines of the output say so, and remind of the merge pass that re-reads the
closure PR body when a slice reverses an earlier decision.

Exit codes: 0 every step OK; 1 a step failed (the output lists what is left
to do); 2 refused before anything changed.

REVIEW
------
`review <n> --slug <s> --agent <reviewer> --file <file>` writes one round of
the slice's pane review to the pin's attempt log: "- <date> <reviewer> <head>
review round <r>: APPROVE" (or REJECT). The head and the verdict come from the
review file, whose last three lines are `HEAD: <full sha>`, `VERDICT: APPROVE`
or `VERDICT: REJECT`, and `REVIEW_DONE` (reviewer-brief.md); a file that does
not end so is refused. The round is one more than the reviews already in the
log. Run again straight after the same review, it writes nothing (only the
last pane round is compared).

`review <n> --slug <s> --none "<reason>" --head <branch or sha>` is the way
through for a head no pane reviewed, such as a fold-in of nits the coordinator
read: "- <date> <head> no pane review: <reason>". It is refused for a head a
pane did review, and while the last pane round is a REJECT on any head (a
rework of a REJECT goes back to a pane review). Both forms are also refused
when a log line names a commit and a review but does not read as a result.
Why: #628 was rejected twice and its log said only "ACCEPT 5/5" (#634). Exit 0
written or already there, 1 the write failed or is unconfirmed, 2 refused with
nothing written.

STATUS
------
`status <n> --body-file <file>` writes the coordinator's one evolving status
comment on the epic (the skill's Reporting section), first line
`<!-- agent-status -->`. The file is the whole new body, ending in a `//`
signature; the marker is put first when the file does not start with it. With
no such comment on the issue it posts one; with one, it edits it through
slice_comments.edit_comment(), which reads the edit back; with several it
refuses, naming them, as the Pin and the Status Comment do. A body past
STATUS_SIZE_BYTES is refused. --rotate keeps history: it first posts the
current body as a new comment whose first line is `<!-- agent-status-history -->`
(which the find above never matches, so the live comment stays the only one),
then writes the new body into the live comment. Exit 0 written or already that
text, 1 a write failed or is unconfirmed (a failed history post leaves the live
comment as it was), 2 refused with nothing written.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

from accept_slice import STAMP_PATHS, porcelain_paths
from epic_worktree import StepFailed, checked_out_in
import slice_comments
from slice_comments import GitHubError, PinError

IN_PROGRESS = "in-progress"
EPIC_STATUS_MARKER = "<!-- agent-status -->"
# A rotated-out status body's first line: not EPIC_STATUS_MARKER, so the live
# comment stays the only one that starts with it.
EPIC_HISTORY_MARKER = "<!-- agent-status-history -->"
# The skill keeps the evolving comment under about 20 KB (Reporting).
STATUS_SIZE_BYTES = 20_000
BOX_RE = re.compile(r"^(\s*[-*+] \[)([ xX])(\])")
HEADING_RE = re.compile(r"^(#{1,6})\s")
# The attempt log's review results, as review() writes them.
REVIEW_RE = re.compile(r"^- \S+ \S+ (?P<head>[0-9a-f]{8}) review round \d+: (?P<result>APPROVE|REJECT)\b")
NO_REVIEW_RE = re.compile(r"^- \S+ (?P<head>[0-9a-f]{8}) (?P<result>no pane review): \S")
FENCE_RE = re.compile(r"^ {0,3}(`{3,}|~{3,})")


class Refused(Exception):
    """A precondition failed before anything changed; exit 2."""


def run(cmd: list[str], cwd: Path | None = None, strip: bool = True) -> str:
    """The one subprocess seam: every git, gh and herdr call goes through it.
    Raises StepFailed, carrying the exit code as .returncode, on a non-zero exit.
    strip=False keeps the output whole: a porcelain line's leading status
    column is a space."""
    proc = subprocess.run(cmd, cwd=str(cwd) if cwd else None, capture_output=True, text=True)
    if proc.returncode != 0:
        err = StepFailed(f"{' '.join(cmd)} exited {proc.returncode}\n"
                         f"{(proc.stdout + proc.stderr).strip()}")
        err.returncode = proc.returncode
        raise err
    return proc.stdout.strip() if strip else proc.stdout


def _write_temp(text: str, suffix: str) -> Path:
    fd, name = tempfile.mkstemp(prefix="epic-slice-", suffix=suffix)
    with os.fdopen(fd, "w", encoding="utf-8") as handle:
        handle.write(text)
    return Path(name)


# --- acceptance criteria -------------------------------------------------------

def _outside_fences(lines: list[str]) -> list[bool]:
    """Per line, whether it is markdown rather than the inside of a fenced code
    block: a `# comment` or a `- [ ]` in a fence is neither a heading nor a
    box. A fence opens with three or more backticks or tildes and closes with
    at least as many of the same character. Only fences indented 0-3 spaces
    are seen, as CommonMark reads them at the top level: a fence nested in a
    list item and indented 4 or more spaces is not, and its lines count as
    markdown."""
    marks, fence = [], None
    for text in lines:
        m = FENCE_RE.match(text)
        if fence is None and m:
            fence = (m.group(1)[0], len(m.group(1)))
            marks.append(False)
        elif fence is not None:
            if m and m.group(1)[0] == fence[0] and len(m.group(1)) >= fence[1] \
                    and not text.strip()[len(m.group(1)):].strip():
                fence = None
            marks.append(False)
        else:
            marks.append(True)
    return marks


def criteria(body: str) -> list[int]:
    """Line indexes (in body.splitlines(keepends=True)) of the checkboxes under
    the body's one Acceptance heading, up to the next heading of its level or
    higher. Fenced code blocks are skipped. Refused when there is no such
    heading, or several."""
    lines = body.splitlines(keepends=True)
    markdown = _outside_fences(lines)
    headings = [(i, len(m.group(1))) for i, text in enumerate(lines)
                if markdown[i] and (m := HEADING_RE.match(text)) and "acceptance" in text.lower()]
    if len(headings) != 1:
        raise Refused(f"the issue body has {len(headings)} Acceptance headings; --met numbers"
                      " the boxes under exactly one")
    start, level = headings[0]
    boxes = []
    for i in range(start + 1, len(lines)):
        if not markdown[i]:
            continue
        m = HEADING_RE.match(lines[i])
        if m and len(m.group(1)) <= level:
            break
        if BOX_RE.match(lines[i]):
            boxes.append(i)
    return boxes


def parse_met(text: str, count: int) -> list[int]:
    """--met as sorted criterion numbers, 1-based. Refused when malformed or out of range."""
    if text.strip() == "all":
        if not count:
            raise Refused("--met all: the Acceptance section has no checkboxes")
        return list(range(1, count + 1))
    numbers = set()
    for part in text.split(","):
        part = part.strip()
        if not part.isdigit() or not 1 <= int(part) <= count:
            raise Refused(f"--met {text!r}: {part or 'an empty entry'!r} is not a criterion number"
                          f" (the issue has {count}: 1-{count}, or all)")
        numbers.add(int(part))
    return sorted(numbers)


def tick(body: str, boxes: list[int], met: list[int]) -> str:
    lines = body.splitlines(keepends=True)
    for n in met:
        i = boxes[n - 1]
        lines[i] = BOX_RE.sub(r"\1x\3", lines[i], count=1)
    return "".join(lines)


def box_text(body: str, boxes: list[int]) -> list[str]:
    lines = body.splitlines()
    return [f"{n}. {lines[i].strip()[:90]}" for n, i in enumerate(boxes, 1)]


# --- the review result -----------------------------------------------------------

def review_results(pin_body: str) -> list[tuple[str, str]]:
    """(head, result) of each review line in the Pin's Attempt Log, in order;
    the result is APPROVE, REJECT or "no pane review". Refused when a line
    names a commit and a review but does not read as one: skipping a
    hand-edited REJECT would let the APPROVE before it decide. A note without
    a commit is prose, and is passed over."""
    results = []
    for line in slice_comments.attempt_lines(pin_body):
        m = REVIEW_RE.match(line) or NO_REVIEW_RE.match(line)
        if m:
            results.append((m["head"], m["result"]))
        elif (re.search(r"review\s+round|no\s+pane\s+review", line, re.IGNORECASE)
              and re.search(r"\b[0-9a-f]{7,40}\b", line, re.IGNORECASE)):
            raise Refused(f"the attempt log line {line.strip()!r} does not read as a review"
                          " result; write it as `epic_slice.py review` does, or reword a note"
                          " that is not one")
    return results


def require_review(pin_body: str, issue: int, slug: str, head: str) -> None:
    """Refused unless the log's last review result for `head` lets it merge."""
    results = [result for h, result in review_results(pin_body) if h == head[:8]]
    if not results:
        pane = [result for _, result in review_results(pin_body) if result != "no pane review"]
        if pane[-1:] == ["REJECT"]:
            way = "; the last pane round is a REJECT, so --none is not a way out"
        else:
            way = f", or, when no pane reviewed that head, `--none \"<reason>\" --head {head[:8]}`"
        raise Refused(f"the attempt log of slice {slug} on #{issue} has no review result for"
                      f" {head[:8]}; write it with `epic_slice.py review {issue} --slug {slug}"
                      f" --agent <reviewer> --file <review file>`{way}")
    if results[-1] == "REJECT":
        raise Refused(f"the last review of {head[:8]} is a REJECT; it goes back to the worker")


def read_review(path: Path) -> tuple[str, str]:
    """(head, verdict) from the last three lines of a finished review file."""
    if not path.is_file():
        raise Refused(f"--file {path}: no such file")
    tail = [line.strip() for line in path.read_text(encoding="utf-8").splitlines() if line.strip()][-3:]
    m = re.fullmatch(r"HEAD: ([0-9a-f]{40})\nVERDICT: (APPROVE|REJECT)\nREVIEW_DONE", "\n".join(tail))
    if not m:
        raise Refused(f"--file {path} does not end in `HEAD: <full sha>`, `VERDICT: APPROVE` or"
                      " `VERDICT: REJECT`, and `REVIEW_DONE`; the reviewer writes them")
    return m[1], m[2]


def review(args: argparse.Namespace) -> int:
    """Write one review result to the slice's Attempt Log (REVIEW above)."""
    try:
        if args.none is None:
            name, result = read_review(args.file)
        else:
            name, result = args.head, "no pane review"
        try:
            head = run(["git", "rev-parse", "--verify", "-q", f"{name}^{{commit}}"])[:8]
        except StepFailed:
            raise Refused(f"no commit {name} in this repository") from None
        done = review_results(slice_comments.find_pin(args.issue, args.slug, attempt_log=True).body)
        rounds = [entry for entry in done if entry[1] != "no pane review"]
        if args.none is not None:
            if any(h == head for h, _ in rounds):
                raise Refused(f"a pane reviewed {head}; its result is in the attempt log")
            if rounds and rounds[-1][1] == "REJECT":
                raise Refused(f"the last pane round is a REJECT ({rounds[-1][0]}); a rework"
                              " of it goes back to a pane review, not through --none")
            line = f"- {slice_comments.today()} {head} no pane review: {args.none.strip()}"
            repeated = (head, result) in done
        else:
            line = (f"- {slice_comments.today()} {args.agent} {head} review round"
                    f" {len(rounds) + 1}: {result}")
            repeated = rounds[-1:] == [(head, result)]
        if repeated:
            print(f"[epic-slice] OK   review: the attempt log already says {result} for {head};"
                  " left as is")
            return 0
    except (Refused, PinError, GitHubError) as err:
        print(f"[epic-slice] REFUSED: {err}; nothing was written", file=sys.stderr)
        return 2
    try:
        said = slice_comments.append_attempt(args.issue, args.slug, line)
    except (PinError, GitHubError, slice_comments.UnconfirmedEdit) as err:
        print(f"[epic-slice] FAIL review: {err}", file=sys.stderr)
        return 1
    print(f"[epic-slice] OK   review: {said}: {line}")
    return 0


# --- the close ------------------------------------------------------------------

@dataclass
class Plan:
    issue: int
    base: str
    branch: str
    slug: str
    base_wt: Path
    branch_sha: str
    slice_wt: Path | None
    met: list[int]
    count: int
    labels: list[str]
    comment: str
    tabs: list[tuple[str, str]]
    message: str
    push: bool
    merge_sha: str = ""


def dirty_tracked(wt: Path) -> list[str]:
    return porcelain_paths(run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=wt,
                               strip=False))


def default_branch() -> str:
    """The repository's default branch, as origin/HEAD names it; main when
    origin/HEAD is not set (a clone of an empty repository, or one made
    with --no-checkout, has none). Refused when origin/HEAD is set but names
    no branch of origin: the guard would otherwise compare --base with a
    name that can never match, and not fire."""
    fix = "set it with `git remote set-head origin -a`"
    try:
        ref = run(["git", "symbolic-ref", "--quiet", "refs/remotes/origin/HEAD"])
    except StepFailed as err:
        # Exit 1 is "not a symbolic ref": unset, or a plain ref. Anything
        # else is a real failure.
        if getattr(err, "returncode", None) != 1:
            raise
        try:
            run(["git", "rev-parse", "--verify", "--quiet", "refs/remotes/origin/HEAD"])
        except StepFailed as missing:
            if getattr(missing, "returncode", None) != 1:
                raise
            return "main"
        raise Refused(f"origin/HEAD is a plain ref, not a branch of origin; {fix}") from None
    prefix = "refs/remotes/origin/"
    if not ref.startswith(prefix):
        raise Refused(f"origin/HEAD names {ref}, not a branch of origin; {fix}")
    return ref.removeprefix(prefix)


def resolve_tabs(labels: list[str]) -> list[tuple[str, str]]:
    """(label, tab id) for each label, in the caller's own Herdr workspace only:
    another session may own a tab of the same name in a neighbouring one."""
    own = os.environ.get("HERDR_PANE_ID")
    if not own:
        raise Refused("--tabs needs the Herdr TUI (no HERDR_PANE_ID); in the Herdr app close"
                      " the tabs by hand and drop --tabs")
    pane = json.loads(run(["herdr", "pane", "get", own]))["result"]["pane"]
    tabs = json.loads(run(["herdr", "tab", "list", "--workspace", pane["workspace_id"]]))
    tabs = tabs["result"]["tabs"]
    found = []
    for label in labels:
        match = [t["tab_id"] for t in tabs if t.get("label") == label]
        if len(match) != 1:
            raise Refused(f"--tabs {label}: {len(match)} tabs carry that label in workspace"
                          f" {pane['workspace_id']}; name exactly one")
        if match[0] == pane["tab_id"]:
            raise Refused(f"--tabs {label} is the tab this command runs in")
        found.append((label, match[0]))
    return found


def preflight(args: argparse.Namespace) -> Plan:
    """Every check that can refuse, before anything changes."""
    default = default_branch()
    if args.base == default:
        raise Refused(f"--base {args.base} is the repository's default branch; a slice merges"
                      " into its epic's integration branch, and the default branch takes only"
                      " a pull request")
    if not args.met.strip():
        raise Refused("--met is empty: name the criteria met, e.g. --met 1,3, or all")
    comment = signed_file(Path(args.comment_file), "--comment-file")

    base_wt = checked_out_in(args.base)
    if base_wt is None:
        raise Refused(f"{args.base} is checked out in no worktree; check it out where you merge")
    # Re-read, not trusted from the listing: a session switched the primary
    # checkout's branch mid-epic once (2026-10-02).
    current = run(["git", "branch", "--show-current"], cwd=base_wt)
    if current != args.base:
        raise Refused(f"{base_wt} has {current or 'a detached HEAD'} checked out, not {args.base}")
    dirty = dirty_tracked(base_wt)
    if dirty:
        hint = ""
        if set(dirty) <= STAMP_PATHS:
            hint = f"; only the version stamps: git -C {base_wt} checkout -- {' '.join(sorted(dirty))}"
        raise Refused(f"{base_wt} has uncommitted tracked changes ({', '.join(dirty)}){hint}")
    try:
        branch_sha = run(["git", "rev-parse", "--verify", "-q", f"refs/heads/{args.branch}^{{commit}}"],
                         cwd=base_wt)
    except StepFailed:
        raise Refused(f"no branch {args.branch}") from None
    slice_wt = checked_out_in(args.branch, cwd=base_wt)
    if slice_wt is not None:
        porcelain = run(["git", "status", "--porcelain"], cwd=slice_wt, strip=False)
        extra = [p for p in porcelain_paths(porcelain) if p not in STAMP_PATHS]
        if extra:
            raise Refused(f"{slice_wt} has changes beyond the version stamps ({', '.join(extra)});"
                          " what merges must be what was accepted")

    view = json.loads(run(["gh", "issue", "view", str(args.issue), "--json", "body,labels,state"],
                          cwd=base_wt))
    boxes = criteria(view["body"])
    met = parse_met(args.met, len(boxes))
    try:
        pin = slice_comments.find_pin(args.issue, args.slug, attempt_log=True)
    except PinError as err:
        raise Refused(str(err)) from None
    require_review(pin.body, args.issue, args.slug, branch_sha)
    tabs = resolve_tabs([t for t in args.tabs.split(",") if t.strip()]) if args.tabs else []
    print(f"[epic-slice] criteria of #{args.issue}:")
    for line in box_text(view["body"], boxes):
        print(f"[epic-slice]   {line}")
    return Plan(
        issue=args.issue, base=args.base, branch=args.branch, slug=args.slug, base_wt=base_wt,
        branch_sha=branch_sha, slice_wt=slice_wt, met=met, count=len(boxes),
        labels=[label["name"] for label in view["labels"]], comment=comment, tabs=tabs,
        message=args.message or f"Merge #{args.issue}: {args.branch} into {args.base}",
        push=args.push,
    )


class Steps:
    """Records and prints each step's outcome."""

    def __init__(self):
        self.failed: list[str] = []
        self.skipped: list[str] = []

    def ok(self, step: str, detail: str) -> None:
        print(f"[epic-slice] OK   {step}: {detail}")

    def fail(self, step: str, detail: str) -> None:
        self.failed.append(step)
        print(f"[epic-slice] FAIL {step}: {detail}")

    def skip(self, step: str, why: str) -> None:
        self.skipped.append(step)
        print(f"[epic-slice] SKIP {step}: {why}")

    def attempt(self, step: str, action) -> bool:
        """Run action() -> detail. Any exception is this step's FAIL, printed
        with its type: after the merge a traceback would leave the remaining
        steps undone with no list of them. Reported, not swallowed: the run
        still exits 1 and names the step."""
        try:
            self.ok(step, action())
            return True
        except Exception as err:  # noqa: BLE001 - see the docstring
            self.fail(step, f"{type(err).__name__}: {err}")
            return False


def is_ancestor(commit: str, of: str, cwd: Path) -> bool:
    try:
        run(["git", "merge-base", "--is-ancestor", commit, of], cwd=cwd)
        return True
    except StepFailed as err:
        if getattr(err, "returncode", None) == 1:
            return False
        raise


def merge_commit_of(plan: Plan) -> str | None:
    """The merge on <base>'s first-parent line that brought the slice in: the
    oldest first-parent merge descended from the slice head whose second
    parent reaches it and whose first parent does not. Read from history, so
    a re-run after <base> moved on still names the right commit. None when
    there is none: the branch came in by a fast-forward, or has no commits
    beyond <base>.

    Both parents are checked: after a fast-forward the slice head is on the
    first-parent line itself, and a later slice forked from there and merged
    reaches it through its second parent too. That merge did not bring this
    slice in; its first parent already had it."""
    merges = run(["git", "rev-list", "--first-parent", "--merges", "--ancestry-path",
                  f"{plan.branch_sha}..HEAD"], cwd=plan.base_wt).split()
    for sha in reversed(merges):
        if (is_ancestor(plan.branch_sha, f"{sha}^2", plan.base_wt)
                and not is_ancestor(plan.branch_sha, f"{sha}^1", plan.base_wt)):
            return sha
    return None


def do_merge(plan: Plan) -> str:
    if is_ancestor(plan.branch_sha, "HEAD", plan.base_wt):
        merge = merge_commit_of(plan)
        if merge is None:
            # Nothing to merge and no merge commit to name: the branch tip is
            # the commit the bookkeeping records.
            plan.merge_sha = plan.branch_sha
            return (f"{plan.branch} is already in {plan.base} with no merge commit (a"
                    f" fast-forward, or no commits of its own); recorded as its tip"
                    f" {plan.branch_sha[:8]}; nothing merged")
        plan.merge_sha = merge
        return (f"{plan.branch} is already in {plan.base} (merged as {plan.merge_sha[:8]});"
                " nothing merged")
    try:
        # The sha the preflight read, not the name: a commit pushed to the
        # branch since then was never reviewed.
        run(["git", "merge", "--no-ff", "-m", plan.message, plan.branch_sha], cwd=plan.base_wt)
    except StepFailed as err:
        try:
            run(["git", "merge", "--abort"], cwd=plan.base_wt)
            after = f"merge aborted; {plan.base} is as it was"
        except StepFailed as abort_err:
            after = f"git merge --abort ALSO failed, the base checkout needs a look: {abort_err}"
        raise StepFailed(f"{err}\n{after}") from None
    plan.merge_sha = run(["git", "rev-parse", "HEAD"], cwd=plan.base_wt)
    return f"{plan.branch} ({plan.branch_sha[:8]}) merged into {plan.base} as {plan.merge_sha[:8]}"


def do_verify(plan: Plan) -> str:
    if not is_ancestor(plan.branch_sha, "HEAD", plan.base_wt):
        raise StepFailed(f"{plan.branch_sha[:8]} is not an ancestor of {plan.base} after the merge")
    return f"{plan.branch_sha[:8]} is an ancestor of {plan.base}"


def do_push(plan: Plan) -> str:
    run(["git", "push", "origin", plan.base], cwd=plan.base_wt)
    return f"pushed {plan.base} to origin"


def do_tick(plan: Plan) -> str:
    # Re-read: the body may have been edited since the preflight.
    body = json.loads(run(["gh", "issue", "view", str(plan.issue), "--json", "body"],
                          cwd=plan.base_wt))["body"]
    boxes = criteria(body)
    if len(boxes) != plan.count:
        raise StepFailed(f"the body now has {len(boxes)} criteria, not {plan.count}; tick by hand")
    new = tick(body, boxes, plan.met)
    met = ",".join(map(str, plan.met))
    if new == body:
        return f"criteria {met} were already ticked"
    path = _write_temp(new, ".md")
    try:
        run(["gh", "issue", "edit", str(plan.issue), "--body-file", str(path)], cwd=plan.base_wt)
    finally:
        path.unlink()
    after = json.loads(run(["gh", "issue", "view", str(plan.issue), "--json", "body"],
                           cwd=plan.base_wt))["body"]
    lines = after.splitlines(keepends=True)
    boxes = criteria(after)
    if len(boxes) != plan.count:
        raise StepFailed(f"read back after the edit: the body has {len(boxes)} criteria, not"
                         f" {plan.count}; check the ticks by hand")
    unticked = [n for n in plan.met if BOX_RE.match(lines[boxes[n - 1]]).group(2) == " "]
    if unticked:
        raise StepFailed(f"read back after the edit: criteria {unticked} are not ticked")
    return f"ticked {met} of {plan.count}"


def do_comment(plan: Plan) -> str:
    if any(c.body.strip() == plan.comment.strip()
           for c in slice_comments.github().comments(plan.issue)):
        return "a comment with this text is already on the issue; not posted again"
    path = _write_temp(plan.comment, ".md")
    try:
        url = run(["gh", "issue", "comment", str(plan.issue), "--body-file", str(path)],
                  cwd=plan.base_wt)
    finally:
        path.unlink()
    return f"posted {url}".rstrip()


def do_label(plan: Plan) -> str:
    if IN_PROGRESS not in plan.labels:
        return f"#{plan.issue} does not carry {IN_PROGRESS}"
    # An issue can carry several slices: while a criterion is open, another
    # slice may still be in flight, and the label is what says so.
    body = json.loads(run(["gh", "issue", "view", str(plan.issue), "--json", "body"],
                          cwd=plan.base_wt))["body"]
    lines = body.splitlines(keepends=True)
    open_ = [n for n, i in enumerate(criteria(body), 1) if BOX_RE.match(lines[i]).group(2) == " "]
    if open_:
        return (f"kept {IN_PROGRESS}: criteria {','.join(map(str, open_))} are open;"
                " the last slice's close removes it")
    run(["gh", "issue", "edit", str(plan.issue), "--remove-label", IN_PROGRESS], cwd=plan.base_wt)
    return f"removed {IN_PROGRESS}"


def do_pin(plan: Plan, pushed: bool) -> str:
    # One entry per merge, whatever the date or the push of the run that
    # wrote it: the slice head and the merge commit identify it.
    key = f"{plan.branch_sha[:8]}: merged into {plan.base} as {plan.merge_sha[:8]},"
    met = ",".join(map(str, plan.met))
    line = (f"- {slice_comments.today()} {key} {'pushed' if pushed else 'NOT pushed'};"
            f" met {met} of {plan.count}.")
    pin = slice_comments.find_pin(plan.issue, plan.slug, attempt_log=True)
    existing = [text for text in slice_comments.attempt_lines(pin.body) if key in text]
    if existing:
        if not (pushed and f"{key} NOT pushed;" in existing[0]):
            return f"the attempt log already records merge {plan.merge_sha[:8]}; left alone"
        line = existing[0].replace(f"{key} NOT pushed;", f"{key} pushed;")
    return slice_comments.append_attempt(plan.issue, plan.slug, line, key=key)


def do_worktree(plan: Plan) -> str:
    wt = plan.slice_wt
    if wt is None or not wt.exists():
        return f"no worktree has {plan.branch} checked out; nothing to remove"
    stamps = sorted(set(dirty_tracked(wt)) & STAMP_PATHS)
    if stamps:
        run(["git", "checkout", "--", *stamps], cwd=wt)
    run(["git", "worktree", "remove", str(wt)], cwd=plan.base_wt)
    restored = f" after restoring {', '.join(stamps)}" if stamps else ""
    return f"removed {wt}{restored}; branch {plan.branch} kept"


def close(plan: Plan) -> int:
    steps = Steps()
    merged = steps.attempt("merge", lambda: do_merge(plan))
    verified = merged and steps.attempt("verify", lambda: do_verify(plan))
    if not merged:
        steps.skip("verify", "the merge failed")
    later = ("push", "tick", "comment", "pin", "label", "tabs", "worktree")
    if not verified:
        for step in later:
            steps.skip(step, "no verified merge")
    else:
        if plan.push:
            pushed = steps.attempt("push", lambda: do_push(plan))
        else:
            pushed = False
            steps.ok("push", f"not pushed (no --push); origin's {plan.base} is not updated")
        steps.attempt("tick", lambda: do_tick(plan))
        steps.attempt("comment", lambda: do_comment(plan))
        steps.attempt("pin", lambda: do_pin(plan, pushed))
        steps.attempt("label", lambda: do_label(plan))
        if not plan.tabs:
            steps.ok("tabs", "none named")
        tabs_closed = True
        for label, tab_id in plan.tabs:
            tabs_closed &= steps.attempt("tabs", lambda: (run(["herdr", "tab", "close", tab_id]),
                                                          f"closed {label} ({tab_id})")[1])
        if tabs_closed:
            steps.attempt("worktree", lambda: do_worktree(plan))
        else:
            steps.skip("worktree", "a tab close failed, and an agent may still run in the worktree")

    if steps.failed or steps.skipped:
        left = ", ".join(dict.fromkeys(steps.failed + steps.skipped))
        print(f"[epic-slice] left to do by hand or by a re-run: {left}")
    print(f"[epic-slice] next: run the suites on {plan.base} (SKILL.md Integration); close"
          f" #{plan.issue} once they are green and every slice of it has merged")
    print("[epic-slice] next: if this slice reverses or replaces an earlier decision, re-read"
          " the closure PR body and the Closing Ticket's criteria and rewrite what it changed")
    return 1 if steps.failed else 0


def signed_file(path: Path, flag: str) -> str:
    """The text of a comment file that ends in a `//` signature line; Refused
    when it is missing, empty or unsigned."""
    if not path.is_file():
        raise Refused(f"{flag} {path}: no such file")
    text = path.read_text(encoding="utf-8")
    tail = [line for line in text.splitlines() if line.strip()]
    if not tail:
        raise Refused(f"{flag} {path} is empty")
    if not tail[-1].startswith("//"):
        raise Refused(f"{flag} {path} does not end with a // signature line")
    return text


def _post(issue: int, body: str) -> str:
    """Post a new comment on the issue; returns its URL."""
    path = _write_temp(body, ".md")
    try:
        # gh in this checkout, as slice_comments runs it: the caller may stand
        # anywhere.
        return run(["gh", "issue", "comment", str(issue), "--body-file", str(path)],
                   cwd=Path(__file__).resolve().parents[1])
    finally:
        path.unlink()


def status(issue: int, body_file: Path, rotate: bool = False) -> int:
    """Post or edit the epic's one `<!-- agent-status -->` comment (STATUS above)."""
    try:
        body = signed_file(body_file, "--body-file")
        if not body.startswith(EPIC_STATUS_MARKER):
            body = f"{EPIC_STATUS_MARKER}\n{body}"
        size = len(body.encode("utf-8"))
        if size > STATUS_SIZE_BYTES:
            raise Refused(f"the body is {size} bytes, past {STATUS_SIZE_BYTES}: cut it to the"
                          " frontier, and pass --rotate to keep the current one as history")
        found = [c for c in slice_comments.github().comments(issue)
                 if c.body.startswith(EPIC_STATUS_MARKER)]
        if len(found) > 1:
            raise Refused(f"{len(found)} comments on #{issue} start with {EPIC_STATUS_MARKER}"
                          f" (ids {', '.join(str(c.id) for c in found)}); keep one")
    except Refused as err:
        print(f"[epic-slice] REFUSED: {err}; nothing was written", file=sys.stderr)
        return 2
    except GitHubError as err:
        print(f"[epic-slice] REFUSED: reading #{issue} failed: {err}; nothing was written",
              file=sys.stderr)
        return 2
    what = f"the status comment on #{issue}"
    try:
        if not found:
            print(f"[epic-slice] OK   status: posted {_post(issue, body)}".rstrip())
            return 0
        if found[0].body.replace("\r\n", "\n") == body.replace("\r\n", "\n"):
            print(f"[epic-slice] OK   status: {what} already says this; left as is")
            return 0
        if rotate:
            history = EPIC_HISTORY_MARKER + found[0].body[len(EPIC_STATUS_MARKER):]
            print(f"[epic-slice] OK   status: kept the old body as history: {_post(issue, history)}"
                  .rstrip())
        slice_comments.edit_comment(issue, found[0].id, body, what=what)
    except (StepFailed, GitHubError, slice_comments.UnconfirmedEdit) as err:
        print(f"[epic-slice] FAIL status: {err}", file=sys.stderr)
        return 1
    print(f"[epic-slice] OK   status: edited {what} (comment {found[0].id}) and read it back")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[1])
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("close", help="merge an accepted slice and do its bookkeeping")
    p.add_argument("issue", type=int, help="the slice's issue")
    p.add_argument("--base", required=True, help="the epic's integration branch")
    p.add_argument("--branch", required=True, help="the slice's branch")
    p.add_argument("--slug", required=True, help="the slice's slug, as in <!-- coordinator-pin-<s> -->")
    p.add_argument("--met", required=True,
                   help="criteria met, numbered from 1 under the Acceptance heading: 1,3 or all")
    p.add_argument("--comment-file", required=True, help="the close comment, ending in a // signature")
    p.add_argument("--tabs", help="comma-separated Herdr tab labels to close (the worker's, the reviewer's)")
    p.add_argument("--message", help="merge commit subject (default: Merge #<n>: <branch> into <base>)")
    p.add_argument("--push", action="store_true",
                   help="push <base> after the merge: only under the epic's standing push approval")
    r = sub.add_parser("review", help="write a review result to the slice's attempt log")
    r.add_argument("issue", type=int, help="the slice's issue")
    r.add_argument("--slug", required=True, help="the slice's slug, as in <!-- coordinator-pin-<s> -->")
    how = r.add_mutually_exclusive_group(required=True)
    how.add_argument("--file", type=Path, help="the finished review, /tmp/review-<n>-<s>.md")
    how.add_argument("--none", metavar="REASON", help="no pane reviewed --head, and why")
    r.add_argument("--agent", help="with --file: the reviewer's agent name")
    r.add_argument("--head", help="with --none: the branch or commit about to merge")
    s = sub.add_parser("status", help="post or edit the epic's one <!-- agent-status --> comment")
    s.add_argument("issue", type=int, help="the epic's issue")
    s.add_argument("--body-file", required=True, type=Path,
                   help="the whole new body, ending in a // signature")
    s.add_argument("--rotate", action="store_true",
                   help="first post the current body as an <!-- agent-status-history --> comment")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.command == "review":
        if args.file and (not re.fullmatch(r"\S+", args.agent or "") or args.head):
            parser.error("review --file needs --agent, one word, and takes the head from the file")
        if args.none is not None and (not re.fullmatch(r"\S.*", args.none.strip()) or not args.head
                                      or args.agent):
            parser.error("review --none needs a one-line reason and --head, and takes no --agent")
        return review(args)
    if args.command == "status":
        return status(args.issue, args.body_file, args.rotate)
    try:
        plan = preflight(args)
    except Refused as err:
        print(f"[epic-slice] REFUSED: {err}; nothing was changed", file=sys.stderr)
        return 2
    except (StepFailed, GitHubError) as err:
        print(f"[epic-slice] REFUSED: a read before the merge failed: {err}; nothing was changed",
              file=sys.stderr)
        return 2
    return close(plan)


if __name__ == "__main__":
    sys.exit(main())
