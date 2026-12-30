#!/usr/bin/env python3
"""A slice's two issue comments, and the one way to read and edit them (#612).

Each slice of an epic ticket keeps two comments on its issue (GLOSSARY.md):

- the **Pin**, the coordinator's, first line `<!-- coordinator-pin-<slug> -->`.
  Its `--fenced` line is the fences make_brief.py puts into the worker's gate
  command, and under its `### Attempt log` heading is the slice's **Attempt
  Log**, one dated line per dispatch, verdict and merge, which
  accept_slice.py --log and epic_slice.py review and close append to.
- the **Status Comment**, the worker's, first line
  `<!-- worker-status-<issue>-<slug> -->`. Its last line, `WORKER_DONE: ok` or
  `WORKER_DONE: blocked`, is the worker's done signal: wait_worker.py waits on
  it, and --clear-done drops a stale one before a rework.

Callers name a slice by (issue, slug). The rules that were copied across those
tools, and had drifted apart, live here once:

- Exactly one of each. A second comment under a slice's Pin or Status Comment
  marker is refused, naming every one, rather than the first match being
  taken: whichever GitHub lists first is not a choice anyone made.
- Every comment edit is edit_comment(): PATCH, then read the comment back. A
  failed read before the PATCH says nothing was written; a failed PATCH says
  the edit may not have gone through (one that timed out may still have
  landed); a read-back that fails or does not show the edit says "edited, but
  unconfirmed". A bad write can still answer 200.
- GitHub sits behind one adapter with two verbs, list an issue's comments and
  PATCH a comment (GhCli). github() hands it out and is the one seam tests
  replace, with the in-memory fake in test/test_tools/slice_comments_fake.py.

gh runs in this checkout, wherever the caller stands: every worktree of the
repository names the same {owner}/{repo}.
"""

from __future__ import annotations

import datetime as _dt
import json
import re
import shlex
import subprocess
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

ROOT = Path(__file__).resolve().parents[1]

# A slug lands inside an HTML comment and inside a --jq string literal, so
# quotes, whitespace and "--" are refused rather than escaped.
SLUG_PATTERN = r"[a-z0-9]+(?:-[a-z0-9]+)*"
SLUG_RE = re.compile(rf"^{SLUG_PATTERN}$")
# status_marker()'s shape, for reading a marker out of a brief; a match is
# checked against status_marker() by whoever reads one.
STATUS_MARKER_RE = re.compile(rf"<!-- worker-status-(\d+)-({SLUG_PATTERN}) -->")

ATTEMPT_HEADING = "### Attempt log"
DONE_OK, DONE_BLOCKED = "WORKER_DONE: ok", "WORKER_DONE: blocked"
# A `//` signature line ends a comment; it is never the done token.
SIGNATURE_RE = re.compile(r"^//\S")

# A Pin line carrying slice_verify's flag: "--fenced", "--fenced a,b" or
# "--fenced=a,b", optionally inside one pair of backticks.
FENCED_LINE_RE = re.compile(r"^--fenced(?:[ =](.*))?$")
FENCED_FIX = ("a line of its own `--fenced <comma-separated pathspecs>`, or a bare `--fenced`"
              " when nothing is fenced")


def pin_marker(slug: str) -> str:
    return f"<!-- coordinator-pin-{slug} -->"


def status_marker(issue: int, slug: str) -> str:
    return f"<!-- worker-status-{issue}-{slug} -->"


def today() -> str:
    """The date an Attempt Log line carries."""
    return _dt.date.today().isoformat()


def instant(text: str) -> _dt.datetime | None:
    """An ISO-8601 instant with an offset (Z included), else None."""
    try:
        t = _dt.datetime.fromisoformat(text)
    except ValueError:
        return None
    return t if t.tzinfo is not None else None


# --- errors ----------------------------------------------------------------------

class GitHubError(Exception):
    """A gh call failed. Raised by a read, or by a PATCH that did not go through."""


