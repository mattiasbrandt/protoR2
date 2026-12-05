#!/usr/bin/env python3
"""Dry-run a software factory workflow locally, with every GitHub write captured.

A workflow that edits .github/workflows/ cannot run its Claude action before it
reaches main (the action refuses: the file must match the default branch). So a
change to one is checked here first, against a real PR or issue:

    # The Claude step: the workflow's own prompt, tools and schema, run by the
    # local `claude` in a throwaway clone of the PR head.
    python3 tools/factory_dryrun.py claude .github/workflows/claude-rework.yml \\
        --pr 508 --set steps.gate.outputs.skip=none

    # Any other step, such as a gate or a guard, under the same capture.
    python3 tools/factory_dryrun.py exec -- python3 tools/factory.py rework-gate --pr 508

Reads (gh pr view/diff/list, gh issue view/list, gh run list/view, gh api with
no method or field flag, a graphql query with no mutation) reach GitHub. Every
other gh call, and every git push, is written to <out>/posted.txt and answered
with a fake success; a push is never run. The `claude` clone's origin is also a
local bare repository, as a second wall.

The local `claude` starts with `--setting-sources project,local`, so the
operator's user-scope settings and user CLAUDE.md (~/.claude) are not loaded:
CI never sees them, and a dry run must match the run it predicts. A workflow's
own `--setting-sources` in claude_args overrides this.

`${{ }}` expressions in the prompt are filled from the PR or issue and from
--set; one left unfilled stops the run, so the dry run cannot drift from CI.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[1]
REAL_GH = shutil.which("gh") or "/usr/bin/gh"
REAL_GIT = shutil.which("git") or "/usr/bin/git"
# The action sets no model, so CI runs the CLI's own default. Pass --model only
# to override that; the CLI version CI installs is in the action's run.ts.
CI_CLI_VERSION = "2.1.332"

GH_SHIM = r"""#!/usr/bin/env bash
# Reads pass through; everything else is recorded and faked.
out="$FACTORY_DRYRUN_OUT/posted.txt"
read_only() {
  case "$1 $2" in
    "pr view"|"pr diff"|"pr list"|"pr checks"|"issue view"|"issue list"|"run list"|"run view"|"search issues"|"search prs"|"label list") return 0 ;;
  esac
  if [ "$1" = api ]; then
    # Any method or field flag, in any form (-XPOST, --method=DELETE, -fx=y),
    # is a write until proven otherwise. A graphql query reads unless it
    # carries a mutation.
    if [ "$2" = graphql ]; then
      for a in "$@"; do case "$a" in *mutation*|*Mutation*) return 1 ;; esac; done
      return 0
    fi
    for a in "$@"; do
      case "$a" in -X*|--method*|-f*|-F*|--field*|--raw-field*|--input*) return 1 ;; esac
    done
    return 0
  fi
  return 1
}
if read_only "$@"; then exec "$FACTORY_REAL_GH" "$@"; fi
# Read stdin only when the call takes it (`-`, `@-`): an open stdin with no
# writer would otherwise block the capture forever.
takes_stdin=0
for a in "$@"; do case "$a" in -|*@-|*=@-) takes_stdin=1 ;; esac; done
{ printf '=== gh'; printf ' %q' "$@"; echo; [ "$takes_stdin" = 1 ] && cat; echo; } >> "$out"
case "$1 $2" in
  "pr create") echo "https://github.com/dry/run/pull/0" ;;
  "issue create") echo "https://github.com/dry/run/issues/0" ;;
  "pr comment"|"issue comment") echo "https://github.com/dry/run/issues/0#issuecomment-0" ;;
esac
exit 0
"""

GIT_SHIM = r"""#!/usr/bin/env bash
# A push is recorded and faked, never run: `exec` mode works in the real
# checkout, whose origin is GitHub.
if [ "$1" = push ]; then
  { printf '=== git'; printf ' %q' "$@"; echo; echo "HEAD $($FACTORY_REAL_GIT rev-parse HEAD)"; \
    $FACTORY_REAL_GIT log --oneline -5; echo; } >> "$FACTORY_DRYRUN_OUT/posted.txt"
  echo "dry run: push captured, not sent" >&2
  exit 0
