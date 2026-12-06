#!/usr/bin/env python3
"""Start an agent in a Herdr pane, inside its own memory-capped systemd scope.

Herdr is two products, and this runs under either: the Herdr TUI (`herdr`,
HERDR_ENV=1) into a pane you name with --pane, or the Herdr app (`hc`,
HC_TERMINAL_ID) into an `hc` terminal it starts and gives a pane (a new tab
by default, --place right|down beside you). The cap and its check are the
same in both.

Why this exists (2026-09-29): a worker ran one web test whose failing
assertion printed an entire mini_dom page, growing memory at about 1 GB/s.
Nothing bounded it, so the machine swapped until systemd-oomd killed the
terminal's whole cgroup, which held the Herdr server and every agent session,
twice. A per-agent scope turns that into one process killed inside its own
limit: measured the same evening, the runaway hit a 6 GB cap and the kernel
killed only `node`, while the pane's shell, the agent and the rest of the
machine carried on.

What it does, in order:
  1. starts `zsh` in the pane under `systemd-run --user --scope` with
     MemoryMax, MemorySwapMax=0 and OOMPolicy=continue (continue: the kernel
     kills the offending process and the scope - the agent - lives on),
  2. checks the scope is active with that MemoryMax, and refuses otherwise,
  3. runs `herdr agent start` in that shell, passing any agent arguments
     (e.g. `-- --resume <session-id>`); Herdr returns only once the agent is
     ready for input,
  4. with --brief PATH, submits "Read PATH in full, then carry it out end to
     end." as the first prompt (the brief itself is multi-KB and stays in its
     file, as worker dispatch always did), and returns once
     Herdr sees the agent working (or blocked on a question), not when the
     turn ends: `agent prompt --wait --until working --until blocked`. Herdr
     reports agent_prompt_stalled when the agent does not start within five
     seconds of the submission - the miss that, on 2026-09-13, left a worker
     idle with an empty input line after an exit-0 prompt.

In the Herdr app the order is different, because hc starts the program
itself: `hc run --bg` runs `systemd-run --user --scope ... <kind> [args]
[first prompt]` in a new terminal, so the agent is born inside the scope and
the brief is its first argument (hc's manual: a send to a booting agent can
be dropped, so the first task goes in the run). The scope check then runs on
the live terminal and kills it if the cap is not in place. The wait is for
hc's status.state to read working or blocked. The terminal outlives the
caller (--outlive-parent): a worker must not end with its coordinator.

In the TUI, --cwd without --pane makes the pane first: a new tab in your own
workspace, labelled --name, rooted at --cwd. `herdr tab create --workspace`
takes the workspace id (`wD`), not its label ("protoR2 - general"), which
does not resolve; this reads the id from your own pane ($HERDR_PANE_ID).

--prompt TEXT or --prompt-file FILE sends a follow-up (a rework, a fold-in,
"merge the base and re-run the gate") to an agent already running under
--name, and starts nothing. TEXT is sent as it is, a URL or "/compact"
included. FILE must exist and is sent as "Read FILE in full, then carry it
out end to end.". Which one is the caller's choice, never guessed from the
string, so a mistyped file path is refused rather than sent. It waits as the brief does, for `working` (or
`blocked`), since a plain `herdr agent prompt` reports idle or done for a
prompt that did land; on a stall it prints the agent's screen and does not
re-send. TUI only for now: the Herdr app path refuses.

Usage:
  python3 tools/herdr_capped_agent.py --pane w8:p82 --name w411w --brief /tmp/brief-411.md
  python3 tools/herdr_capped_agent.py --name w411w --cwd ../wt-411 --brief /tmp/brief-411.md   # TUI: new tab; app: new terminal
  python3 tools/herdr_capped_agent.py --pane w8:p82 --name w411w -- --resume <id>
  python3 tools/herdr_capped_agent.py --name w411w --prompt-file /tmp/rework-411.md
  python3 tools/herdr_capped_agent.py --name w411w --prompt "Merge the base and re-run the gate."

In the TUI the pane must be at an interactive shell prompt. Nothing here
edits a file.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pane_run import which_herdr  # noqa: E402

PROMPT_MARK = "❯"  # the zsh prompt glyph this machine's shells print


def run(cmd: list[str]) -> str:
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        # Herdr prints its JSON error on stderr (agent_not_ready, agent_not_found,
        # ...); a bare CalledProcessError traceback threw it away.
        raise SystemExit(f"[capped-agent] {' '.join(cmd[:4])} exited {proc.returncode}: "
                         f"{(proc.stderr or proc.stdout).strip()}")
    return proc.stdout


def pane_text(pane: str) -> str:
    return run(["herdr", "pane", "read", pane])


def wait_for_prompt(pane: str, timeout_s: float) -> None:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        tail = pane_text(pane).rstrip().splitlines()[-3:]
        if any(PROMPT_MARK in line for line in tail):
            return
        time.sleep(0.5)
    raise SystemExit(f"[capped-agent] pane {pane} showed no shell prompt within {timeout_s:.0f}s")


def create_tab(cwd: str, label: str) -> str:
    """A new tab in the caller's own workspace, rooted at cwd; its pane id."""
    own = os.environ.get("HERDR_PANE_ID")
    if not own:
        raise SystemExit("[capped-agent] no HERDR_PANE_ID to find your workspace; pass --pane")
    workspace = json.loads(run(["herdr", "pane", "get", own]))["result"]["pane"]["workspace_id"]
    created = json.loads(run(["herdr", "tab", "create", "--workspace", workspace,
                              "--cwd", os.path.abspath(cwd), "--label", label, "--no-focus"]))
    pane = created["result"]["root_pane"]["pane_id"]
    print(f"[capped-agent] tab {created['result']['tab']['tab_id']} ({label}) in {workspace}: pane {pane}")
    return pane


