#!/usr/bin/env python3
"""Render a worker prompt from the coordinate-epic brief template.

    python3 tools/make_brief.py --issue <n> --slug <s> --worktree <path> --base <branch> [--out FILE]

Fills {ISSUE}, {WORKTREE}, {BASE}, {PIN_MARKER} (`<!-- coordinator-pin-<s> -->`),
{STATUS_MARKER} (`<!-- worker-status-<n>-<s> -->`) and {GATE_JSON}
(`/tmp/slice-<s>.json`, the gate block tools/accept_slice.py reads) in the part of
.claude/skills/coordinate-epic/worker-brief.md below its first `---` rule, and
writes the result to --out (default /tmp/brief-<s>.md).

Why: briefs were made by copying the previous one and running sed over the old
dispatch's spellings; one missed spelling sends a worker to another slice's pin
or makes it post under another slice's status marker (#470).

The tool refuses to write a brief that still holds a {...} placeholder. The one
exception is gh's own {owner} and {repo}, which gh fills when the worker runs
the command.

    python3 tools/make_brief.py --review --issue <n> --slug <s> --worktree <path> --base <branch> \
        --focus <file> [--out FILE]

renders the slice reviewer's prompt from reviewer-brief.md instead: the
read-only rules, the reading list, the diff command, the spec and the bar are
fixed, {REVIEW_FILE} is `/tmp/review-<n>.md`, and the --focus file's two
sections ("## What the slice does", "## Check specifically") fill
{SLICE_DOES} and {CHECK_SPECIFICALLY}. Default --out /tmp/brief-review-<s>.md.
Reviewer briefs used to be copied from the previous one by hand.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SKILL_DIR = ROOT / ".claude" / "skills" / "coordinate-epic"
TEMPLATE = SKILL_DIR / "worker-brief.md"
REVIEW_TEMPLATE = SKILL_DIR / "reviewer-brief.md"
# The --focus file's two headings, in this order; each fills one placeholder.
FOCUS_SECTIONS = (("what the slice does", "{SLICE_DOES}"),
                  ("check specifically", "{CHECK_SPECIFICALLY}"))
FOCUS_HEADING_RE = re.compile(r"^#+\s*(.+?)\s*$")

# A slug lands inside an HTML comment and inside a --jq string literal, so
# quotes, whitespace and "--" are refused rather than escaped.
SLUG_RE = re.compile(r"^[a-z0-9]+(?:-[a-z0-9]+)*$")
PLACEHOLDER_RE = re.compile(r"\{[A-Za-z_][A-Za-z0-9_]*\}")
GH_PLACEHOLDERS = {"{owner}", "{repo}"}
RULE = "\n---\n"


def pin_marker(slug: str) -> str:
    return f"<!-- coordinator-pin-{slug} -->"


def status_marker(issue: int, slug: str) -> str:
    return f"<!-- worker-status-{issue}-{slug} -->"


def leftover_placeholders(text: str) -> list[str]:
    return sorted({m for m in PLACEHOLDER_RE.findall(text) if m not in GH_PLACEHOLDERS})


def gate_json(slug: str) -> str:
    return f"/tmp/slice-{slug}.json"


def review_file(issue: int) -> str:
    return f"/tmp/review-{issue}.md"


def render(template: str, *, issue: int, slug: str, worktree: str, base: str) -> str:
    """Return the brief: the template body below its first rule, filled."""
    if RULE not in template:
        raise ValueError("template has no '---' rule separating the header from the brief")
    body = template.split(RULE, 1)[1].lstrip("\n")
    values = {
        "{ISSUE}": str(issue),
        "{WORKTREE}": worktree,
        "{BASE}": base,
        "{PIN_MARKER}": pin_marker(slug),
        "{STATUS_MARKER}": status_marker(issue, slug),
        "{GATE_JSON}": gate_json(slug),
        "{REVIEW_FILE}": review_file(issue),
    }
    for key, value in values.items():
        body = body.replace(key, value)
    return body


def focus_sections(text: str) -> dict[str, str]:
    """The --focus file's sections: {placeholder: text}. Raises ValueError
    naming what is missing when a heading is absent or its section empty."""
    wanted = dict(FOCUS_SECTIONS)
    found: dict[str, list[str]] = {}
    current = None
    for line in text.splitlines():
        heading = FOCUS_HEADING_RE.match(line)
        if heading:
            current = wanted.get(heading.group(1).lower())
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

    template = args.template or (REVIEW_TEMPLATE if args.review else TEMPLATE)
    brief = render(template.read_text(encoding="utf-8"), issue=args.issue,
                   slug=args.slug, worktree=worktree, base=args.base)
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
