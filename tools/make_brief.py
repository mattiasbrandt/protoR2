#!/usr/bin/env python3
"""Render a worker prompt from the coordinate-epic brief template.

    python3 tools/make_brief.py --issue <n> --slug <s> --worktree <path> --base <branch> \
        [--tests-first] [--out FILE]

Fills {ISSUE}, {WORKTREE}, {BASE}, {PIN_MARKER} (`<!-- coordinator-pin-<s> -->`),
{STATUS_MARKER} (`<!-- worker-status-<n>-<s> -->`), {GATE_JSON}
(`/tmp/slice-<s>.json`, the gate block tools/accept_slice.py reads) and
{FENCED} (below) in the part of
.claude/skills/coordinate-epic/worker-brief.md below its first `---` rule, and
writes the result to --out (default /tmp/brief-<s>.md).

It also reads the issue's pinned coordinator comment (the one starting with
the pin marker) and refuses without one, or when that pin has no `--fenced`
line. The line is slice_verify's own flag: `--fenced <pathspecs>`,
comma-separated, on a line of its own, repeatable, and a bare `--fenced` for a
slice with no fences. The pathspecs go into the brief's gate command as
`--fenced '<a>,<b>'` ({FENCED}), so the gate rejects an edit to a fenced path
rather than a prose fence the worker may not read (#543's pin had a
"### Fences" paragraph and its gate ran with none). When those fences cover
data/web_api.js and the issue body declares a new Setting, it warns: the
Setting's SETTING_WORDS line lives there (#579 was blocked on it).

Why: briefs were made by copying the previous one and running sed over the old
dispatch's spellings; one missed spelling sends a worker to another slice's pin
or makes it post under another slice's status marker (#470).

The tool refuses to write a brief that still holds a {...} placeholder. The one
exception is gh's own {owner} and {repo}, which gh fills when the worker runs
the command.

--tests-first picks between the two texts of each `{IF_TESTS_FIRST}` /
`{ELSE}` / `{END_IF}` block in the template: the flag keeps the first part
(write the named tests first), and without it the second part stays (#464's
"do not add a test"). When to pass it is coordinate-epic SKILL.md's rule
(Assignment). Both texts live in the template, so a brief never needs a
hand-edited override block (#605). The blocks are read line by line, each
marker alone on its line, and a block out of order (a missing `{ELSE}` or
`{END_IF}`, a marker with no block open, a block inside a block) is refused,
naming the line, in both modes. A marker that shares its line with other text
is not read as one; it stays in the brief as a {...} placeholder, and the
refusal above covers it.

    python3 tools/make_brief.py --review --issue <n> --slug <s> --worktree <path> --base <branch> \
        --focus <file> [--out FILE]

renders the slice reviewer's prompt from reviewer-brief.md instead: the
read-only rules, the reading list, the diff command, the spec and the bar are
fixed, {REVIEW_FILE} is `/tmp/review-<n>-<s>.md`, and the --focus file's two
sections ("## What the slice does", "## Check specifically") fill
{SLICE_DOES} and {CHECK_SPECIFICALLY}. Default --out /tmp/brief-review-<s>.md.
Reviewer briefs used to be copied from the previous one by hand.
"""

from __future__ import annotations

import argparse
import base64
import fnmatch
import json
import re
import shlex
import subprocess
import sys
from pathlib import Path

import setting_declarations

ROOT = Path(__file__).resolve().parents[1]
SKILL_DIR = ROOT / ".claude" / "skills" / "coordinate-epic"
TEMPLATE = SKILL_DIR / "worker-brief.md"
REVIEW_TEMPLATE = SKILL_DIR / "reviewer-brief.md"
# The --focus file's two headings, in this order; each fills one placeholder.
FOCUS_SECTIONS = (("what the slice does", "{SLICE_DOES}"),
                  ("check specifically", "{CHECK_SPECIFICALLY}"))
# Markdown needs a space after the hashes: "#584: with ..." is a sentence
# that opens with an issue number, not a heading (#592).
FOCUS_HEADING_RE = re.compile(r"^(#+)\s+(.+?)\s*$")

# A slug lands inside an HTML comment and inside a --jq string literal, so
# quotes, whitespace and "--" are refused rather than escaped.
SLUG_RE = re.compile(r"^[a-z0-9]+(?:-[a-z0-9]+)*$")
PLACEHOLDER_RE = re.compile(r"\{[A-Za-z_][A-Za-z0-9_]*\}")
GH_PLACEHOLDERS = {"{owner}", "{repo}"}
RULE = "\n---\n"
IF_MARKER, ELSE_MARKER, END_MARKER = "{IF_TESTS_FIRST}", "{ELSE}", "{END_IF}"


