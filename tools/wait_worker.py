#!/usr/bin/env python3
"""Wait until a worker says it is done.

The idle pane is not that signal: the gate runs in a sibling pane and the
worker pane looks idle while it does. The worker writes one of these, and
this waits on it:

    WORKER_DONE: ok
    WORKER_DONE: blocked

as the last non-empty line of its status comment (the comment whose body
starts with --marker). A trailing "//" signature is not that line. A later
line that is not the token means the worker is not done. Or a JSON file
--file with a boolean "ok".

Given both, both must agree: ok only when the comment AND the file say ok,
blocked as soon as either says blocked. The file alone is the gate's output,
and a gate run made mid-slice writes it while the worker is still writing its
report - on 2026-10-05 a --file watcher fired WORKER_DONE: ok on exactly
that. The comment's token never misfired. Pass both when you have both.

A rework leaves the previous slice's done line and gate file in place, and a
stale verdict ends a plain wait at once: ok and blocked alike. Three flags
make each signal fresh, and combine with the rule above:

    --clear-done         at start, edit the status comment to drop its
                         trailing WORKER_DONE line (and a // signature after
                         it), so the comment's next token is the worker's new
                         one, given with or without a commit
    --since <ISO-8601>   the comment counts only if GitHub's updated_at for it
                         is after that instant, and the file only if it was
                         modified after it
    --new-head <path>    the file counts only once that worktree's HEAD has
                         moved from where it was when this started, and only
                         if its gate.head is that new HEAD

A rework wait passes all three (with --file when a gate runs).

    python3 tools/wait_worker.py --issue 441 --marker '<!-- worker-status-441-slug -->'
    python3 tools/wait_worker.py --issue 441 --marker '<!-- ... -->' --file /tmp/slice-441.json
    python3 tools/wait_worker.py --file /tmp/slice-441.json
    python3 tools/wait_worker.py --issue 441 --marker '<!-- ... -->' --clear-done \
        --since "$(date -u +%FT%TZ)" --new-head ../wt-441 --file /tmp/slice-441.json

Exit 0 when the worker says ok, 1 when it says blocked or the wait ends, 2
when --clear-done could not edit the comment.
"""

from __future__ import annotations

import argparse
import base64
import json
import re
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

_SIGNATURE = re.compile(r"^//\S")


def _comment_bodies(issue: int) -> list[tuple[str, str, int]]:
    """Each comment's (body, updated_at, id), updated_at as GitHub writes it."""
    raw = subprocess.run(
        [
            "gh", "api", "--paginate",
            f"repos/{{owner}}/{{repo}}/issues/{issue}/comments",
            "--jq", ".[] | {body, updated_at, id} | @base64",
        ],
        check=True, capture_output=True, text=True,
    )
    comments = []
    for line in raw.stdout.splitlines():
        if line.strip():
            c = json.loads(base64.b64decode(line.strip()).decode("utf-8"))
            comments.append((c["body"], c["updated_at"], c["id"]))
    return comments


def _patch_comment(comment_id: int, body: str) -> None:
    """Replace a comment's body; the same gh account that reads it."""
    subprocess.run(
        ["gh", "api", "-X", "PATCH", f"repos/{{owner}}/{{repo}}/issues/comments/{comment_id}",
         "--input", "-"],
        input=json.dumps({"body": body}), check=True, capture_output=True, text=True,
    )


def _cleared_body(body: str) -> str | None:
    """body without its trailing WORKER_DONE line and any // signature after
    it, or None when it does not end in the token."""
    lines = body.splitlines()

    def drop_blank():
        while lines and lines[-1].strip() == "":
            lines.pop()

    drop_blank()
    if lines and _SIGNATURE.match(lines[-1].strip()):
        lines.pop()
        drop_blank()
    if not lines or lines[-1].strip() not in ("WORKER_DONE: ok", "WORKER_DONE: blocked"):
        return None
    lines.pop()
    drop_blank()
    return "\n".join(lines) + "\n"


def _clear_done(issue: int, marker: str) -> str:
    """Drop the status comment's stale token. Returns the line saying what happened."""
    for body, _updated_at, comment_id in _comment_bodies(issue):
        if body.startswith(marker):
            cleared = _cleared_body(body)
            if cleared is None:
                return f"status comment on #{issue} carries no WORKER_DONE line; left as is"
            _patch_comment(comment_id, cleared)
            return f"cleared the WORKER_DONE line from the status comment on #{issue}"
    return f"no status comment on #{issue} yet; nothing to clear"


def _instant(text: str) -> datetime | None:
    """An ISO-8601 instant with an offset (Z included), else None."""
    try:
        t = datetime.fromisoformat(text)
    except ValueError:
        return None
    return t if t.tzinfo is not None else None


def _verdict_from_text(body: str) -> str | None:
    """The token only counts as the last line. A trailing // signature is ignored."""
    lines = [line.strip() for line in body.splitlines()]
    while lines and lines[-1] == "":
        lines.pop()
    if lines and _SIGNATURE.match(lines[-1]):
        lines.pop()
        while lines and lines[-1] == "":
            lines.pop()
    if not lines:
        return None
    if lines[-1] == "WORKER_DONE: ok":
        return "ok"
    if lines[-1] == "WORKER_DONE: blocked":
        return "blocked"
    return None


