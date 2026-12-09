#!/usr/bin/env python3
"""Wait until a worker says it is done, a gate run lands, or a review ends.

Every coordinator wait is this tool, never a hand-written shell loop. It
waits for the first of these events and prints one line naming it:

    worker   --issue/--marker and/or --file (below)   WORKER_DONE: ok|blocked
    gate     --gate <worktree>=<json>, repeatable     GATE_DONE: ok|blocked <worktree>=<json>
    review   --review <file>, repeatable              REVIEW_DONE: <file>

A --gate fires once that worktree's HEAD has moved from where it was when
this started and the JSON's gate.head is the new HEAD: a gate run on the
commit the worker just made, never the previous run's file. A --review fires
when the file's last non-empty line is exactly REVIEW_DONE. Given several,
the first to fire ends the wait: one gate of two worktrees, or a review or a
gate. --since applies to every file: one modified at or before it does not
count, so a re-review written to the same path as the last one is waited for.

Exit 0 when what fired says ok (a review that ended counts as ok, whatever its
verdict: read the file), 1 when it says blocked (a worker's blocked, a gate's
"ok": false), 2 when --clear-done could not edit the comment or the arguments
were refused (argparse's usage-error code; a failed edit prints a line starting
"wait_worker: --clear-done failed", a refusal a "usage:" line), 3 when
--timeout passed with nothing fired (stdout: "TIMEOUT: ...").

    python3 tools/wait_worker.py --gate ../wt-544=/tmp/slice-544uart.json --timeout 3600
    python3 tools/wait_worker.py --review /tmp/review-544-544uart.md --since "$(date -u +%FT%TZ)"
    python3 tools/wait_worker.py --gate ../wt-544=/tmp/slice-544uart.json \
        --gate ../wt-545=/tmp/slice-545builder.json --review /tmp/review-543-543pwm.md

The worker event, in detail. An idle pane is not a worker's done signal: the
gate runs in a sibling pane and the worker pane looks idle while it does. The
worker writes one of these, and this waits on it:

    WORKER_DONE: ok
    WORKER_DONE: blocked

as the last non-empty line of its status comment (the comment whose body
starts with --marker). A trailing "//" signature is not that line. A later
line that is not the token means the worker is not done. Or a JSON file
--file with a boolean "ok".

Given --issue and --file, the comment decides: its token alone says blocked,
and ok needs the file to say ok too. The file can veto an ok but never starts
or ends the wait on its own. A gate run made mid-slice writes the file while
the worker is still working - on 2026-10-05 a --file watcher fired
WORKER_DONE: ok on exactly that, and on #581 an ok:false fired blocked while
the worker was still fixing the slice. The comment's token never misfired.
Pass both when you have both. Without --issue the file is the only signal.

On a blocked exit, stderr carries the status comment's "### Blocked because"
section and, when --file or --gate names a gate JSON, every check row with
"passed": false (label, detail, notes) - from a --file only when it is fresh
for this wait; otherwise one line says there is no gate file there, or why
the one there does not count. A "### For the operator" section is
printed on any worker exit. stdout stays the one line naming the event.

A rework leaves the previous slice's done line and gate file in place, and a
stale verdict ends a plain wait at once: ok and blocked alike. Three flags
make each signal fresh, and combine with the rule above:

    --clear-done         at start, edit the status comment to drop its
                         trailing WORKER_DONE line (and a // signature after
                         it), so the comment's next token is the worker's new
                         one, given with or without a commit
    --no-wait            with --clear-done: clear and exit 0 (or 2 when the
                         edit failed or the arguments were refused), waiting
                         for nothing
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

"""

from __future__ import annotations

import argparse
import base64
import json
import os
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


# _gate_file_state's why_not for a file that is there but is no gate run: not
# a freshness matter, so _gate_for_report reports it on its own line.
_UNREADABLE = "does not read as a gate run"

# _gate_file_state's why_not for a file that changed while it was read: its
# contents and its mtime may come from two different writes, so neither
# counts and the next round reads it again.
_CHANGING = "changed while it was read"


