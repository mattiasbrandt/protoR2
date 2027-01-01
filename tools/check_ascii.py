#!/usr/bin/env python3
"""Non-ASCII characters on the lines a branch adds to src/, include/, tools/ and
astropixels/.

CLAUDE.md asks for ASCII punctuation in what agents write, and a literal
U+2014 in a log string still shipped (#586) because nothing read for it
before the slice gate. This is the seconds-long read `make precheck` runs.

What it reads: the diff of the working tree against the merge base of
--base and HEAD, so committed and uncommitted edits both count, plus every
line of an untracked, not-ignored file under those directories. A line that
was already there is not this branch's to answer for, and a renamed file is
paired with its old self (-M) rather than counted as all new. A `\\uNNNN`
escape is ASCII text, so it passes: that is the way to write such a
character where the code needs one.

Bytes are read, not decoded, so a file that is not UTF-8 is reported rather
than raising. An untracked file that is binary (git's diff shows no lines
for a tracked binary) or is not a regular file is skipped and named. Exit 0
clean, 1 with findings, 2 when git fails or a file cannot be read (#594).
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import unicodedata
from pathlib import Path

PATHS = ("src", "include", "tools", "astropixels")
HUNK_RE = re.compile(rb"^@@ -\d+(?:,\d+)? \+(\d+)(?:,\d+)? @@")


class GitError(RuntimeError):
    pass


class ReadError(RuntimeError):
    pass


def git(repo: Path, *args: str) -> bytes:
    proc = subprocess.run(["git", "-C", str(repo), "-c", "core.quotePath=false", *args],
                          capture_output=True)
    if proc.returncode:
        raise GitError(f"git {' '.join(args)}: {proc.stderr.decode(errors='replace').strip()}")
    return proc.stdout


def added_lines(diff: bytes):
    """(path, line number, line bytes) for each `+` line of a -U0 diff.

    A file's header runs from `diff --git` to its first `@@`; inside a hunk a
    line that starts `+++` is an added line beginning `++`, not a header."""
    path, line_no, in_hunk = None, 0, False
    for raw in diff.split(b"\n"):
        if raw.startswith(b"diff --git "):
            path, in_hunk = None, False
        elif not in_hunk and raw.startswith(b"+++ "):
            # git ends the name with a TAB when the path holds a space.
            name = raw[4:].rstrip(b"\t")
            path = None if name == b"/dev/null" else name[2:].decode("utf-8", "replace")
        elif m := HUNK_RE.match(raw):
            line_no, in_hunk = int(m.group(1)), True
        elif in_hunk and raw.startswith(b"+"):
            if path is not None:
                yield path, line_no, raw[1:]
            line_no += 1
        # `-` lines and "\ No newline at end of file" do not move the new side.


def untracked_lines(repo: Path, skipped: list[str]):
    """Every line of each untracked, not-ignored file under PATHS.

    A symlink or anything else that is not a regular file has no source
    lines to read, and a NUL in the first 8000 bytes (git's own binary test)
    makes it binary, which git's diff would show no lines for if it were
    tracked. Each such file is appended to `skipped` so the caller names it.
    An unreadable file raises ReadError rather than passing unread."""
    out = git(repo, "ls-files", "--others", "--exclude-standard", "-z", "--", *PATHS)
    for name in filter(None, out.split(b"\0")):
        path = name.decode("utf-8", "replace")
        full = repo / path
        if full.is_symlink() or not full.is_file():
            skipped.append(f"{path} (not a regular file)")
            continue
        try:
            data = full.read_bytes()
        except OSError as e:
            raise ReadError(f"cannot read {path}: {e.strerror or e}") from None
        if b"\0" in data[:8000]:
            skipped.append(f"{path} (binary)")
            continue
        for i, line in enumerate(data.split(b"\n"), 1):
            yield path, i, line


def offenders(line: bytes) -> list[str]:
    """Each non-ASCII character of a line, as U+XXXX NAME (or a stray byte)."""
    if line.isascii():
        return []
    found = []
    for ch in line.decode("utf-8", "surrogateescape"):
        if ord(ch) < 0x80:
            continue
        if 0xDC80 <= ord(ch) <= 0xDCFF:  # a byte that is not valid UTF-8
            found.append(f"byte 0x{ord(ch) - 0xDC00:02X} (not UTF-8)")
        else:
            found.append(f"U+{ord(ch):04X} {unicodedata.name(ch, 'UNNAMED')}")
    return found


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--base", default="origin/main",
                    help="branch the work forks from; lines since its merge base with HEAD are read "
                         "(default origin/main)")
    ap.add_argument("--repo", default=".", help="any directory in the repository (default .)")
    a = ap.parse_args(argv)
    try:
        repo = Path(git(Path(a.repo), "rev-parse", "--show-toplevel").decode().strip())
        fork = git(repo, "merge-base", a.base, "HEAD").decode().strip()
        diff = git(repo, "diff", "-U0", "-M", "--no-color", "--no-ext-diff",
                   "--src-prefix=a/", "--dst-prefix=b/", fork, "--", *PATHS)
        skipped: list[str] = []
        lines = list(added_lines(diff)) + list(untracked_lines(repo, skipped))
    except (GitError, ReadError) as e:
        print(f"check_ascii: {e}", file=sys.stderr)
        return 2
    for what in skipped:
        print(f"check_ascii: skipped untracked {what}")
    bad = 0
    for path, line_no, line in lines:
        for what in offenders(line):
            print(f"{path}:{line_no}: {what}")
            bad += 1
    where = ", ".join(p + "/" for p in PATHS)
    if bad:
        print(f"check_ascii: {bad} non-ASCII character(s) on lines added to {where} since "
              f"{fork[:8]} ({a.base}). Write ASCII punctuation, or a \\uNNNN escape where "
              "the code needs the character.")
        return 1
    print(f"check_ascii: ok, {len(lines)} added line(s) in {where} since {fork[:8]} ({a.base})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