class PinError(Exception):
    """The slice's Pin is missing, there are several, or it lacks what the
    caller needs: a usable `--fenced` line, or the Attempt Log heading."""


class StatusCommentError(Exception):
    """Several comments carry the slice's Status Comment marker."""


class UnconfirmedEdit(Exception):
    """A PATCH went through, but the read-back failed or does not show it."""


# --- the adapter -----------------------------------------------------------------

@dataclass(frozen=True)
class Comment:
    id: int
    body: str
    updated_at: str = ""  # as GitHub writes it, e.g. 2026-12-10T12:00:00Z


class GhCli:
    """GitHub's issue comments through gh: the adapter's two verbs."""

    def _gh(self, args: list[str], stdin: str | None = None) -> str:
        proc = subprocess.run(["gh", *args], cwd=ROOT, input=stdin,
                              capture_output=True, text=True)
        if proc.returncode != 0:
            raise GitHubError(f"gh {' '.join(args[:4])} exited {proc.returncode}:"
                              f" {(proc.stderr or proc.stdout).strip()[:300]}")
        return proc.stdout

    def comments(self, issue: int) -> list[Comment]:
        """Every comment on the issue, oldest first, across all pages."""
        out = self._gh(["api", "--paginate", "--slurp",
                        f"repos/{{owner}}/{{repo}}/issues/{issue}/comments"])
        try:
            pages = json.loads(out)
            return [Comment(int(c["id"]), c["body"] or "", c.get("updated_at") or "")
                    for page in pages for c in page]
        except (ValueError, TypeError, KeyError) as err:
            raise GitHubError(f"the comments of #{issue} did not read as gh's JSON: {err}") from None

    def patch(self, comment_id: int, body: str) -> None:
        """Replace a comment's body."""
        self._gh(["api", "-X", "PATCH", f"repos/{{owner}}/{{repo}}/issues/comments/{comment_id}",
                  "--input", "-"], stdin=json.dumps({"body": body}))


def github() -> GhCli:
    """The adapter every read and edit here goes through; tests replace this."""
    return GhCli()


# --- exactly one -----------------------------------------------------------------

def _marked(issue: int, marker: str) -> list[Comment]:
    return [c for c in github().comments(issue) if c.body.startswith(marker)]


def _several(issue: int, marker: str, found: list[Comment]) -> str:
    ids = ", ".join(str(c.id) for c in found)
    return (f"{len(found)} comments on #{issue} start with {marker} (ids {ids}); keep one and"
            " delete the rest")


# --- the Pin ---------------------------------------------------------------------

def find_pin(issue: int, slug: str, *, attempt_log: bool = False, fix: str = "") -> Comment:
    """The slice's one Pin. PinError when there is none or several, or, with
    attempt_log, when it has no Attempt Log heading; `fix` is added to the
    message for none. A failed read is GitHubError, never "no pin"."""
    marker = pin_marker(slug)
    pins = _marked(issue, marker)
    if not pins:
        raise PinError(f"no comment on #{issue} starts with {marker}{fix}")
    if len(pins) > 1:
        raise PinError(_several(issue, marker, pins))
    if attempt_log and ATTEMPT_HEADING not in (line.strip() for line in pins[0].body.splitlines()):
        raise PinError(f"the Pin {marker} on #{issue} has no '{ATTEMPT_HEADING}' heading")
    return pins[0]


def fences_from_pin(body: str) -> list[str]:
    """The pathspecs of every --fenced line in a Pin, in order. PinError when
    there is no such line or one cannot be read."""
    found, fences = False, []
    for raw in body.splitlines():
        line = raw.strip()
        if len(line) > 1 and line.startswith("`") and line.endswith("`"):
            line = line[1:-1].strip()
        match = FENCED_LINE_RE.match(line)
        if not match:
            continue
        found = True
        try:
            words = shlex.split(match.group(1) or "")
        except ValueError as err:
            raise PinError(f"Pin line {raw.strip()!r}: {err}") from err
        if len(words) > 1:
            raise PinError(f"Pin line {raw.strip()!r}: separate pathspecs with commas, not "
                           "spaces (slice_verify reads one comma-separated value per --fenced)")
        fences += [spec for word in words for spec in word.split(",") if spec]
    if not found:
        raise PinError("the Pin has no --fenced line")
    return fences