def pin_marker(slug: str) -> str:
    return f"<!-- coordinator-pin-{slug} -->"


def status_marker(issue: int, slug: str) -> str:
    return f"<!-- worker-status-{issue}-{slug} -->"


def leftover_placeholders(text: str) -> list[str]:
    return sorted({m for m in PLACEHOLDER_RE.findall(text) if m not in GH_PLACEHOLDERS})


def gate_json(slug: str) -> str:
    return f"/tmp/slice-{slug}.json"


# A pin line carrying slice_verify's flag: "--fenced", "--fenced a,b" or
# "--fenced=a,b", optionally inside one pair of backticks.
FENCED_LINE_RE = re.compile(r"^--fenced(?:[ =](.*))?$")


# A ticket that declares a Setting says so in words, in any case. The macro
# half of the match is setting_declarations.setting_macros(), read when needed.
# A plural and one word between count too: "two new Settings", "a new droid
# Setting".
NEW_SETTING_WORDS_RE = re.compile(r"\b(?:new|member)\s+(?:\w+\s+)?settings?\b",
                                  re.IGNORECASE)
# Where a Setting's operator words live (tools/check_setting_words.py).
SETTING_WORDS_FILE = "data/web_api.js"


class PinError(Exception):
    """The pin is missing, unreadable or carries no usable --fenced line."""


def _comment_bodies(issue: int) -> list[str]:
    """Every comment body on the issue, oldest first."""
    proc = subprocess.run(
        ["gh", "api", "--paginate", f"repos/{{owner}}/{{repo}}/issues/{issue}/comments",
         "--jq", ".[] | .body | @base64"],
        capture_output=True, text=True, cwd=ROOT,
    )
    if proc.returncode != 0:
        raise PinError(f"reading the comments of #{issue} failed: {proc.stderr.strip()[:300]}")
    return [base64.b64decode(line).decode("utf-8") for line in proc.stdout.split() if line]


def fences_from_pin(body: str) -> list[str]:
    """The pathspecs of every --fenced line in a pin, in order. Raises
    PinError when there is no such line or one cannot be read."""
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
            raise PinError(f"pin line {raw.strip()!r}: {err}") from err
        if len(words) > 1:
            raise PinError(f"pin line {raw.strip()!r}: separate pathspecs with commas, not "
                           "spaces (slice_verify reads one comma-separated value per --fenced)")
        fences += [spec for word in words for spec in word.split(",") if spec]
    if not found:
        raise PinError("the pin has no --fenced line")
    return fences


def pin_fences(issue: int, slug: str) -> list[str]:
    """The slice's fences from its pin on the issue; PinError says how to fix it."""
    marker = pin_marker(slug)
    pins = [body for body in _comment_bodies(issue) if body.startswith(marker)]
    line = ("a line of its own `--fenced <comma-separated pathspecs>`, or a bare `--fenced`"
            " when nothing is fenced")
    if not pins:
        raise PinError(f"no comment on #{issue} starts with {marker}: post the pin first,"
                       f" starting with that marker and carrying {line}")
    if len(pins) > 1:
        raise PinError(f"{len(pins)} comments on #{issue} start with {marker}; keep one pin")
    try:
        return fences_from_pin(pins[0])
    except PinError as err:
        raise PinError(f"#{issue} {marker}: {err}. Fix: give the pin {line}") from err


def _issue_body(issue: int) -> str:
    """The issue's body, for the checks that read what the ticket declares."""
    proc = subprocess.run(
        ["gh", "api", f"repos/{{owner}}/{{repo}}/issues/{issue}", "--jq", ".body"],
        capture_output=True, text=True, cwd=ROOT,
    )
    if proc.returncode != 0:
        raise PinError(f"reading the body of #{issue} failed: {proc.stderr.strip()[:300]}")
    return proc.stdout


def fences_cover(fences: list[str], path: str) -> bool:
    """True when one of the pathspecs covers `path`, read the way the gate's
    `git diff -- <fences>` reads them: the path itself, a directory above it,
    or a glob (`data/*.js`; git's `*` crosses `/`, and so does fnmatch's).
    A leading `./` names the same path, and `.` or `./` alone covers every
    path, as it does for git."""
    for raw in fences:
        if raw.rstrip("/") == ".":
            return True
        spec = raw[2:] if raw.startswith("./") else raw
        spec = spec.rstrip("/")
        if not spec.strip("/"):
            continue
        if path == spec or path.startswith(spec + "/") or fnmatch.fnmatchcase(path, spec):
            return True
    return False


