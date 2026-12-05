#!/usr/bin/env python3
"""Print how full a worker agent's context is, read from its Herdr pane.

The coordinator cannot see a worker's context fill; on 2026-12-05 the
operator noticed #543's worker at 91%, and it ran out about three-quarters of
the way through its slice. Claude Code's status line prints `ctx NN%`, and in
the Herdr TUI that line is readable without touching the agent:

    herdr agent read <name> --source recent-unwrapped --lines 20

This reads it, prints the percentage, and exits on the threshold:

    python3 tools/worker_context.py --agent w543pwm2 [--warn 80]

Exit 0 below --warn, 3 at or above it, 1 when the percentage cannot be read:
not in the Herdr TUI (HERDR_ENV=1), herdr failed, or the status line is
absent or cut short. A narrow pane ends the line in "ctx …" with no number;
that is reported as unreadable rather than guessed. Read-only: nothing is
sent to the agent.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys

_CTX_WORD = re.compile(r"\bctx\b")
_CTX_PCT = re.compile(r"\bctx (\d{1,3})%")
_MODEL = re.compile(r"\b(?:Fable|Opus|Sonnet|Haiku) \d")


def context_percent(text: str) -> int | None:
    """The percentage on the newest status line, else None.

    The status line is the one carrying the model and the ctx token. A chat
    line that mentions "ctx NN%" is not it, and never stands in for a status
    line that a narrow pane cut short.
    """
    for line in reversed(text.splitlines()):
        if _MODEL.search(line) and _CTX_WORD.search(line):
            m = _CTX_PCT.search(line)
            return int(m.group(1)) if m else None
    return None


def read_pane(agent: str) -> str:
    proc = subprocess.run(
        ["herdr", "agent", "read", agent, "--source", "recent-unwrapped", "--lines", "20"],
        capture_output=True, text=True,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"herdr agent read {agent} exited {proc.returncode}: "
                           f"{(proc.stderr or proc.stdout).strip()}")
    return proc.stdout


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--agent", required=True, help="the worker's Herdr agent name")
    p.add_argument("--warn", type=int, default=80, help="exit 3 at or above this percentage (default 80)")
    args = p.parse_args(argv)
    if os.environ.get("HERDR_ENV") != "1":
        print("worker_context: not in the Herdr TUI (HERDR_ENV=1); cannot read a pane", file=sys.stderr)
        return 1
    try:
        text = read_pane(args.agent)
    except RuntimeError as exc:
        print(f"worker_context: {exc}", file=sys.stderr)
        return 1
    pct = context_percent(text)
    if pct is None:
        print(f"worker_context: {args.agent}: no ctx percentage in the status line "
              f"(absent, or cut short by a narrow pane)", file=sys.stderr)
        return 1
    if pct >= args.warn:
        print(f"{args.agent} ctx {pct}% (at or above {args.warn}%)")
        return 3
    print(f"{args.agent} ctx {pct}%")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