def pin_fences(issue: int, slug: str) -> list[str]:
    """The slice's fences from its Pin; PinError says how to fix the Pin."""
    marker = pin_marker(slug)
    pin = find_pin(issue, slug, fix=f": post the Pin first, starting with that marker and"
                                    f" carrying {FENCED_FIX}")
    try:
        return fences_from_pin(pin.body)
    except PinError as err:
        raise PinError(f"#{issue} {marker}: {err}. Fix: give the Pin {FENCED_FIX}") from err


def _attempt_section(lines: list[str]) -> range:
    """Indexes of the lines under the Attempt Log heading, up to the next
    heading, signature or marker."""
    start = next(i for i, text in enumerate(lines) if text.strip() == ATTEMPT_HEADING)
    end = start + 1
    while end < len(lines) and not lines[end].strip().startswith(("#", "//", "<!--")):
        end += 1
    return range(start + 1, end)


def attempt_lines(body: str) -> list[str]:
    """The Attempt Log's non-empty lines."""
    lines = body.split("\n")
    return [lines[i] for i in _attempt_section(lines) if lines[i].strip()]


def with_attempt(body: str, line: str, key: str | None = None) -> str:
    """The Pin body with `line` as the last entry of its Attempt Log: below the
    heading's existing lines, above the blank line and the signature. The
    signature is never touched, so it is never stacked. A log line containing
    `key` (default: the line itself) is the same entry: it is replaced by
    `line` in place, and the body is unchanged when they are equal."""
    key = key or line.strip()
    lines = body.split("\n")
    section = _attempt_section(lines)
    for i in section:
        if key in lines[i]:
            lines[i] = line
            return "\n".join(lines)
    last = max((i for i in section if lines[i].strip()), default=section.start - 1)
    lines.insert(last + 1, line)
    return "\n".join(lines)


def append_attempt(issue: int, slug: str, line: str, key: str | None = None) -> str:
    """Put `line` in the slice's Attempt Log (with_attempt(), so `key` names an
    entry to replace) and say what happened. PinError, or GitHubError from
    reading the Pin, means nothing was written; GitHubError from the PATCH,
    that the edit may not have gone through; UnconfirmedEdit, that the Pin was
    edited but the read-back does not show the line."""
    where = f"the Attempt Log of {pin_marker(slug)} on #{issue}"
    try:
        pin = find_pin(issue, slug, attempt_log=True)
    except GitHubError as err:
        raise GitHubError(f"reading the Pin failed, nothing written to {where}: {err}") from None
    replacing = any((key or line.strip()) in text for text in attempt_lines(pin.body))
    body = with_attempt(pin.body, line, key)
    if body == pin.body:
        return f"already in {where}"
    # The line, not the whole body: another hand may edit the Pin's prose in
    # the same moment, and the line being there is what this edit promised.
    edit_comment(issue, pin.id, body, what=where, shows=lambda after: line in after)
    return f"{'replaced the entry in' if replacing else 'appended to'} {where}"


# --- the Status Comment ----------------------------------------------------------

def find_status(issue: int, slug: str) -> Comment | None:
    """The slice's one Status Comment, or None before the worker posts it.
    StatusCommentError when there are several."""
    marker = status_marker(issue, slug)
    found = _marked(issue, marker)
    if len(found) > 1:
        raise StatusCommentError(_several(issue, marker, found))
    return found[0] if found else None