# _gate_file_state's answer: (verdict, why_not, data).
GateState = tuple[str | None, str | None, dict | None]


def _gate_file_state(path: Path, since: datetime | None, head: str | None) -> GateState:
    """(verdict, why_not, data): the verdict of a fresh gate file and the run
    it read, else None, why it does not count - "missing" only when there is
    no file at the path, or the reason one that is there does not count
    (unreadable, not a gate run, not fresh, changing) - and None.

    since: the file must have been modified after it. head: the gate run must
    have been made on that commit (the JSON's gate.head). The one freshness
    rule: the waits, and the blocked report's gate rows, all decide by it.
    The report prints the rows of data, never of a later read of the path, so
    the rows shown are the run that decided."""
    raw, st = _stable_read(path)
    if raw is None:
        if st is not None:
            return None, _CHANGING, None
        if not path.exists():
            return None, "missing", None
        return None, _UNREADABLE, None
    data = _gate_data(raw)
    if data is None:
        # Half-written, not JSON, or no boolean "ok": a file is there, so
        # saying there is none would send the reader looking for the wrong fault.
        return None, _UNREADABLE, None
    if not _stamped_after(st, since):
        return None, "modified at or before --since", None
    if not _gate_head_is(data, head):
        gate = data.get("gate")
        if not isinstance(gate, dict) or not gate.get("head"):
            return None, "a run that names no HEAD", None
        return None, f"a run on another HEAD than {head[:8]}", None
    return ("ok" if data["ok"] else "blocked"), None, data


def _stable_read(path: Path) -> tuple[bytes | None, os.stat_result | None]:
    """(contents, stat) from one stable snapshot: os.stat before and after the
    read agree on size, mtime and inode, so the mtime is that of these bytes.
    A file replaced mid-read would otherwise pair its old contents with the
    new file's mtime and pass for fresh. (None, stat) when it changed during
    the read; (None, None) when it could not be read at all."""
    try:
        before = path.stat()
        raw = path.read_bytes()
        after = path.stat()
    except OSError:
        return None, None

    def identity(st: os.stat_result) -> tuple[int, int, int]:
        return st.st_size, st.st_mtime_ns, st.st_ino
    if identity(before) != identity(after) or len(raw) != after.st_size:
        return None, after
    return raw, after


def _gate_data(raw: bytes) -> dict | None:
    """The gate file's contents as a JSON object with a boolean "ok", or None
    when they cannot be read as one (half-written, not JSON, no boolean
    "ok")."""
    try:
        data = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return None
    if not isinstance(data, dict) or not isinstance(data.get("ok"), bool):
        return None
    return data


def _gate_head_is(data: dict, head: str | None) -> bool:
    """True when no head is asked for, or the run was made on it (gate.head)."""
    if head is None:
        return True
    gate = data.get("gate")
    return isinstance(gate, dict) and gate.get("head") == head


def _modified_after(path: Path, since: datetime | None) -> bool:
    return since is None or _stamped_after(path.stat(), since)


def _stamped_after(st: os.stat_result, since: datetime | None) -> bool:
    if since is None:
        return True
    return datetime.fromtimestamp(st.st_mtime, tz=timezone.utc) > since


def _review_done(path: Path, since: datetime | None = None) -> bool:
    """True when the review file's last non-empty line is exactly REVIEW_DONE."""
    if not path.is_file() or not _modified_after(path, since):
        return False
    lines = [line.strip() for line in path.read_text(encoding="utf-8", errors="replace").splitlines()]
    lines = [line for line in lines if line]
    return bool(lines) and lines[-1] == "REVIEW_DONE"


def _gate_pair(text: str) -> tuple[Path, Path]:
    """--gate <worktree>=<json>, split at the first '='."""
    worktree, sep, gate_json = text.partition("=")
    if not sep or not worktree or not gate_json:
        raise argparse.ArgumentTypeError(f"{text!r}: expected <worktree>=<json>")
    return Path(worktree), Path(gate_json)


