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

One live agent per dispatch (#605): --brief reads the brief's make_brief
status marker (`<!-- worker-status-<n>-<s> -->`) for the issue and slug, and
its role from the review file only a reviewer brief names
(`/tmp/review-<n>-<s>.md`, make_brief.review_file(issue, slug), which fills
reviewer-brief.md's {REVIEW_FILE} and appears nowhere in worker-brief.md):
a value make_brief computes per slice, rather than a line of the templates'
prose, which the skill text is free to reword. While an agent started for that issue, slug and role
is still open, it refuses, printing that agent's name and the --prompt-file
line that sends it the work instead: a rework goes to the agent that holds the
context, not a cold one. --replaces <old-name> overrides the refusal for that
one live agent, and logs the hand-over. A worker and its reviewer are two
roles, and two slices of one issue are two slugs, so neither blocks the
other. A brief without the marker (written by hand) starts unguarded and says
so.

The record behind it is /tmp/protor2-agents.json: Herdr knows agent names,
not issues, so each start under --brief writes {name, issue, slug, role,
herdr, address, brief, started}, and the check asks Herdr whether a recorded
agent is still open (`herdr agent list` names in the TUI, `hc ls --json`
addresses in the app), once per product. A listing of any other shape
refuses the start: read as empty, it would let a second agent in. It lives in /tmp beside the build lock's record
(/tmp/protor2-pio.lock) for the same reason: one machine-wide file every
worktree's coordinator reads, outside every worktree, and an agent does not
outlive a reboot, so neither need its record. A start drops its dispatch's
records of agents the check found closed and the one it --replaces, and every
record under its own name in any dispatch (a restart, or a reused name), so a
closed record never stands beside a live one. What is left: a closed record
of another dispatch stays until that dispatch starts again, and in the Herdr
app it would read as open if hc reassigned its address to a new terminal,
which is unverified (address reuse has not been seen).
Nothing asks Herdr after the agent exists, so a Herdr fault then cannot leave
it unrecorded (#605 review F2, N1). The file is replaced whole (a temp file and os.replace()), under a lock
held on a separate file, /tmp/protor2-agents.json.lock, which the check's read
takes too: a reader never sees half a record, and a crash mid-write never
loses the hand-over log. The check and the write are separate moments: two
coordinators starting the same dispatch within one agent's start-up can both
pass.

Usage:
  python3 tools/herdr_capped_agent.py --pane w8:p82 --name w411w --brief /tmp/brief-411.md
  python3 tools/herdr_capped_agent.py --pane w8:p82 --name w411w2 --brief /tmp/brief-411.md --replaces w411w
  python3 tools/herdr_capped_agent.py --name w411w --cwd ../wt-411 --brief /tmp/brief-411.md   # TUI: new tab; app: new terminal
  python3 tools/herdr_capped_agent.py --pane w8:p82 --name w411w -- --resume <id>
  python3 tools/herdr_capped_agent.py --name w411w --prompt-file /tmp/rework-411.md
  python3 tools/herdr_capped_agent.py --name w411w --prompt "Merge the base and re-run the gate."

In the TUI the pane must be at an interactive shell prompt. The one file
this writes is the agent record above.
"""

from __future__ import annotations

import argparse
import fcntl
import json
import os
import re
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from datetime import datetime, timezone
from pathlib import Path
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
from make_brief import review_file, status_marker  # noqa: E402
from pane_run import which_herdr  # noqa: E402

PROMPT_MARK = "❯"  # the zsh prompt glyph this machine's shells print
AGENT_RECORD = Path("/tmp/protor2-agents.json")
# Locked instead of the record itself, which os.replace() swaps for a new inode.
AGENT_RECORD_LOCK = Path("/tmp/protor2-agents.json.lock")
# make_brief.status_marker()'s shape; a match is checked against it below.
STATUS_MARKER_RE = re.compile(r"<!-- worker-status-(\d+)-([a-z0-9]+(?:-[a-z0-9]+)*) -->")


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


class Dispatch(NamedTuple):
    issue: int
    slug: str
    role: str  # "worker" or "reviewer"

    def describe(self) -> str:
        return f"#{self.issue} slice {self.slug} ({self.role})"


def brief_dispatch(text: str) -> Dispatch | None:
    """The dispatch a make_brief brief was rendered for, or None for a brief
    without a status marker. Refuses a brief naming two dispatches."""
    found = {(int(m[1]), m[2]) for m in STATUS_MARKER_RE.finditer(text)
             if status_marker(int(m[1]), m[2]) == m[0]}
    if not found:
        return None
    if len(found) > 1:
        raise SystemExit(f"[capped-agent] the brief carries status markers for {len(found)} "
                         f"dispatches ({', '.join(f'#{i} {s}' for i, s in sorted(found))}); "
                         "render one brief per dispatch with tools/make_brief.py")
    issue, slug = found.pop()
    return Dispatch(issue, slug, "reviewer" if review_file(issue, slug) in text else "worker")


def _listing_refused(command: str, out: str, why: str) -> SystemExit:
    return SystemExit(f"[capped-agent] cannot read `{command}`: {why}, so which agents are "
                      f"open is unknown and nothing starts. It printed: {out[:200]!r}")


def _listing_entries(command: str, out: str, path: tuple[str, ...]) -> list[dict]:
    """The list of objects at `path` in a Herdr listing. Any other shape
    refuses rather than read as "none open": an empty answer would let a
    second agent start for a dispatch (#605 review of PR #608, finding 2)."""
    try:
        node = json.loads(out)
    except ValueError:
        raise _listing_refused(command, out, "it is not JSON") from None
    for i, key in enumerate(path):
        if not isinstance(node, dict) or key not in node:
            raise _listing_refused(command, out, f"no {'.'.join(path[:i + 1])}")
        node = node[key]
    if not isinstance(node, list) or not all(isinstance(e, dict) for e in node):
        raise _listing_refused(command, out, f"{'.'.join(path)} is not a list of objects")
    return node


def tui_agent_names(out: str) -> set[str]:
    """The names of the agents in `herdr agent list`. An agent started
    without a name (the coordinator's own pane) has no `name` key, and is
    no agent this record holds (fixtures/herdr_agent_list.json, measured
    2026-12-09)."""
    agents = _listing_entries("herdr agent list", out, ("result", "agents"))
    return {a["name"] for a in agents if a.get("name")}


def app_live_addresses(out: str) -> set[str]:
    """The addresses of the live terminals in `hc ls --json`
    (fixtures/hc_ls.json, measured 2026-12-09)."""
    terminals = _listing_entries("hc ls --json", out, ("terminals",))
    return {t["address"] for t in terminals if t.get("state") == "live" and t.get("address")}


def _product(entry: dict) -> str:
    return "app" if entry.get("herdr") == "app" else "tui"


def open_agents(products: set[str]) -> dict[str, set[str]]:
    """Each Herdr product's open agents, asked once per product in
    `products`: TUI names, app addresses."""
    listings = {"tui": (["herdr", "agent", "list"], tui_agent_names),
                "app": (["hc", "ls", "--json"], app_live_addresses)}
    return {product: parse(run(cmd))
            for product, (cmd, parse) in listings.items() if product in products}


def agent_is_live(entry: dict, open_now: dict[str, set[str]]) -> bool:
    """Is the recorded agent still open, by the Herdr product that started it?"""
    product = _product(entry)
    return entry.get("address" if product == "app" else "name") in open_now[product]


@contextmanager
def _record_lock():
    with AGENT_RECORD_LOCK.open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def _read_record() -> dict:
    """The agent record; a missing file is an empty one, an unreadable one is
    refused rather than overwritten (it holds the hand-over log)."""
    try:
        text = AGENT_RECORD.read_text(encoding="utf-8")
    except FileNotFoundError:
        text = ""
    except OSError as err:
        raise SystemExit(f"[capped-agent] cannot read {AGENT_RECORD}: {err}") from err
    if not text.strip():
        return {"agents": [], "handovers": []}
    try:
        record = json.loads(text)
    except ValueError as err:
        raise SystemExit(f"[capped-agent] cannot read {AGENT_RECORD}: {err}. Fix or move it; "
                         "it is the record the one-agent-per-dispatch check reads.") from err
    record.setdefault("agents", [])
    record.setdefault("handovers", [])
    return record


def _key(entry: dict) -> Dispatch:
    return Dispatch(entry["issue"], entry["slug"], entry["role"])


def check_dispatch(dispatch: Dispatch, name: str, replaces: str | None) -> list[dict]:
    """Refuse a start while another agent for `dispatch` is open, unless
    --replaces names exactly the open one. Return the dispatch's records of
    agents no longer open, for record_start() to drop: this is the one moment
    Herdr is asked, before anything starts."""
    with _record_lock():
        recorded = [e for e in _read_record()["agents"] if _key(e) == dispatch]
    # One listing per Herdr product the records name, none without records.
    open_now = open_agents({_product(e) for e in recorded})
    live = [agent_is_live(e, open_now) for e in recorded]
    dead = [e for e, is_live in zip(recorded, live) if not is_live]
    # A set: one name recorded twice must not survive a --replaces of it.
    open_names = {e["name"] for e, is_live in zip(recorded, live) if is_live}
    if replaces is not None:
        if replaces == name:
            raise SystemExit("[capped-agent] --replaces names the agent being replaced; give "
                             "the new agent a name of its own")
        if replaces not in open_names:
            raise SystemExit(f"[capped-agent] --replaces {replaces}: it is not an open agent for "
                             f"{dispatch.describe()} (open: {', '.join(open_names) or 'none'}). "
                             "With none open, start without --replaces.")
        open_names.discard(replaces)
    if open_names:
        holder = sorted(open_names)[0]
        raise SystemExit(
            f"[capped-agent] {holder} is still open for {dispatch.describe()}, and a ticket keeps "
            "one agent for its whole life. Send it the work instead:\n"
            f"  python3 tools/herdr_capped_agent.py --name {holder} --prompt-file <file>\n"
            f"or, to replace it, add --replaces {holder} to this start.")
    return dead


def record_start(dispatch: Dispatch, name: str, herdr: str, address: str, brief: str,
                 replaces: str | None, dead: list[dict] = ()) -> None:
    """Record the agent just started for `dispatch`: drop the dispatch's
    records that check_dispatch() found closed (`dead`) and the one it
    replaces, and any record of any dispatch under its own name (a restart or
    a reused name), append its own and log a hand-over. Asks Herdr nothing: the agent exists, and a failed query must
    not leave it out."""
    now = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    with _record_lock():
        record = _read_record()
        # Its own name goes from every dispatch: Herdr names are unique, so
        # a record under it elsewhere is a closed agent whose name was reused.
        record["agents"] = [e for e in record["agents"]
                            if e["name"] != name
                            and not (_key(e) == dispatch
                                     and (e in dead or e["name"] == replaces))]
        record["agents"].append({"name": name, "issue": dispatch.issue, "slug": dispatch.slug,
                                 "role": dispatch.role, "herdr": herdr, "address": address,
                                 "brief": brief, "started": now})
        if replaces is not None:
            record["handovers"].append({"at": now, "issue": dispatch.issue, "slug": dispatch.slug,
                                        "role": dispatch.role, "old": replaces, "new": name})
        fd, tmp = tempfile.mkstemp(prefix=AGENT_RECORD.name + ".", dir=AGENT_RECORD.parent)
        try:
            with os.fdopen(fd, "w", encoding="utf-8") as out:
                out.write(json.dumps(record, indent=1) + "\n")
                out.flush()
                os.fsync(out.fileno())
            os.replace(tmp, AGENT_RECORD)
        except BaseException:
            os.unlink(tmp)
            raise
    if replaces is not None:
        print(f"[capped-agent] {name} replaces {replaces} for {dispatch.describe()}; "
              f"logged in {AGENT_RECORD}")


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


def start_in_app(args: argparse.Namespace, unit: str, prompt: str | None,
                 on_started=lambda address: None) -> int:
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
    on_started(address)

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
    parser.add_argument("--replaces", metavar="OLD_NAME",
                        help="--brief: start even though OLD_NAME is open for the brief's dispatch, "
                             "and log the hand-over")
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
        if args.brief or args.replaces or args.pane or args.cwd or args.agent_args:
            parser.error("--prompt/--prompt-file go to a running agent: no --brief, --replaces, "
                         "--pane, --cwd or agent args")
        text = follow_up_text(args.prompt, args.prompt_file)
        kind = which_herdr(dict(os.environ))
        if kind != "tui":
            raise SystemExit("[capped-agent] --prompt/--prompt-file need the Herdr TUI (HERDR_ENV=1); "
                             "the Herdr app path is not written yet")
        return submit_prompt(args.name, text, args.prompt_timeout_ms)
    if args.replaces and not args.brief:
        parser.error("--replaces goes with --brief: the brief names the dispatch")
    prompt = None
    dispatch = None
    brief = None
    if args.brief:
        # Checked before anything starts: a bad path should not leave an idle agent.
        brief = os.path.abspath(args.brief)
        if not os.path.isfile(brief) or os.path.getsize(brief) == 0:
            raise SystemExit(f"[capped-agent] no brief at {brief}, or it is empty")
        prompt = f"Read {brief} in full, then carry it out end to end."
        dispatch = brief_dispatch(Path(brief).read_text(encoding="utf-8"))
        if dispatch is None:
            if args.replaces:
                raise SystemExit(f"[capped-agent] --replaces: {brief} has no make_brief status "
                                 "marker, so there is no dispatch to hand over")
            print(f"[capped-agent] {brief} has no make_brief status marker: starting without "
                  "the one-agent-per-dispatch check, and unrecorded", file=sys.stderr)

    unrecorded: list[str] = []

    def on_started(herdr: str, address: str) -> None:
        # Recorded the moment the agent exists, before its prompt is confirmed:
        # a stalled prompt still leaves a live agent holding the dispatch. A
        # record that cannot be written is said loudly and fails the exit
        # status, but the agent still gets its brief: it exists either way.
        if dispatch is None:
            return
        try:
            record_start(dispatch, args.name, herdr, address, brief, args.replaces, dead)
        except (OSError, SystemExit) as err:
            unrecorded.append(str(err))
            print(f"[capped-agent] {args.name} started but is NOT recorded for "
                  f"{dispatch.describe()}: {err}. Until it is, a second start for that "
                  "dispatch is not refused.", file=sys.stderr)

    kind = which_herdr(dict(os.environ))
    if kind is None:
        raise SystemExit("[capped-agent] not inside Herdr (no HERDR_ENV=1 from the Herdr TUI, "
                         "no HC_TERMINAL_ID from the Herdr app)")
    # The one-agent-per-dispatch check asks Herdr, so it follows the check
    # above, and precedes anything that starts: no tab, scope or terminal yet.
    dead: list[dict] = []
    if dispatch is not None:
        dead = check_dispatch(dispatch, args.name, args.replaces)
    unit = f"pa-agent-{args.name}-{int(time.time())}.scope"
    if kind == "app":
        args.cwd = args.cwd or "."
        rc = start_in_app(args, unit, prompt, lambda address: on_started("app", address))
        return rc or int(bool(unrecorded))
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
    on_started("tui", args.pane)
    rc = submit_prompt(args.name, prompt, args.prompt_timeout_ms) if prompt is not None else 0
    return rc or int(bool(unrecorded))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