def _strip_tail(lines: list[str]) -> list[str]:
    """lines without trailing blanks and one trailing // signature."""
    lines = list(lines)
    while lines and not lines[-1].strip():
        lines.pop()
    if lines and SIGNATURE_RE.match(lines[-1].strip()):
        lines.pop()
        while lines and not lines[-1].strip():
            lines.pop()
    return lines


def done_token(body: str) -> str | None:
    """"ok" or "blocked" when the body's last line is the WORKER_DONE token; a
    trailing // signature is not that line. A later line that is not the
    token means the worker is not done: None."""
    lines = _strip_tail(body.splitlines())
    last = lines[-1].strip() if lines else ""
    return {DONE_OK: "ok", DONE_BLOCKED: "blocked"}.get(last)


def cleared_body(body: str) -> str | None:
    """body without its trailing WORKER_DONE line and any // signature after
    it, or None when it does not end in the token."""
    if done_token(body) is None:
        return None
    lines = _strip_tail(body.splitlines())[:-1]
    while lines and not lines[-1].strip():
        lines.pop()
    return "\n".join(lines) + "\n"


def status_done(issue: int, slug: str, since: _dt.datetime | None = None) -> str | None:
    """The worker's done token ("ok" or "blocked"), or None while it is not
    done. With since, the Status Comment counts only if GitHub's updated_at for
    it is strictly after that instant: updated_at has whole seconds, and an
    edit in the same second as since is the one the caller started after.
    StatusCommentError on several; ValueError on an updated_at that is not an
    instant."""
    status = find_status(issue, slug)
    if status is None:
        return None
    if since is not None:
        updated = instant(status.updated_at)
        if updated is None:
            raise ValueError(f"comment updated_at {status.updated_at!r} is not an ISO-8601 instant")
        if not updated > since:
            return None
    return done_token(status.body)


def clear_done(issue: int, slug: str) -> str:
    """Drop the Status Comment's stale WORKER_DONE line, so its next token is
    the worker's new one. Returns the line saying what happened. Raises
    StatusCommentError, GitHubError (a failed read wrote nothing; a failed
    PATCH may not have gone through) or UnconfirmedEdit."""
    status = find_status(issue, slug)
    if status is None:
        return f"no Status Comment on #{issue} yet; nothing to clear"
    cleared = cleared_body(status.body)
    if cleared is None:
        return f"the Status Comment on #{issue} carries no WORKER_DONE line; left as is"
    edit_comment(issue, status.id, cleared, what=f"the Status Comment on #{issue}")
    return f"cleared the WORKER_DONE line from the Status Comment on #{issue}"


# --- the one edit path -----------------------------------------------------------

def _same(a: str, b: str) -> bool:
    return a.replace("\r\n", "\n") == b.replace("\r\n", "\n")


def edit_comment(issue: int, comment_id: int, body: str, *, what: str,
                 shows: Callable[[str], bool] | None = None) -> None:
    """PATCH the comment to `body`, then read it back. `what` names it in the
    messages. `shows` judges the read-back body (default: it is `body`).

    GitHubError when the PATCH fails: the edit may not have gone through, as
    a PATCH that timed out may still have landed. UnconfirmedEdit
    when the PATCH went through but the read-back failed, lost the comment, or
    does not show the edit: a bad write can answer 200."""
    gh = github()
    try:
        gh.patch(comment_id, body)
    except GitHubError as err:
        raise GitHubError(f"the edit of {what} failed, the edit may not have gone through: {err}") from None
    unsure = f"{what} was edited, but unconfirmed: {{}}; read it before editing it again"
    try:
        after = next((c for c in gh.comments(issue) if c.id == comment_id), None)
    except GitHubError as err:
        raise UnconfirmedEdit(unsure.format(f"reading it back failed ({err})")) from None
    if after is None:
        raise UnconfirmedEdit(unsure.format(f"comment {comment_id} is gone from #{issue}"))
    if not (shows(after.body) if shows else _same(after.body, body)):
        raise UnconfirmedEdit(unsure.format("the read-back does not show the edit"))