fi
exec "$FACTORY_REAL_GIT" "$@"
"""


def sh(*cmd, **kw) -> str:
    return subprocess.run(cmd, check=True, capture_output=True, text=True, **kw).stdout


def shim_env(out: Path) -> dict:
    bin_ = out / "bin"
    bin_.mkdir(parents=True, exist_ok=True)
    for name, body in (("gh", GH_SHIM), ("git", GIT_SHIM)):
        (bin_ / name).write_text(body)
        (bin_ / name).chmod(0o755)
    (out / "posted.txt").touch()
    # The clone's origin is a bare repo, so gh cannot infer the repo from it.
    return {**os.environ, "GH_REPO": os.environ.get("GH_REPO") or repo_name(),
            "PATH": f"{bin_}:{os.environ['PATH']}",
            "FACTORY_DRYRUN_OUT": str(out), "FACTORY_REAL_GH": REAL_GH,
            "FACTORY_REAL_GIT": REAL_GIT}


def repo_name() -> str:
    return sh(REAL_GH, "repo", "view", "--json", "nameWithOwner", "-q", ".nameWithOwner").strip()


def make_clone(out: Path, ref: str | None) -> Path:
    """A clone sharing this repo's objects, origin pointed at a throwaway bare repo."""
    sh(REAL_GIT, "-C", str(ROOT), "fetch", "-q", "origin")
    clone = out / "clone"
    sh(REAL_GIT, "clone", "-q", "--shared", "--no-checkout", str(ROOT), str(clone))
    # The real remote's refs, so origin/main is GitHub's main, not the local branch.
    sh(REAL_GIT, "-C", str(clone), "fetch", "-q", str(ROOT),
       "+refs/remotes/origin/*:refs/remotes/origin/*")
    if ref:
        sh(REAL_GIT, "-C", str(ROOT), "fetch", "-q", "origin", ref)
        sha = sh(REAL_GIT, "-C", str(ROOT), "rev-parse", "FETCH_HEAD").strip()
        sh(REAL_GIT, "-C", str(clone), "fetch", "-q", str(ROOT), sha)
        sh(REAL_GIT, "-C", str(clone), "checkout", "-q", "-B", "dryrun-head", sha)
    else:
        sh(REAL_GIT, "-C", str(clone), "checkout", "-q", "-B", "dryrun-head", "origin/main")
    bare = out / "origin.git"
    sh(REAL_GIT, "init", "-q", "--bare", str(bare))
    sh(REAL_GIT, "-C", str(clone), "remote", "set-url", "origin", str(bare))
    return clone


def claude_step(workflow: Path) -> dict:
    wf = yaml.safe_load(workflow.read_text())
    for job in wf["jobs"].values():
        for step in job["steps"]:
            if "claude-code-action" in step.get("uses", ""):
                return step["with"]
    sys.exit(f"{workflow}: no claude-code-action step")


def fill(text: str, ctx: dict) -> str:
    def sub(m):
        expr = m.group(1).strip()
        for alt in (a.strip() for a in expr.split("||")):
            if alt in ctx:
                return str(ctx[alt])
        raise KeyError(expr)
    try:
        return re.sub(r"\$\{\{(.*?)\}\}", sub, text)
    except KeyError as e:
        sys.exit(f"unfilled expression ${{{{ {e.args[0]} }}}}: pass --set {e.args[0].split('||')[0].strip()}=...")


def parse_args_line(claude_args: str) -> list[str]:
    import shlex
    return shlex.split(claude_args.replace("\n", " "))


def build_claude_cmd(prompt: str, model: list[str], args: list[str]) -> list[str]:
    """The local claude command line. A workflow's own --setting-sources wins."""
    own = any(x == "--setting-sources" or x.startswith("--setting-sources=") for x in args)
    sources = [] if own else ["--setting-sources", "project,local"]
    return ["claude", "-p", prompt, *model, *sources, *args,
            "--output-format", "stream-json", "--verbose", "--no-session-persistence"]