def follow_up_text(text: str | None = None, file: str | None = None) -> str:
    """--prompt-file becomes a pointer to the file, as the brief is; --prompt
    is sent as it is. Exactly one is given."""
    if file is not None:
        path = os.path.abspath(file)
        if not os.path.isfile(path):
            raise SystemExit(f"[capped-agent] no file at {path}")
        if os.path.getsize(path) == 0:
            raise SystemExit(f"[capped-agent] {path} is empty")
        return f"Read {path} in full, then carry it out end to end."
    if text is None or not text.strip():
        raise SystemExit("[capped-agent] --prompt is empty")
    return text


def submit_prompt(name: str, text: str, timeout_ms: int) -> int:
    """Send a prompt and confirm the agent took it. 0 when it did.

    A stall or timeout does not prove nothing was sent (Herdr's agent
    automation docs), so this never re-sends: it shows the pane and stops.
    """
    proc = subprocess.run(
        ["herdr", "agent", "prompt", name, text, "--wait",
         "--until", "working", "--until", "blocked", "--timeout", str(timeout_ms)],
        capture_output=True, text=True,
    )
    if proc.returncode == 0:
        status = json.loads(proc.stdout).get("result", {}).get("agent", {}).get("agent_status")
        print(f"[capped-agent] {name} took the prompt: {status}")
        return 0
    print(f"[capped-agent] {name} did not confirm the prompt: {(proc.stderr or proc.stdout).strip()}",
          file=sys.stderr)
    print("[capped-agent] Read the pane before re-sending; the prompt may have landed:", file=sys.stderr)
    print(run(["herdr", "agent", "read", name, "--source", "recent-unwrapped", "--lines", "30"]),
          file=sys.stderr)
    return 1


def scope_props(unit: str) -> dict[str, str]:
    out = subprocess.run(
        ["systemctl", "--user", "show", unit, "-p", "ActiveState", "-p", "MemoryMax", "-p", "MemorySwapMax"],
        capture_output=True, text=True,
    ).stdout
    return dict(line.split("=", 1) for line in out.splitlines() if "=" in line)