def _verdict_from_comment(issue: int, marker: str, since: datetime | None = None) -> str | None:
    for body, updated_at, _comment_id in _comment_bodies(issue):
        if not body.startswith(marker):
            continue
        # Strictly after: GitHub's updated_at has whole seconds, and an edit in
        # the same second as --since is the edit the waiter was started after.
        if since is not None:
            updated = _instant(updated_at)
            if updated is None:
                raise ValueError(f"comment updated_at {updated_at!r} is not an ISO-8601 instant")
            if not updated > since:
                return None
        return _verdict_from_text(body)
    return None


def _head(worktree: Path) -> str:
    return subprocess.run(
        ["git", "-C", str(worktree), "rev-parse", "HEAD"],
        check=True, capture_output=True, text=True,
    ).stdout.strip()


def _verdict_from_file(path: Path, since: datetime | None = None,
                       head: str | None = None) -> str | None:
    """The gate file's verdict, counted only from a fresh file.

    since: the file must have been modified after it. head: the gate run must
    have been made on that commit (the JSON's gate.head).
    """
    if not path.is_file():
        return None
    if since is not None:
        modified = datetime.fromtimestamp(path.stat().st_mtime, tz=timezone.utc)
        if not modified > since:
            return None
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError:
        return None
    if not isinstance(data, dict) or "ok" not in data:
        return None
    if head is not None:
        gate = data.get("gate")
        if not isinstance(gate, dict) or gate.get("head") != head:
            return None
    return "ok" if data["ok"] is True else "blocked" if data["ok"] is False else None


def _combined(verdicts: list[str | None]) -> str | None:
    """Blocked if any signal says blocked, ok only if every signal says ok."""
    if "blocked" in verdicts:
        return "blocked"
    if verdicts and all(v == "ok" for v in verdicts):
        return "ok"
    return None


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--issue", type=int)
    p.add_argument("--marker", help="the status comment's first line")
    p.add_argument("--file", type=Path, help='JSON file with a boolean "ok"')
    p.add_argument("--clear-done", action="store_true",
                   help="at start, drop the status comment's trailing WORKER_DONE line")
    p.add_argument("--since", metavar="ISO-8601",
                   help="the comment and the file count only if updated after this instant; "
                        "needs an offset, e.g. $(date -u +%%FT%%TZ)")
    p.add_argument("--new-head", type=Path, metavar="WORKTREE",
                   help="the file counts only once this worktree's HEAD moves from its HEAD "
                        "at start, and only if its gate.head is the new HEAD")
    p.add_argument("--timeout", type=float, default=7200, help="seconds (default 7200)")
    p.add_argument("--interval", type=float, default=15)
    args = p.parse_args(argv)
    use_comment = args.issue is not None or bool(args.marker)
    if use_comment and (args.issue is None or not args.marker):
        p.error("--issue and --marker go together")
    if args.file is None and not use_comment:
        p.error("pass --issue and --marker, --file, or all three")
    if args.clear_done and not use_comment:
        p.error("--clear-done needs --issue and --marker")
    if args.new_head is not None and args.file is None:
        p.error("--new-head needs --file")
    since = None
    if args.since is not None:
        since = _instant(args.since)
        if since is None:
            p.error(f"--since {args.since!r} is not an ISO-8601 instant with an offset")
    start_head = None
    if args.new_head is not None:
        # Sampled now, so start the waiter before the worker can commit: a
        # commit made before this line is the start, not the move.
        try:
            start_head = _head(args.new_head)
        except subprocess.CalledProcessError as exc:
            p.error(f"--new-head {args.new_head}: {exc.stderr.strip()}")
    if args.clear_done:
        try:
            print(f"wait_worker: {_clear_done(args.issue, args.marker)}", file=sys.stderr)
        except subprocess.CalledProcessError as exc:
            # A token left in place would end the wait on the old verdict.
            print(f"wait_worker: --clear-done failed ({(exc.stderr or '').strip()[:200]})", file=sys.stderr)
            return 2
    deadline = time.monotonic() + args.timeout
    while True:
        verdicts = []
        head = None
        if start_head is not None:
            try:
                head = _head(args.new_head)
            except subprocess.CalledProcessError as exc:
                print(f"wait_worker: reading HEAD of {args.new_head} failed ({exc.stderr.strip()[:200]}); retrying",
                      file=sys.stderr)
        moved = head is not None and head != start_head
        if use_comment:
            # One failed read is not a verdict: GitHub answers 5xx for minutes
            # at a time (2026-10-07), and a crash here looked like a finished
            # worker to whoever only read the exit of a pipeline. The deadline
            # still bounds an outage that never ends.
            try:
                verdicts.append(_verdict_from_comment(args.issue, args.marker, since))
            except subprocess.CalledProcessError as exc:
                print(f"wait_worker: reading #{args.issue} failed ({exc.stderr.strip()[:200]}); retrying",
                      file=sys.stderr)
                verdicts.append(None)
        if args.file is not None:
            if start_head is not None and not moved:
                verdicts.append(None)
            else:
                verdicts.append(_verdict_from_file(args.file, since, head if start_head is not None else None))
        verdict = _combined(verdicts)
        if verdict == "ok":
            print("WORKER_DONE: ok")
            return 0
        if verdict == "blocked":
            print("WORKER_DONE: blocked")
            return 1
        if time.monotonic() >= deadline:
            print("WORKER_DONE: timeout", file=sys.stderr)
            return 1
        time.sleep(args.interval)


if __name__ == "__main__":
    raise SystemExit(main())