def declares_setting(body: str) -> bool:
    """True when the body names a Setting helper (droid or audio, every one
    tools/setting_declarations.py reads from src/config_settings.cpp) or says
    "new Setting" / "member Setting"."""
    macros = "|".join(map(re.escape, setting_declarations.setting_macros()))
    return bool(NEW_SETTING_WORDS_RE.search(body)
                or (macros and re.search(rf"\bPA_(?:{macros})\(", body)))


def setting_words_warning(issue: int, body: str, fences: list[str]) -> str | None:
    """Why the brief may block its worker, or None.

    A new Setting needs its SETTING_WORDS line in data/web_api.js, or
    tools/check_setting_words.py fails the gate; a pin that fences that file
    leaves the worker no way through. That is what blocked #579.
    """
    if not fences_cover(fences, SETTING_WORDS_FILE) or not declares_setting(body):
        return None
    return (f"#{issue} declares a new Setting and the pin fences {SETTING_WORDS_FILE}: a Setting"
            f" needs its SETTING_WORDS line there (tools/check_setting_words.py), so unfence it"
            " or take the Setting out of the slice")


def fenced_args(fences: list[str]) -> str:
    """The gate command's --fenced argument, with its leading space, or ''.
    slice_verify's argparse refuses a bare --fenced, so none means none."""
    return f" --fenced {shlex.quote(','.join(fences))}" if fences else ""


def review_file(issue: int, slug: str) -> str:
    """The review a slice's reviewer writes: one per slice, because two slices
    of one issue shared /tmp/review-<n>.md and #605's were renamed by hand."""
    return f"/tmp/review-{issue}-{slug}.md"


def pick_tests_first(body: str, tests_first: bool, line_offset: int = 0) -> str:
    """Keep one part of each --tests-first block: the first with the flag,
    the second without. Read line by line rather than by pattern, because a
    pattern let a block missing one marker run on into the next block and
    drop the text between them in one of the two modes (#605 review F1).
    Raises ValueError naming the line of the first marker out of order; line
    numbers count from the body's first line, below the `---` rule, plus
    `line_offset` (the header's line count) so they match the template file."""
    out: list[str] = []
    part, opened = None, 0  # part: None outside a block, else "first" or "second"
    for number, line in enumerate(body.splitlines(keepends=True), 1 + line_offset):
        marker = line.rstrip("\n")
        if marker == IF_MARKER:
            if part is not None:
                raise ValueError(f"line {number}: {IF_MARKER} inside the block opened on line"
                                 f" {opened}; close that one with {END_MARKER} first")
            part, opened = "first", number
        elif marker == ELSE_MARKER:
            if part != "first":
                where = (f"a second {ELSE_MARKER} in the block opened on line {opened}"
                         if part else f"{ELSE_MARKER} with no {IF_MARKER} open")
                raise ValueError(f"line {number}: {where}")
            part = "second"
        elif marker == END_MARKER:
            if part is None:
                raise ValueError(f"line {number}: {END_MARKER} with no {IF_MARKER} open")
            if part == "first":
                raise ValueError(f"line {number}: the block opened on line {opened} has no"
                                 f" {ELSE_MARKER} before its {END_MARKER}")
            part = None
        elif part is None or (part == "first") == tests_first:
            out.append(line)
    if part is not None:
        raise ValueError(f"the block opened on line {opened} has no {END_MARKER}")
    return "".join(out)


def render(template: str, *, issue: int, slug: str, worktree: str, base: str,
           fences: list[str] | None = None, tests_first: bool = False) -> str:
    """Return the brief: the template body below its first rule, filled."""
    if RULE not in template:
        raise ValueError("template has no '---' rule separating the header from the brief")
    body = template.split(RULE, 1)[1].lstrip("\n")
    header_lines = template[:template.index(body)].count("\n")
    body = pick_tests_first(body, tests_first, header_lines)
    values = {
        "{ISSUE}": str(issue),
        "{WORKTREE}": worktree,
        "{BASE}": base,
        "{PIN_MARKER}": pin_marker(slug),
        "{STATUS_MARKER}": status_marker(issue, slug),
        "{GATE_JSON}": gate_json(slug),
        "{REVIEW_FILE}": review_file(issue, slug),
        "{FENCED}": fenced_args(fences or []),
    }
    for key, value in values.items():
        body = body.replace(key, value)
    return body