def to_bytes(size: str) -> int:
    units = {"K": 1 << 10, "M": 1 << 20, "G": 1 << 30}
    return int(float(size[:-1]) * units[size[-1].upper()]) if size[-1].upper() in units else int(size)


def scope_ok(unit: str, mem: str) -> dict[str, str] | None:
    """The scope's properties when it is active with MemoryMax=mem, else None."""
    props = scope_props(unit)
    if props.get("ActiveState") != "active" or props.get("MemoryMax") != str(to_bytes(mem)):
        return None
    return props


def capped_argv(unit: str, mem: str, program: list[str]) -> list[str]:
    return ["systemd-run", "--user", "--scope", "--quiet", f"--unit={unit}",
            "-p", f"MemoryMax={mem}", "-p", "MemorySwapMax=0", "-p", "OOMPolicy=continue",
            *program]


def app_status(address: str) -> str | None:
    status = json.loads(run(["hc", "get", address, "--json"])).get("status")
    return status.get("state") if isinstance(status, dict) else status


def start_in_app(args: argparse.Namespace, unit: str, prompt: str | None) -> int:
    program = [args.kind, *args.agent_args, *([prompt] if prompt else [])]
    started = json.loads(run(["hc", "run", "--bg", "--json", "--outlive-parent", "--name", args.name,
                              "--cwd", os.path.abspath(args.cwd), "--",
                              *capped_argv(unit, args.mem, program)]))
    address = started["address"]

    # systemd-run makes the scope before it execs the agent; give it a moment.
    deadline = time.monotonic() + 10
    props = scope_ok(unit, args.mem)
    while props is None and time.monotonic() < deadline:
        time.sleep(0.25)
        props = scope_ok(unit, args.mem)
    if props is None:
        subprocess.run(["hc", "kill", address], capture_output=True)
        raise SystemExit(f"[capped-agent] scope {unit} is not active with MemoryMax={args.mem}: "
                         f"{scope_props(unit)}. Killed {address} rather than leave it uncapped.")
    print(f"[capped-agent] {unit}: MemoryMax={props['MemoryMax']} MemorySwapMax={props.get('MemorySwapMax')}")

    keep = ["herdr-app", "do", "terminal.keep", "--terminal", address]
    if args.place:
        keep += ["--place", args.place]
    # The window learns of a new terminal a moment after hc starts it.
    for attempt in range(20):
        if subprocess.run(keep, capture_output=True).returncode == 0:
            break
        if attempt == 19:
            print(f"[capped-agent] {address} runs without a pane (is the Herdr app window open?)",
                  file=sys.stderr)
        time.sleep(0.25)
    print(f"[capped-agent] {args.name} started as {address}")

    if prompt is None:
        return 0
    deadline = time.monotonic() + args.prompt_timeout_ms / 1000
    state = app_status(address)
    while state not in ("working", "blocked") and time.monotonic() < deadline:
        time.sleep(0.5)
        state = app_status(address)
    if state in ("working", "blocked"):
        print(f"[capped-agent] {args.name} took the prompt: {state}")
        return 0
    print(f"[capped-agent] {args.name} did not show working within "
          f"{args.prompt_timeout_ms} ms (status {state!r}).", file=sys.stderr)
    print("[capped-agent] Read it before re-sending; the prompt was its first argument:",
          file=sys.stderr)
    print(run(["hc", "read", address, "--lines", "30"]), file=sys.stderr)
    return 1


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--pane", help="Herdr TUI pane id, exactly as printed (ids can end in a letter); "
                        "in the TUI (or --cwd for a new tab), unused in the Herdr app")
    parser.add_argument("--name", required=True, help="agent name for herdr or hc, also names the scope")
    parser.add_argument("--cwd", help="the agent's working directory: Herdr app, default here; "
                        "TUI without --pane, a new tab there")
    parser.add_argument("--place", choices=("right", "down"),
                        help="Herdr app: a pane beside yours instead of a new tab")
    parser.add_argument("--kind", default="claude")
    parser.add_argument("--mem", default="10G", help="MemoryMax for the agent and everything it runs (default 10G)")
    parser.add_argument("--brief", help="prompt the agent to read this file and carry it out; confirm it started")
    follow_up = parser.add_mutually_exclusive_group()
    follow_up.add_argument("--prompt", metavar="TEXT",
                           help="send TEXT as it is to the running agent --name and confirm it "
                                "took it; starts nothing")
    follow_up.add_argument("--prompt-file", metavar="FILE",
                           help="as --prompt, sending 'Read FILE in full, then carry it out end to end.'")
    parser.add_argument("--prompt-timeout-ms", type=int, default=60000)
    parser.add_argument("agent_args", nargs="*", help="passed to the agent after --")
    args = parser.parse_args(argv)
    if args.prompt is not None or args.prompt_file is not None:
        if args.brief or args.pane or args.cwd or args.agent_args:
            parser.error("--prompt/--prompt-file go to a running agent: no --brief, --pane, --cwd "
                         "or agent args")
        text = follow_up_text(args.prompt, args.prompt_file)
        kind = which_herdr(dict(os.environ))
        if kind != "tui":
            raise SystemExit("[capped-agent] --prompt/--prompt-file need the Herdr TUI (HERDR_ENV=1); "
                             "the Herdr app path is not written yet")
        return submit_prompt(args.name, text, args.prompt_timeout_ms)
    prompt = None
    if args.brief:
        # Checked before anything starts: a bad path should not leave an idle agent.
        brief = os.path.abspath(args.brief)
        if not os.path.isfile(brief) or os.path.getsize(brief) == 0:
            raise SystemExit(f"[capped-agent] no brief at {brief}, or it is empty")
        prompt = f"Read {brief} in full, then carry it out end to end."

    kind = which_herdr(dict(os.environ))
    if kind is None:
        raise SystemExit("[capped-agent] not inside Herdr (no HERDR_ENV=1 from the Herdr TUI, "
                         "no HC_TERMINAL_ID from the Herdr app)")
    unit = f"pa-agent-{args.name}-{int(time.time())}.scope"
    if kind == "app":
        args.cwd = args.cwd or "."
        return start_in_app(args, unit, prompt)
    if not args.pane and not args.cwd:
        raise SystemExit("[capped-agent] --pane is required in the Herdr TUI, or --cwd for a new tab")
    if not args.pane:
        args.pane = create_tab(args.cwd, args.name)
    wait_for_prompt(args.pane, 30)
    # `exec`: herdr starts an agent only in the pane's own shell process, and
    # a nested shell is "not an available shell" (measured 2026-09-29). If
    # systemd-run fails the pane's shell is gone and the check below refuses,
    # so an agent is never started uncapped.
    run(["herdr", "pane", "run", args.pane,
         f"exec systemd-run --user --scope --quiet --unit={unit} -p MemoryMax={args.mem} "
         f"-p MemorySwapMax=0 -p OOMPolicy=continue zsh"])
    time.sleep(1.5)
    wait_for_prompt(args.pane, 30)

    props = scope_ok(unit, args.mem)
    if props is None:
        props = scope_props(unit)
        raise SystemExit(f"[capped-agent] scope {unit} is not active with MemoryMax={args.mem}: {props}. "
                         "Not starting the agent uncapped.")
    print(f"[capped-agent] {unit}: MemoryMax={props['MemoryMax']} MemorySwapMax={props.get('MemorySwapMax')}")

    start = ["herdr", "agent", "start", args.name, "--kind", args.kind, "--pane", args.pane]
    if args.agent_args:
        start += ["--", *args.agent_args]
    result = json.loads(run(start))
    status = result.get("result", {}).get("agent", {}).get("agent_status")
    print(f"[capped-agent] {args.name} started in {args.pane}: {status}")
    if prompt is not None:
        return submit_prompt(args.name, prompt, args.prompt_timeout_ms)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