def _combined(comment: str | None, file: str | None) -> str | None:
    """The worker's verdict from the status comment's token and the gate file.

    The comment's WORKER_DONE token alone decides blocked, and is what says ok.
    A gate file can only veto an ok: a gate run made mid-slice writes ok:false
    while the worker is still fixing the slice (#581, 2026-12-07), and that must
    not end the wait. A comment that is not done yet holds the wait whatever
    the file says.
    """
    if comment == "ok":
        return file if file in ("ok", "blocked") else None
    return comment


def _file_state(args, since, start_head) -> GateState:
    """_gate_file_state for --file: fresh means modified after --since and,
    with --new-head, a run on a HEAD that moved past the start. A failed HEAD
    read raises CalledProcessError: the caller says what that means for it."""
    if start_head is None:
        return _gate_file_state(args.file, since, None)
    head = _head(args.new_head)
    if head == start_head:
        # An absent or older file is the better reason; else the HEAD's.
        why_not = _gate_file_state(args.file, since, None)[1]
        return None, why_not or f"{args.new_head} has no commit since this wait started", None
    return _gate_file_state(args.file, since, head)


def _file_read(args, since, start_head) -> GateState | None:
    """--file's state this round, or None when it was not read: no --file, or
    the HEAD read failed."""
    if args.file is None:
        return None
    try:
        return _file_state(args, since, start_head)
    except subprocess.CalledProcessError as exc:
        # Only this round: an ok waits for the file, and the next round
        # reads HEAD again.
        print(f"wait_worker: reading HEAD of {args.new_head} failed ({exc.stderr.strip()[:200]}); "
              f"the gate file does not count this round", file=sys.stderr)
        return None


def _gate_for_report(args, since, start_head,
                     state: GateState | None) -> tuple[str | None, dict | None]:
    """(note, data) for the report on --file. state is the read that decided
    the verdict, when the file decided it; else the file is read once now (the
    comment alone said blocked). data is the run whose failed rows the report
    prints; note, when the file is not a fresh run, the one line it prints
    instead. Called once, at exit: nothing is retried here."""
    if state is None:
        try:
            state = _file_state(args, since, start_head)
        except subprocess.CalledProcessError as exc:
            return (f"(gate file not checked: reading HEAD of {args.new_head} failed: "
                    f"{exc.stderr.strip()[:200]})"), None
    verdict, why_not, data = state
    if verdict is not None:
        return None, data
    if why_not == "missing":
        return f"(no gate file at {args.file})", None
    if why_not in (_UNREADABLE, _CHANGING):
        return f"(gate file at {args.file} {why_not})", None
    return f"(gate file is not fresh for this wait: {why_not})", None


def _worker_event(args, since, start_head) -> tuple[str | None, GateState | None]:
    """(verdict, state): the worker's verdict this round, and the gate file's
    state when the file was read to reach it (None when it was not).

    With --issue, the comment decides (see _combined). Without it the gate
    file is the only signal and decides both ways.
    """
    if args.issue is None:
        state = _file_read(args, since, start_head)
        return (state[0] if state else None), state
    # One failed read is not a verdict: GitHub answers 5xx for minutes
    # at a time (2026-10-07), and a crash here looked like a finished
    # worker to whoever only read the exit of a pipeline. The deadline
    # still bounds an outage that never ends.
    try:
        comment_verdict = _verdict_from_comment(args.issue, args.marker, since)
    except subprocess.CalledProcessError as exc:
        print(f"wait_worker: reading #{args.issue} failed ({exc.stderr.strip()[:200]}); retrying",
              file=sys.stderr)
        return None, None
    if args.file is None or comment_verdict != "ok":
        return comment_verdict, None
    # The file is read after the comment, never before: a worker reruns the
    # gate and then writes ok, so a sample taken first can be the red run
    # its green one replaced, and would veto the ok that followed it.
    state = _file_read(args, since, start_head)
    return _combined(comment_verdict, state[0] if state else None), state


# A real Markdown heading: 1 to 6 '#' then whitespace ("#581 ..." is not one).
_HEADING = re.compile(r"^#{1,6}\s")


