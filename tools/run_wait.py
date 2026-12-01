#!/usr/bin/env python3
"""Wait for a workflow run and say how it went, in one call.

    python3 tools/run_wait.py --pr 524                # Verification on the PR's head
    python3 tools/run_wait.py --sha f8a0490d          # Verification on a commit (main)
    python3 tools/run_wait.py --pr 524 --workflow "Claude Review"

Finds the run by head commit, never by "the latest one", waits for it to
finish (capped by --timeout), then prints its conclusion, each job's result
and, for Verification, the first line of the `changes` job: the line that
says why the run was the size it was. Exit status is 0 for success, 1 for
any other conclusion, 2 when no run appeared or the wait timed out.
A review started by an `@claude review` comment runs on main's commit, not
the PR's, so `--pr` finds only the runs a push or label started; pass
`--sha` with main's commit for a comment-started one.

Stdlib plus `gh`.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import time

HEADLINE = re.compile(r"\*\*(Full run|Light run|Runs):\*\*.*")
ANSI = re.compile(r"\x1b\[[0-9;]*m")


def gh(*args: str) -> str:
    r = subprocess.run(["gh", *args], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"gh {' '.join(args)}: {r.stderr.strip()}")
    return r.stdout


def find_run(workflow: str, sha: str, event: str | None) -> dict | None:
    fields = "databaseId,headSha,status,conclusion,event,url,workflowName"
    runs = json.loads(gh("run", "list", "--workflow", workflow, "--commit", sha,
                         "--limit", "20", "--json", fields))
    if event:
        runs = [r for r in runs if r["event"] == event]
    return runs[0] if runs else None


def headline(run_id: int) -> str | None:
    jobs = json.loads(gh("run", "view", str(run_id), "--json", "jobs"))["jobs"]
    changes = [j for j in jobs if j["name"] == "changes"]
    if not changes:
        return None
    log = subprocess.run(["gh", "run", "view", str(run_id), "--log", "--job",
                          str(changes[0]["databaseId"])], capture_output=True, text=True).stdout
    m = HEADLINE.search(ANSI.sub("", log))
    return m.group(0) if m else None


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    target = p.add_mutually_exclusive_group(required=True)
    target.add_argument("--pr", type=int, help="the PR whose head commit to watch")
    target.add_argument("--sha", help="a commit, e.g. a merge on main")
    p.add_argument("--workflow", default="Verification")
    p.add_argument("--event", help="only runs of this event (pull_request, push, ...)")
    p.add_argument("--timeout", type=int, default=1800, help="seconds to wait in all")
    a = p.parse_args(argv)

    sha = a.sha
    if a.pr:
        sha = json.loads(gh("pr", "view", str(a.pr), "--json", "headRefOid"))["headRefOid"]
        a.event = a.event or ("pull_request" if a.workflow == "Verification" else None)
    sha = gh("api", f"repos/{{owner}}/{{repo}}/commits/{sha}", "--jq", ".sha").strip()

    deadline = time.monotonic() + a.timeout
    run = None
    while time.monotonic() < deadline:
        run = find_run(a.workflow, sha, a.event)
        if run and run["status"] == "completed":
            break
        time.sleep(15)
    if not run:
        print(f"no {a.workflow} run for {sha[:8]} within {a.timeout}s")
        return 2
    if run["status"] != "completed":
        print(f"{a.workflow} run {run['databaseId']} still {run['status']} after {a.timeout}s: {run['url']}")
        return 2

    jobs = json.loads(gh("run", "view", str(run["databaseId"]), "--json", "jobs"))["jobs"]
    print(f"{run['workflowName']} {run['event']} {sha[:8]}: {run['conclusion']}  {run['url']}")
    print("  " + "  ".join(f"{j['name']}={j['conclusion'] or j['status']}" for j in jobs))
    line = headline(run["databaseId"])
    if line:
        print("  " + line[:300])
    return 0 if run["conclusion"] == "success" else 1


if __name__ == "__main__":
    sys.exit(main())