def cmd_claude(a) -> int:
    out = Path(a.out or tempfile.mkdtemp(prefix="factory-dryrun-"))
    env = shim_env(out)
    repo = repo_name()
    ctx = {"github.repository": repo, "github.repository_owner": repo.split("/")[0],
           "github.event_name": a.event}
    ref = None
    if a.pr:
        p = json.loads(sh(REAL_GH, "pr", "view", str(a.pr), "--json", "headRefName"))
        ref = f"pull/{a.pr}/head"
        ctx.update({"github.event.pull_request.number": a.pr, "github.event.issue.number": a.pr,
                    "github.event.pull_request.head.ref": p["headRefName"]})
    if a.issue:
        ctx["github.event.issue.number"] = a.issue
    for kv in a.set:
        k, _, v = kv.partition("=")
        ctx[k] = v
    w = claude_step(Path(a.workflow))
    prompt = fill(w["prompt"], ctx)
    args = parse_args_line(fill(w.get("claude_args", ""), ctx))
    if w.get("settings"):
        args.extend(["--settings", fill(w["settings"], ctx)])
    clone = make_clone(out, ref)
    (out / "prompt.txt").write_text(prompt)
    local = sh("claude", "--version").split()[0]
    if local != CI_CLI_VERSION:
        print(f"warning: local claude {local}, CI installs {CI_CLI_VERSION}", file=sys.stderr)
    model = ["--model", a.model] if a.model else []
    cmd = build_claude_cmd(prompt, model, args)
    # The workflow's claude_args carry --strict-mcp-config and the permission
    # mode. Settings sources are limited to project and local: CI has no
    # user-scope ~/.claude, so loading it would make the dry run differ.
    print(f"dry run in {clone}\noutput in {out}", flush=True)
    with open(out / "stream.jsonl", "w") as log:
        rc = subprocess.run(cmd, cwd=clone, env=env, stdout=log).returncode
    result = None
    for line in (out / "stream.jsonl").read_text().splitlines():
        try:
            ev = json.loads(line)
        except json.JSONDecodeError:
            continue
        if ev.get("type") == "result":
            result = ev
    if result:
        print(f"\n--- result: {result.get('subtype')}, {result.get('num_turns')} turns, "
              f"${result.get('total_cost_usd', 0):.2f} equivalent")
        if result.get("structured_output") is not None:
            print("structured_output:", json.dumps(result["structured_output"], indent=2))
            (out / "structured_output.json").write_text(json.dumps(result["structured_output"]))
        print(result.get("result", "")[-3000:])
    print("\n--- captured writes (posted.txt)")
    print((out / "posted.txt").read_text() or "(none)")
    return rc


def cmd_exec(a) -> int:
    out = Path(a.out or tempfile.mkdtemp(prefix="factory-dryrun-"))
    env = shim_env(out)
    env.setdefault("GITHUB_REPOSITORY", repo_name())
    for kv in a.env:
        k, _, v = kv.partition("=")
        env[k] = v
    rc = subprocess.run(a.command, cwd=ROOT, env=env).returncode
    print(f"\n--- exit {rc}; captured writes ({out / 'posted.txt'})")
    print((out / "posted.txt").read_text() or "(none)")
    return rc


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--out", help="output directory (default: a new temp dir)")
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("claude", help="run a workflow's Claude step")
    s.add_argument("workflow")
    s.add_argument("--pr", type=int)
    s.add_argument("--issue", type=int)
    s.add_argument("--event", default="pull_request")
    s.add_argument("--set", action="append", default=[], metavar="EXPR=VALUE")
    s.add_argument("--model", help="override the CLI's default model, which CI uses")
    s.set_defaults(fn=cmd_claude)
    s = sub.add_parser("exec", help="run a command under the write capture")
    s.add_argument("--env", action="append", default=[], metavar="NAME=VALUE")
    s.add_argument("command", nargs=argparse.REMAINDER)
    s.set_defaults(fn=cmd_exec)
    a = p.parse_args()
    if a.cmd == "exec":
        if a.command[:1] == ["--"]:
            a.command = a.command[1:]
        if not a.command:
            p.error("exec needs a command")
    return a.fn(a)


if __name__ == "__main__":
    sys.exit(main())