def _section(body: str, heading: str) -> str | None:
    """The text under a `### <heading>` line, up to the next heading, the
    WORKER_DONE token or a // signature; None when there is no such section."""
    lines = body.splitlines()
    for i, line in enumerate(lines):
        if line.strip().lower() == f"### {heading}".lower():
            out = []
            for later in lines[i + 1:]:
                text = later.strip()
                if _HEADING.match(text) or text in ("WORKER_DONE: ok", "WORKER_DONE: blocked") \
                        or _SIGNATURE.match(text):
                    break
                out.append(later.rstrip())
            return "\n".join(out).strip() or None
    return None


def _status_body(issue: int, marker: str) -> str | None:
    for body, _updated_at, _comment_id in _comment_bodies(issue):
        if body.startswith(marker):
            return body
    return None


def _failed_rows(data: dict) -> list[str]:
    """One entry per check with "passed": false in a slice_verify --json run
    (the dict the verdict read): its label, detail and notes."""
    checks = data.get("checks")
    if not isinstance(checks, list):
        return []
    rows = []
    for check in checks:
        if not isinstance(check, dict) or check.get("passed") is not False or check.get("skipped"):
            continue
        row = f"{check.get('label', '?')}: {check.get('detail', '')}".rstrip(": ")
        for note in check.get("notes") or []:
            row += f"\n    {note}"
        rows.append(row)
    return rows


def _report(verdict: str, issue: int | None, marker: str | None, gate_file: Path | None,
            gate_note: str | None = None, gate_data: dict | None = None) -> None:
    """On stderr, so stdout stays the one line naming the event: the worker's
    `### Blocked because` and `### For the operator` sections, and the gate
    rows that failed, from gate_data: the run that decided, never a new read
    of gate_file. gate_note, when given, is printed instead of the rows: the
    file is absent, not a gate run, not fresh for this wait, changed while it
    was read, or its HEAD could not be read (_gate_for_report)."""
    if issue is not None and marker:
        try:
            body = _status_body(issue, marker)
        except subprocess.CalledProcessError as exc:
            print(f"wait_worker: reading #{issue} for the report failed ({exc.stderr.strip()[:200]})",
                  file=sys.stderr)
            body = None
        if body is not None:
            # The token that counts is the last line, as for the verdict: an
            # earlier quoted "WORKER_DONE: blocked" is not what the worker said.
            said_blocked = _verdict_from_text(body) == "blocked"
            if verdict == "blocked" and said_blocked:
                print("--- Blocked because ---", file=sys.stderr)
                print(_section(body, "Blocked because")
                      or "(the status comment has no `### Blocked because` section)",
                      file=sys.stderr)
            elif verdict == "blocked" and gate_file is not None:
                print(f"--- Worker said ok; gate file {gate_file} says ok:false ---",
                      file=sys.stderr)
            decisions = _section(body, "For the operator")
            if decisions:
                print("--- For the operator ---", file=sys.stderr)
                print(decisions, file=sys.stderr)
    if verdict == "blocked" and gate_file is not None:
        print(f"--- Gate rows with passed: false ({gate_file}) ---", file=sys.stderr)
        if gate_note is not None:
            print(gate_note, file=sys.stderr)
        else:
            rows = _failed_rows(gate_data) if gate_data is not None else []
            print("\n".join(rows) if rows else "(none: the file has no failed check rows)",
                  file=sys.stderr)