def focus_sections(text: str) -> dict[str, str]:
    """The --focus file's sections: {placeholder: text}. Raises ValueError
    naming what is missing when a heading is absent or its section empty."""
    wanted = dict(FOCUS_SECTIONS)
    found: dict[str, list[str]] = {}
    current, level = None, 0
    for line in text.splitlines():
        heading = FOCUS_HEADING_RE.match(line)
        # A section runs to the next heading at its own level or above; a
        # deeper heading ("### Safety") and its text belong to it.
        if heading and (current is None or len(heading.group(1)) <= level):
            current = wanted.get(heading.group(2).lower())
            level = len(heading.group(1))
            if current is not None:
                found[current] = []
            continue
        if current is not None:
            found[current].append(line)
    sections = {key: "\n".join(found.get(key, [])).strip() for _, key in FOCUS_SECTIONS}
    missing = [f"'## {title[0].upper()}{title[1:]}'" for title, key in FOCUS_SECTIONS
               if not sections[key]]
    if missing:
        raise ValueError(f"the focus file needs text under {' and '.join(missing)}")
    return sections


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--issue", type=int, required=True)
    parser.add_argument("--slug", required=True, help="dispatch slug, e.g. 355rr")
    parser.add_argument("--worktree", required=True)
    parser.add_argument("--base", required=True, help="the epic's integration branch")
    parser.add_argument("--tests-first", action="store_true",
                        help="the ticket's criteria name a test: the brief says write them "
                             "first, in place of #464's no-test banner")
    parser.add_argument("--review", action="store_true",
                        help="render the slice reviewer's brief (reviewer-brief.md)")
    parser.add_argument("--focus", type=Path,
                        help="--review: the per-slice part, '## What the slice does' and "
                             "'## Check specifically'")
    parser.add_argument("--out", type=Path,
                        help="default /tmp/brief-<slug>.md, or /tmp/brief-review-<slug>.md")
    parser.add_argument("--template", type=Path, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)

    if args.issue <= 0:
        parser.error(f"--issue must be a positive issue number, got {args.issue}")
    if not SLUG_RE.match(args.slug):
        parser.error(f"--slug {args.slug!r}: use lowercase letters, digits and single hyphens")
    for name in ("worktree", "base"):
        value = getattr(args, name)
        if not value.strip() or PLACEHOLDER_RE.search(value):
            parser.error(f"--{name} {value!r} is empty or holds a {{...}} placeholder")
    if args.review and args.focus is None:
        parser.error("--review needs --focus <file> with the slice's two sections")
    if args.focus is not None and not args.review:
        parser.error("--focus goes with --review")
    if args.tests_first and args.review:
        parser.error("--tests-first is for a worker brief, not --review")

    sections = {}
    worktree = args.worktree
    if args.review:
        try:
            sections = focus_sections(args.focus.read_text(encoding="utf-8"))
        except (OSError, ValueError) as err:
            print(f"make_brief: --focus {args.focus}: {err}", file=sys.stderr)
            return 1
        # The reviewer starts inside the worktree, where a relative path from
        # here names something else.
        worktree = str(Path(worktree).resolve())

    fences = []
    if not args.review:
        try:
            fences = pin_fences(args.issue, args.slug)
        except PinError as err:
            print(f"make_brief: refusing to write; {err}", file=sys.stderr)
            return 1
        # A warning, not a refusal: the coordinator may mean the fence. The body
        # is read only when the fence covers the file, so a gh failure never
        # reports "could not check" for a check that could not apply.
        if fences_cover(fences, SETTING_WORDS_FILE):
            try:
                warning = setting_words_warning(args.issue, _issue_body(args.issue), fences)
            except (PinError, OSError) as err:
                warning = f"could not check the ticket for a new Setting; {err}"
            if warning:
                print(f"make_brief: warning: {warning}", file=sys.stderr)

    template = args.template or (REVIEW_TEMPLATE if args.review else TEMPLATE)
    try:
        brief = render(template.read_text(encoding="utf-8"), issue=args.issue,
                       slug=args.slug, worktree=worktree, base=args.base, fences=fences,
                       tests_first=args.tests_first)
    except ValueError as err:
        print(f"make_brief: refusing to write; {template}: {err}", file=sys.stderr)
        return 1
    left = [p for p in leftover_placeholders(brief) if p not in sections]
    if left:
        print(f"make_brief: refusing to write; unfilled placeholders: {', '.join(left)}",
              file=sys.stderr)
        return 1
    # Last, so text in the focus file is never read as a placeholder.
    for key, value in sections.items():
        brief = brief.replace(key, value)

    default = f"/tmp/brief-review-{args.slug}.md" if args.review else f"/tmp/brief-{args.slug}.md"
    out = args.out or Path(default)
    out.write_text(brief, encoding="utf-8")
    print(out)
    return 0

if __name__ == "__main__":
    sys.exit(main())