def _gate_event(worktree: Path, gate_json: Path, start_head: str,
                since: datetime | None) -> tuple[str | None, dict | None]:
    """(ok/blocked, the run read) once the worktree's HEAD moved and the JSON
    is a run on it; (None, None) until then."""
    try:
        head = _head(worktree)
    except subprocess.CalledProcessError as exc:
        print(f"wait_worker: reading HEAD of {worktree} failed ({exc.stderr.strip()[:200]}); retrying",
              file=sys.stderr)
        return None, None
    if head == start_head:
        return None, None
    verdict, _why_not, data = _gate_file_state(gate_json, since, head)
    return verdict, data


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--issue", type=int)
    p.add_argument("--marker", help="the status comment's first line")
    p.add_argument("--file", type=Path, help='JSON file with a boolean "ok"')
    p.add_argument("--gate", type=_gate_pair, action="append", default=[], metavar="WORKTREE=JSON",
                   help="fires once WORKTREE's HEAD moves and JSON's gate.head is the new HEAD; "
                        "repeatable")
    p.add_argument("--review", type=Path, action="append", default=[], metavar="FILE",
                   help="fires when FILE's last non-empty line is exactly REVIEW_DONE; repeatable")
    p.add_argument("--clear-done", action="store_true",
                   help="at start, drop the status comment's trailing WORKER_DONE line")
    p.add_argument("--no-wait", action="store_true",
                   help="with --clear-done: clear the token and exit, waiting for nothing "
                        "(0 cleared or nothing to clear, 2 the edit failed or the arguments "
                        "were refused)")
    p.add_argument("--since", metavar="ISO-8601",
                   help="the comment and every file count only if updated after this instant; "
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
    use_worker = use_comment or args.file is not None
    if args.no_wait and not args.clear_done:
        p.error("--no-wait only goes with --clear-done")
    if args.no_wait and (args.file is not None or args.gate or args.review
                         or args.since is not None):
        p.error("--no-wait waits for nothing: drop --file, --gate, --review and --since")
    if not use_worker and not args.gate and not args.review:
        p.error("pass --issue and --marker, --file, --gate or --review")
    if args.clear_done and not use_comment:
        p.error("--clear-done needs --issue and --marker")
    if args.new_head is not None and args.file is None:
        p.error("--new-head needs --file")
    since = None
    if args.since is not None:
        since = _instant(args.since)
        if since is None:
            p.error(f"--since {args.since!r} is not an ISO-8601 instant with an offset")
    # Every HEAD is sampled now, so start the waiter before the worker can
    # commit: a commit made before this line is the start, not the move.
    start_head = None
    if args.new_head is not None:
        try:
            start_head = _head(args.new_head)
        except subprocess.CalledProcessError as exc:
            p.error(f"--new-head {args.new_head}: {exc.stderr.strip()}")
    gate_starts = []
    for worktree, _gate_json in args.gate:
        try:
            gate_starts.append(_head(worktree))
        except subprocess.CalledProcessError as exc:
            p.error(f"--gate {worktree}: {exc.stderr.strip()}")
    if args.clear_done:
        try:
            print(f"wait_worker: {_clear_done(args.issue, args.marker)}", file=sys.stderr)
        except subprocess.CalledProcessError as exc:
            # A token left in place would end the wait on the old verdict.
            print(f"wait_worker: --clear-done failed ({(exc.stderr or '').strip()[:200]})", file=sys.stderr)
            return 2
        if args.no_wait:
            return 0
    deadline = time.monotonic() + args.timeout
    while True:
        # The first event in argument order wins a round where several fire.
        if use_worker:
            verdict, state = _worker_event(args, since, start_head)
            if verdict is not None:
                print(f"WORKER_DONE: {verdict}", flush=True)
                # When the comment alone decided, the file may be absent or a
                # previous run's: its rows are shown only if it passes the
                # same freshness checks the verdict would have applied.
                note, data = (_gate_for_report(args, since, start_head, state)
                              if args.file is not None else (None, None))
                _report(verdict, args.issue, args.marker, args.file, note, data)
                return 0 if verdict == "ok" else 1
        for (worktree, gate_json), gate_start in zip(args.gate, gate_starts):
            verdict, data = _gate_event(worktree, gate_json, gate_start, since)
            if verdict is not None:
                print(f"GATE_DONE: {verdict} {worktree}={gate_json}", flush=True)
                _report(verdict, None, None, gate_json, None, data)
                return 0 if verdict == "ok" else 1
        for review in args.review:
            if _review_done(review, since):
                print(f"REVIEW_DONE: {review}")
                return 0
        if time.monotonic() >= deadline:
            print(f"TIMEOUT: nothing fired in {args.timeout:g}s")
            return 3
        time.sleep(args.interval)


if __name__ == "__main__":
    raise SystemExit(main())
