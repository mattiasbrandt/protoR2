#!/usr/bin/env python3
"""The software factory's deterministic steps (docs/factory.md, ADR 0071).

Each Claude task in .github/workflows/claude-*.yml is wrapped by plain checks
that need no model: who may start it, what it refuses, and whether it did what
it must. They live here, not in the prompts, so they hold whatever the model
does and run locally without a Claude session (test/test_tools/test_factory.py).

Subcommands, each called by one workflow step:

    rework-gate     claude-rework.yml: refuse or proceed, claim the label
    triage-gate     claude-triage.yml: skip sub-issues, built-locally and triaged issues
    triage-apply    claude-triage.yml: apply the one label and comment
    retro-check     claude-retro.yml: the retro PR touches instructions only
    guard           any Claude task: a marked comment was posted since the start
    review-stop     claude-review.yml: one continuation when the review is missing
    file-failure    factory-failure.yml: file a failed run on one open issue
    implement-gate  claude-implement.yml: refuse or claim a ticket
    implement-check claude-implement.yml: a PR exists; firmware or none hands off
    review-next     claude-review.yml: start rework, hand to the operator, or stop
    rework-outcome  claude-rework.yml: ready-for-human when rework left findings
    review-staleness claude-review.yml: one note while a PR is past its review
    tool-versions   claude-retro.yml: one issue for pinned CI tools that are behind

Every GitHub call goes through `gh`, with GH_TOKEN from the workflow.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from collections.abc import Iterable

BOT = "claude[bot]"

# Hidden markers. A comment's role is read from its marker, never from its
# author alone: review and rework both post as claude[bot].
# A review's marker carries the commit it reviewed and how many findings it
# numbered: `<!-- factory:review sha=<40 hex> findings=<n> -->`. Older ones
# are the bare `<!-- factory:review -->`; the prefix matches both.
REVIEW_MARK = "<!-- factory:review"
UNREVIEWED_MARK = "<!-- factory:unreviewed -->"
REWORK_MARK = "<!-- factory:rework -->"
REFUSED_MARK = "<!-- factory:rework-refused -->"
# Posted by the gate before Claude starts, so a run that dies counts too.
ATTEMPT_MARK = "<!-- factory:rework-attempt -->"
TRIAGE_MARK = "<!-- factory:triage -->"
FAILURE_MARK = "<!-- factory:failure -->"

REVIEW_REQUEST = "@claude review"
REWORK_CAP = 2  # rework runs per PR; the third is refused

TRIAGE_LABELS = ("needs-info", "ready-for-human", "wontfix", "duplicate", "ready-for-agent")

# What the cloud implementer may not touch: firmware and its build, which need
# PlatformIO and the board (ADR 0071). Such tickets are built on the
# operator's machine under coordinate-epic.
FIRMWARE_PATHS = ("src/", "include/", "lib/", "boards/", "partitions/", "platformio.ini", "test/test_native/")

# What a retro PR may change: the repo's instructions to agents, nothing else.
RETRO_PATHS = ("AGENTS.md", ".claude/skills/", ".claude/agents/")
RETRO_BRANCH = "chore/factory-retro"

FAILURE_LABEL = "factory-failure"

# The same as having a parent (ADR 0071, amended 2026-12-10): a ticket the
# coordinator builds locally with no epic to hang under. Triage skips it when
# it is opened and the implementer refuses it. To hand one to the factory,
# remove this label, then add `triage`.
LOCAL_LABEL = "built-locally"

# Release binaries Verification downloads by version rather than through a
# `uses:`, so Dependabot cannot see them. The retro checks them weekly.
PINNED_TOOLS = {"ACTIONLINT_VERSION": "rhysd/actionlint", "ZIZMOR_VERSION": "zizmorcore/zizmor"}
TOOLS_MARK = "<!-- factory:pinned-tools -->"
IMPLEMENT_MARK = "<!-- factory:implement-attempt -->"
IMPLEMENT_CAP = 2  # cloud implementer attempts per issue
TOOLS_COOLDOWN_DAYS = 7  # as Dependabot's cooldown in .github/dependabot.yml


# --- pure decisions (unit-tested) -------------------------------------------

# Reviews posted before the review marker shipped carry none (#516-#519).
LEGACY_BEFORE = "2026-12-01T00:00:00Z"

# Whose `skip` comments count: people with write access, by GitHub's own
# association on each comment, so no extra API call is needed.
OPERATOR_ASSOCIATIONS = ("OWNER", "MEMBER", "COLLABORATOR")

TRIAGE_COMMENT_MAX = 2000
# Strings shaped like credentials; a triage comment carrying one is refused.
_SECRET_RE = re.compile(r"(sk-ant-|gh[opsu]_|github_pat_)[A-Za-z0-9_-]{8,}")


def marked(comment: dict, mark: str) -> bool:
    """The comment's first line is `mark`. A marker quoted later in a body,
    as any review of the factory itself will, does not count."""
    return (comment.get("body") or "").lstrip().startswith(mark)


_REVIEW_META = re.compile(
    r"^<!-- factory:review(?:[ \t]+sha=([0-9a-f]{7,40}))?(?:[ \t]+findings=(\d+))?"
    r"(?:[ \t]+fix=(\d+))?(?:[ \t]+complete=([01]))?[ \t]*-->")
_UNFINISHED_REVIEW = re.compile(r"^[ \t]*(?:#{1,6}[ \t]+)?Review not finished\b",
                                re.IGNORECASE | re.MULTILINE)


def review_meta(comment: dict) -> tuple[str | None, int | None]:
    """(reviewed commit, finding count) from a review's marker; None for each
    the marker leaves out."""
    m = _REVIEW_META.match((comment.get("body") or "").lstrip())
    if not m:
        return None, None
    return m.group(1), (int(m.group(2)) if m.group(2) is not None else None)


def review_fix_count(comment: dict) -> int | None:
    """How many of a review's findings are tagged `[fix]`, from its marker;
    None when the marker does not say (older reviews)."""
    m = _REVIEW_META.match((comment.get("body") or "").lstrip())
    return int(m.group(3)) if m and m.group(3) is not None else None


def review_complete(comment: dict) -> bool:
    """Fresh runs must explicitly report completion; a blocker is not a review.
    Older markers remain readable by rework and staleness, but cannot satisfy
    the current run's completion guard."""
    m = _REVIEW_META.match((comment.get("body") or "").lstrip())
    return bool(m and m.group(2) is not None and m.group(4) == "1"
                and not _UNFINISHED_REVIEW.search(comment.get("body") or ""))


def after_review(pr: dict, review: dict | None) -> str:
    """What follows a review: `rework` (there is something to fix), `human`
    (every finding needs the operator), or `done` (nothing found, or not a PR
    rework may touch)."""
    if review is None:
        return "done"
    head = pr["head"]
    if head["ref"].startswith("epic/") or \
            (head.get("repo") or {}).get("full_name") != pr["base"]["repo"]["full_name"]:
        return "done"
    findings = review_meta(review)[1]
    if not findings:
        return "done"
    fix = review_fix_count(review)
    return "human" if fix == 0 else "rework"


def check_rework_output(raw: str) -> dict:
    """Rework's structured result, or ValueError."""
    try:
        out = json.loads(raw or "")
    except json.JSONDecodeError as e:
        raise ValueError(f"no structured output: {e}") from None
    if not isinstance(out, dict) or not isinstance(out.get("left"), list) \
            or not isinstance(out.get("pushed"), bool) \
            or not all(isinstance(n, int) for n in out["left"]):
        raise ValueError(f"not {{left: [int], pushed: bool}}: {out!r}")
    return out


def unreviewed(review_sha: str | None, commits: list[str]) -> str | None:
    """The note for a PR whose head moved past its latest review, or None when
    there is nothing to say. `commits` is the PR's commits, oldest first."""
    if not review_sha or not commits:
        return None
    hits = [i for i, c in enumerate(commits) if c.startswith(review_sha)]
    if not hits:
        return ("The commit the latest Claude review read is no longer on this branch "
                "(rebased or force-pushed).")
    n = len(commits) - 1 - hits[-1]
    if n == 0:
        return None
    return f"{n} commit{'s' if n != 1 else ''} since the latest Claude review."


def is_review(comment: dict) -> bool:
    """A claude[bot] comment that is a review, not rework output or a request."""
    if comment["user"]["login"] != BOT:
        return False
    if marked(comment, REVIEW_MARK):
        return True
    body = (comment.get("body") or "").lstrip()
    return (comment["created_at"] < LEGACY_BEFORE and not body.startswith("<!-- factory:")
            and not body.startswith(REVIEW_REQUEST))


# `skip 2, 3`, `Skip: #2`, `skip findings 2-4`. One line only: [ \t], not \s.
_SKIP_RE = re.compile(r"^[ \t]*skip[ \t]*:?[ \t]*(?:findings?[ \t]+)?([#0-9][#0-9, \t-]*)",
                      re.IGNORECASE | re.MULTILINE)


def struck_findings(comments: list[dict], after: str) -> list[int]:
    """Finding numbers an operator struck with `skip ...` after `after`."""
    struck: set[int] = set()
    for c in comments:
        if c.get("author_association") not in OPERATOR_ASSOCIATIONS or c["created_at"] <= after:
            continue
        for m in _SKIP_RE.finditer(c.get("body") or ""):
            for lo, hi in re.findall(r"(\d+)(?:[ \t]*-[ \t]*(\d+))?", m.group(1)):
                lo_i = int(lo); hi_i = int(hi) if hi else lo_i
                struck.update(range(lo_i, min(hi_i, lo_i + 50) + 1))
    return sorted(struck)


def decide_rework(pr: dict, comments: list[dict]) -> dict:
    """Refuse or proceed. Returns {proceed, reason, skip, run}."""
    head = pr["head"]
    if head["ref"].startswith("epic/"):
        return {"proceed": False, "reason":
                "Rework never pushes to an `epic/*` branch: an epic advances "
                "locally under its coordinator (ADR 0071)."}
    if (head.get("repo") or {}).get("full_name") != pr["base"]["repo"]["full_name"]:
        return {"proceed": False, "reason":
                "Rework does not push to a fork's branch."}
    # Admitted attempts, not finished runs: a run that pushed and then died
    # before its summary still used a slot.
    attempts = [c for c in comments if marked(c, ATTEMPT_MARK)]
    summaries = [c for c in comments if c["user"]["login"] == BOT and marked(c, REWORK_MARK)]
    done = max(len(attempts), len(summaries))
    if done >= REWORK_CAP:
        return {"proceed": False, "handoff": True, "reason":
                f"This PR has had {done} rework runs; the cap is {REWORK_CAP}. "
                "It is labelled `ready-for-human`: the rest is yours to fix by hand."}
    reviews = [c for c in comments if is_review(c)]
    if not reviews:
        return {"proceed": False, "reason":
                "There is no Claude review on this PR yet, so there is "
                "nothing to rework. Comment `@claude review` first."}
    latest = max(reviews, key=lambda c: c["created_at"])
    if review_meta(latest)[1] == 0:
        return {"proceed": False, "reason":
                "The latest Claude review found nothing to rework."}
    if review_fix_count(latest) == 0:
        return {"proceed": False, "handoff": True, "reason":
                "Every finding in the latest Claude review needs a decision; "
                "it is labelled `ready-for-human`."}
    last_run = max((c["created_at"] for c in attempts + summaries), default="")
    if last_run > latest["created_at"]:
        return {"proceed": False, "reason":
                "There is no review since the last rework run, so it would "
                "rework findings already worked. Comment `@claude review` first."}
    return {"proceed": True, "reason": "", "run": done + 1,
            "review_id": latest["id"], "review_url": latest["html_url"],
            "skip": struck_findings(comments, latest["created_at"])}


def decide_triage(issue: dict, operator: str, action: str, comments: list[dict]) -> tuple[bool, str]:
    """Whether triage runs on this issue."""
    if "pull_request" in issue:
        return False, "a pull request"
    if action == "opened":
        if issue["user"]["login"].endswith("[bot]"):
            return False, "opened by a bot"
        if issue.get("parent"):
            return False, f"a sub-issue of #{issue['parent']}"
        if LOCAL_LABEL in {l["name"] for l in issue.get("labels", [])}:
            return False, f"labelled {LOCAL_LABEL}"
        if any(marked(c, TRIAGE_MARK) for c in comments):
            return False, "already triaged"
    return True, ""


def check_triage_output(raw: str) -> dict:
    """The model's structured output, or ValueError. The label is allowlisted
    and the comment bounded here: an issue's text reaches the model, so what it
    returns is treated as untrusted."""
    try:
        out = json.loads(raw or "")
    except json.JSONDecodeError as e:
        raise ValueError(f"no structured output: {e}") from None
    if not isinstance(out, dict):
        raise ValueError(f"structured output is a {type(out).__name__}, not an object")
    label, comment = out.get("label"), out.get("comment")
    if label not in TRIAGE_LABELS:
        raise ValueError(f"label {label!r} is not one of {', '.join(TRIAGE_LABELS)}")
    if not isinstance(comment, str) or not comment.strip():
        raise ValueError("empty comment")
    comment = comment.strip()
    if len(comment) > TRIAGE_COMMENT_MAX:
        raise ValueError(f"comment is {len(comment)} characters; the limit is {TRIAGE_COMMENT_MAX}")
    if _SECRET_RE.search(comment):
        raise ValueError("comment contains a credential-shaped string")
    # No mentions: a zero-width space after @ keeps the text, drops the ping.
    comment = comment.replace("@", "@\u200b")
    # The two flags only steer ready-for-agent; anything but a real boolean
    # is kept as unknown, which triage_verdict reads as "maybe".
    flags = {k: out[k] for k in ("touches_firmware", "needs_hardware") if isinstance(out.get(k), bool)}
    return {"label": label, "comment": comment, **flags}


def triage_verdict(out: dict, writer: bool, body: str,
                   labels: Iterable[str] = ()) -> tuple[str, str]:
    """The label triage applies, and a note when it was not the model's.

    `ready-for-agent` sends the ticket straight to the cloud implementer, so it
    is granted only when all hold: someone with write access filed it (a
    stranger's text never steers a run that pushes code), it needs neither
    firmware nor hardware, it carries acceptance criteria (`- [ ]`), and it is
    not labelled `built-locally` (the `triage` label runs triage on such a
    ticket, but decide_implement() refuses it, so "Sent to the cloud
    implementer" would be false). Otherwise it becomes `ready-for-human`, with
    the reason. `labels` are the issue's label names."""
    label = out["label"]
    if label != "ready-for-agent":
        return label, ""
    why = []
    local = LOCAL_LABEL in labels
    if local:
        why.append(f"it is labelled `{LOCAL_LABEL}`")
    if not writer:
        why.append("it was filed by someone without write access")
    if out.get("touches_firmware") is not False:
        why.append("it may touch firmware, which is built on the operator's machine")
    if out.get("needs_hardware") is not False:
        why.append("it may need the board or other hardware")
    if not re.search(r"^\s*[-*] \[ \]", body or "", re.MULTILINE):
        why.append("it has no acceptance criteria (`- [ ]`)")
    if why:
        # The remedy is its own sentence: inside the list it would run into
        # the next reason and read as the whole fix.
        remedy = (f" To hand it to the factory, remove `{LOCAL_LABEL}`, then add `triage`."
                  if local else "")
        return "ready-for-human", "Not sent to the implementer: " + "; ".join(why) + "." + remedy
    return label, ""


def agent_branch(number: int, title: str) -> str:
    """The implementer's branch for an issue: agent/<n>-<slug of the title>."""
    slug = re.sub(r"[^a-z0-9]+", "-", title.lower()).strip("-")[:40].rstrip("-")
    return f"agent/{number}-{slug}" if slug else f"agent/{number}"


def decide_implement(issue: dict, comments: list[dict], open_agent_prs: list[str]) -> dict:
    """Refuse or proceed for the cloud implementer. Returns {proceed, reason}."""
    labels = {l["name"] for l in issue.get("labels", [])}
    if issue.get("state") != "open" or "pull_request" in issue:
        return {"proceed": False, "reason": "not an open issue"}
    if issue.get("parent"):
        return {"proceed": False, "reason":
                f"a sub-issue of #{issue['parent']}: its epic's coordinator builds it"}
    # Before the factory-failure branch: the coordinator's own ready-for-agent
    # and in-progress on such a ticket must never start a cloud run.
    if LOCAL_LABEL in labels:
        return {"proceed": False, "reason":
                f"labelled `{LOCAL_LABEL}`: the coordinator builds it on the operator's machine"}
    failure = "factory-failure" in labels
    if not failure and "ready-for-agent" not in labels:
        return {"proceed": False, "reason": "not labelled `ready-for-agent`"}
    if not failure and issue.get("author_association") not in OPERATOR_ASSOCIATIONS:
        return {"proceed": False, "reason": "filed by someone without write access"}
    if open_agent_prs:
        return {"proceed": False, "reason": f"an agent PR is already open: {', '.join(open_agent_prs)}"}
    tries = sum(1 for c in comments if marked(c, IMPLEMENT_MARK))
    if tries >= IMPLEMENT_CAP:
        return {"proceed": False, "handoff": True, "reason":
                f"the cloud implementer has tried {tries} times; the cap is {IMPLEMENT_CAP}"}
    return {"proceed": True, "reason": "", "attempt": tries + 1,
            "branch": agent_branch(issue["number"], issue.get("title") or "")}


def firmware_touched(paths: list[str]) -> list[str]:
    """The paths among `paths` that only a firmware build can check."""
    return [p for p in paths if any(p == f or p.startswith(f) for f in FIRMWARE_PATHS)]


def retro_paths_ok(paths: list[str]) -> list[str]:
    """The paths a retro PR may not change."""
    return [p for p in paths
            if not any(p == a or (a.endswith("/") and p.startswith(a)) for a in RETRO_PATHS)]


def check_retro(out: dict, pr: dict | None, files: list[str], since: str,
                last_commit: str | None) -> list[str]:
    """Problems with a retro run's result; empty when it is sound. The open
    retro PR is checked whatever the model says it did."""
    problems = []
    outcome = out.get("outcome")
    if outcome not in ("opened", "updated", "nothing"):
        problems.append(f"outcome {outcome!r} is not opened, updated or nothing")
    bad = retro_paths_ok(files) if pr else []
    if bad:
        problems.append("the retro PR changes files outside the instructions: " + ", ".join(bad))
    fresh = bool(last_commit) and last_commit >= since
    if outcome == "nothing":
        if not (out.get("reason") or "").strip():
            problems.append("nothing opened, and no reason given")
        if pr and fresh:
            problems.append(f"outcome is nothing but {RETRO_BRANCH} has a commit since {since}")
    elif outcome in ("opened", "updated"):
        if pr is None:
            problems.append(f"outcome is {outcome} but no open PR from {RETRO_BRANCH}")
        elif not fresh:
            problems.append(f"{RETRO_BRANCH} has no commit since {since}")
    return problems


def marked_since(comments: list[dict], user: str, mark: str, since: str) -> int:
    return sum(1 for c in comments
               if c["user"]["login"] == user and c["created_at"] >= since
               and (not mark or marked(c, mark)))


def pinned_tools(workflow: str) -> dict[str, str]:
    """{env name: version} for each PINNED_TOOLS entry in a workflow's text."""
    pins = {}
    for name in PINNED_TOOLS:
        m = re.search(rf"^\s*{name}:\s*['\"]?v?([0-9][0-9.]*)", workflow, re.MULTILINE)
        if m:
            pins[name] = m.group(1)
    return pins


def _ver(v: str) -> tuple[int, ...]:
    return tuple(int(p) for p in v.lstrip("v").split(".") if p.isdigit())


def tools_behind(pins: dict[str, str], latest: dict[str, tuple[str, str]], now: str,
                 cooldown_days: int = TOOLS_COOLDOWN_DAYS) -> list[str]:
    """Lines naming each pinned tool with a newer release out past the cooldown.

    `latest` maps env name to (tag, published_at), as GitHub's API gives them."""
    from datetime import datetime, timedelta
    t_now = datetime.fromisoformat(now.replace("Z", "+00:00"))
    lines = []
    for name, pinned in sorted(pins.items()):
        if name not in latest:
            continue
        tag, published = latest[name]
        aged = datetime.fromisoformat(published.replace("Z", "+00:00")) <= t_now - timedelta(days=cooldown_days)
        if _ver(tag) > _ver(pinned) and aged:
            lines.append(f"- `{name}` ({PINNED_TOOLS[name]}): pinned {pinned}, latest {tag.lstrip('v')} "
                         f"released {published[:10]}")
    return lines


def should_dispatch_fix(run: dict) -> bool:
    """A failure gets one fix run, unless the failed run was itself the
    implementer: fixes never chain (software-factory skill, "Fix task")."""
    return run.get("name") != "Claude Implement"


def failure_body(run: dict, log_tail: str) -> str:
    return (f"{FAILURE_MARK}\n**{run['name']}** run [{run['id']}]({run['html_url']}) "
            f"failed ({run['event']} on `{run['head_branch']}`, {run['updated_at']}).\n\n"
            f"<details><summary>Log tail</summary>\n\n~~~~~~\n{log_tail.replace('~~~~~~', '~ ~ ~')}\n~~~~~~\n</details>\n\n"
            "A fix run is dispatched for a new failure issue (never for a failed fix); its PR goes "
            "through review to the operator, as every change to the software factory does.")


# --- GitHub I/O ---------------------------------------------------------------

def gh(*args: str, input: str | None = None) -> str:
    r = subprocess.run(["gh", *args], input=input, capture_output=True, text=True,
                       stdin=None if input is not None else subprocess.DEVNULL)
    if r.returncode != 0:
        sys.exit(f"gh {' '.join(args)} failed ({r.returncode}): {r.stderr.strip()}")
    return r.stdout


def gh_json(*args: str):
    return json.loads(gh(*args) or "null")


def comments_of(repo: str, n: int) -> list[dict]:
    pages = gh_json("api", "--paginate", "--slurp", f"repos/{repo}/issues/{n}/comments?per_page=100")
    return [c for page in pages for c in page]


def comment(repo: str, n: int, body: str) -> None:
    gh("api", "-X", "POST", f"repos/{repo}/issues/{n}/comments", "-F", "body=@-", input=body)


def output(**kv) -> None:
    """Write step outputs (GITHUB_OUTPUT), or print them when run locally."""
    path = os.environ.get("GITHUB_OUTPUT")
    lines = []
    for k, v in kv.items():
        v = v if isinstance(v, str) else json.dumps(v)
        lines.append(f"{k}<<__EOF__\n{v}\n__EOF__" if "\n" in v else f"{k}={v}")
    if path:
        with open(path, "a", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
    print("\n".join(lines))


# --- subcommands --------------------------------------------------------------

def cmd_rework_gate(a) -> int:
    pr = gh_json("api", f"repos/{a.repo}/pulls/{a.pr}")
    comments = comments_of(a.repo, a.pr)
    d = decide_rework(pr, comments)
    # The claim: removing the label is what stops a second run on the same work.
    # Removed only when present, so any error from the delete is a real one.
    if any(l["name"] == "claude-rework" for l in pr.get("labels", [])):
        gh("api", "-X", "DELETE", "--silent", f"repos/{a.repo}/issues/{a.pr}/labels/claude-rework")
    if not d["proceed"]:
        if d.get("handoff"):
            # The loop's end: the PR waits for a human (software-factory skill).
            gh("issue", "edit", str(a.pr), "--repo", a.repo, "--add-label", "ready-for-human")
        comment(a.repo, a.pr, f"{REFUSED_MARK}\nRework refused. {d['reason']}")
        output(proceed="false")
        return 0
    skip = ", ".join(map(str, d["skip"])) or "none"
    comment(a.repo, a.pr, f"{ATTEMPT_MARK}\nRework run {d['run']} of {REWORK_CAP} started "
            f"on [the latest review]({d['review_url']}). Struck findings, as read from "
            f"your `skip` comments: {skip}. {os.environ.get('RUN_URL', '')}".rstrip())
    output(proceed="true", run=str(d["run"]), review_url=d["review_url"],
           skip=skip, branch=pr["head"]["ref"])
    return 0


def cmd_triage_gate(a) -> int:
    issue = gh_json("api", f"repos/{a.repo}/issues/{a.issue}")
    owner, name = a.repo.split("/")
    q = ("query($o:String!,$n:String!,$i:Int!){repository(owner:$o,name:$n)"
         "{issue(number:$i){parent{number}}}}")
    parent = gh_json("api", "graphql", "-f", f"query={q}", "-f", f"o={owner}",
                     "-f", f"n={name}", "-F", f"i={a.issue}")
    p = parent["data"]["repository"]["issue"]["parent"]
    issue["parent"] = p["number"] if p else None
    ok, why = decide_triage(issue, a.operator, a.action, comments_of(a.repo, a.issue))
    print(f"triage #{a.issue}: {'run' if ok else 'skip, ' + why}")
    output(proceed="true" if ok else "false")
    return 0


def cmd_triage_apply(a) -> int:
    try:
        out = check_triage_output(os.environ.get("TRIAGE_OUTPUT", ""))
    except ValueError as e:
        print(f"::error::Triage produced no usable result: {e}")
        return 1
    issue = gh_json("api", f"repos/{a.repo}/issues/{a.issue}")
    writer = issue.get("author_association") in OPERATOR_ASSOCIATIONS
    label, note = triage_verdict(out, writer, issue.get("body") or "",
                                 [l["name"] for l in issue.get("labels", [])])
    tail = ("_Automated triage. Sent to the cloud implementer; the operator merges its PR._"
            if label == "ready-for-agent" else
            "_Automated triage. The operator decides what gets built._")
    # The evidence first: a label with no comment explains nothing.
    comment(a.repo, a.issue, f"{TRIAGE_MARK}\n**Triage:** `{label}`\n\n{out['comment']}\n\n"
            + (f"{note}\n\n" if note else "") + tail)
    gh("issue", "edit", str(a.issue), "--repo", a.repo, "--add-label", label)
    if a.action == "labeled":
        gh("issue", "edit", str(a.issue), "--repo", a.repo, "--remove-label", "triage")
    if label == "ready-for-agent":
        # A label set with the workflow token starts no workflow; a dispatch does.
        gh("workflow", "run", "claude-implement.yml", "--repo", a.repo, "-f", f"issue={a.issue}")
    print(f"#{a.issue}: {label}" + (f" ({note})" if note else ""))
    return 0


def cmd_retro_check(a) -> int:
    try:
        out = json.loads(os.environ.get("RETRO_OUTPUT", "") or "")
    except json.JSONDecodeError:
        print("::error::The retro produced no structured output.")
        return 1
    prs = gh_json("pr", "list", "--repo", a.repo, "--head", RETRO_BRANCH, "--state", "open",
                  "--json", "number,files,commits")
    pr = prs[0] if prs else None
    files = [f["path"] for f in pr["files"]] if pr else []
    last = max((c["committedDate"] for c in pr["commits"]), default=None) if pr else None
    problems = check_retro(out, pr, files, a.since, last)
    print(json.dumps(out, indent=2))
    for p in problems:
        print(f"::error::{p}")
    return 1 if problems else 0


def cmd_guard(a) -> int:
    # The action returned before any session when its `conclusion` output is
    # empty. On a PR that edits this workflow that is by design: the token
    # exchange refuses a workflow that differs from main's. Anything else
    # empty is a failure like any other.
    if a.workflow and a.event == "pull_request" and not a.conclusion:
        same = subprocess.run(["git", "diff", "--quiet", "origin/main", a.sha, "--", a.workflow])
        if same.returncode == 1:
            msg = (f"{a.workflow} differs from main in this PR, so the action "
                   "could not run here. It runs once the change is on main.")
            print(msg)
            if a.skip_note:
                comment(a.repo, a.number, f"{a.skip_note}\n{msg}")
            return 0
    comments = comments_of(a.repo, a.number)
    if a.require_findings:
        # A posted blocker must fail too, rather than report a review that
        # never happened as successful (#556).
        comments = [c for c in comments if review_complete(c)]
    n = marked_since(comments, a.user, a.mark, a.since)
    print(f"{a.user} comments on #{a.number} since {a.since} starting with {a.mark or 'anything'}: {n}")
    if n < 1:
        print(f"::error::The run posted no {a.what} on #{a.number}.")
        return 1
    return 0


def cmd_review_stop(a) -> int:
    """Claude Stop hook: recover a silent finish once, then leave the outer
    guard to fail the run if the continuation still posted no review.
    https://code.claude.com/docs/en/hooks#stop
    """
    event = json.load(sys.stdin)
    # Before the GitHub lookup: a hook killed at its timeout still leaves a line.
    review_stop_trace(event, "entered")
    if event.get("stop_hook_active"):
        review_stop_trace(event, "allow")
        print("{}")
        return 0
    try:
        comments = [c for c in comments_of(a.repo, a.number) if review_complete(c)]
        missing = marked_since(comments, BOT, REVIEW_MARK, a.since) == 0
        problem = "No completed review comment was posted during this run."
    except (SystemExit, json.JSONDecodeError) as e:
        # gh() exits on transport/API failure; keep stdout valid hook JSON
        # while preserving the real error on stderr.
        print(f"review-stop: {e}", file=sys.stderr)
        missing = True
        problem = "Could not verify the review comment on GitHub; see the hook error."
    review_stop_trace(event, "block" if missing else "allow")
    if missing:
        print(json.dumps({"decision": "block", "reason": (
            f"{problem} Finish the review and post it with gh pr comment {a.number} "
            f"--repo {a.repo}, using the factory:review marker and counts from the prompt. "
            "Wait for the delegated reviewer to finish before posting. "
            "If you cannot finish, post complete=0, number the blocker as a [decide] finding and include it in N; "
            "do not claim a clean review. "
            "This is the only completion reminder; the workflow guard still requires complete=1.")}))
    else:
        print("{}")
    return 0


def review_stop_trace(event: dict, outcome: str) -> None:
    """Record that the Stop hook fired, for the guard step to print (#552):
    the action hides the session, so without this a silent finish cannot
    say whether the hook ran."""
    path = os.environ.get("FACTORY_REVIEW_TRACE")
    if not path:
        return
    from datetime import datetime, timezone
    line = (f"{datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')} review-stop "
            f"stop_hook_active={bool(event.get('stop_hook_active'))} outcome={outcome}\n")
    try:
        with open(path, "a", encoding="utf-8") as fh:
            fh.write(line)
    except OSError as e:
        print(f"review-stop: cannot write trace {path}: {e}", file=sys.stderr)


def cmd_file_failure(a) -> int:
    run = gh_json("api", f"repos/{a.repo}/actions/runs/{a.run_id}")
    r = subprocess.run(["gh", "run", "view", str(a.run_id), "--repo", a.repo, "--log-failed"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        tail = f"(could not read the log: gh exited {r.returncode}: {r.stderr.strip()[-500:]})"
    else:
        plain = re.sub(r"\x1b\[[0-9;]*[A-Za-z]|\ufeff", "", r.stdout)  # colour codes, BOM
        tail = "\n".join(plain.splitlines()[-a.lines:]) or "(no failed-step log available)"
    body = failure_body(run, tail)
    open_ = gh_json("issue", "list", "--repo", a.repo, "--label", FAILURE_LABEL,
                    "--state", "open", "--json", "number", "--limit", "1")
    if open_:
        comment(a.repo, open_[0]["number"], body)
        print(f"commented on #{open_[0]['number']}")
    else:
        url = gh("issue", "create", "--repo", a.repo, "--label", FAILURE_LABEL,
                 "--title", "A software factory run failed", "--body-file", "-", input=body).strip()
        print(f"opened {url}")
        if should_dispatch_fix(run):
            number = url.rstrip("/").rsplit("/", 1)[-1]
            gh("workflow", "run", "claude-implement.yml", "--repo", a.repo,
               "-f", f"issue={number}", "-f", "workflows=true")
            print(f"fix run dispatched for #{number}")
    return 0


def cmd_review_staleness(a) -> int:
    """Keep one note on the PR while its head is past the latest review."""
    comments = comments_of(a.repo, a.pr)
    reviews = [c for c in comments if is_review(c)]
    sha = review_meta(max(reviews, key=lambda c: c["created_at"]))[0] if reviews else None
    pages = gh_json("api", "--paginate", "--slurp", f"repos/{a.repo}/pulls/{a.pr}/commits?per_page=100")
    commits = [c["sha"] for page in pages for c in page]
    note = unreviewed(sha, commits)
    mine = [c for c in comments if marked(c, UNREVIEWED_MARK)]
    if note:
        body = (f"{UNREVIEWED_MARK}\n⏳ {note} Comment `@claude review`, or add the "
                "`claude-review` label, for a fresh one.")
        if mine:
            gh("api", "-X", "PATCH", f"repos/{a.repo}/issues/comments/{mine[-1]['id']}",
               "-F", "body=@-", input=body)
        else:
            comment(a.repo, a.pr, body)
    for c in (mine if not note else mine[:-1]):
        gh("api", "-X", "DELETE", f"repos/{a.repo}/issues/comments/{c['id']}")
    if note:
        # The clean review no longer covers the head.
        labels = gh_json("api", f"repos/{a.repo}/issues/{a.pr}/labels")
        if any(l["name"] == "ready-to-merge" for l in labels):
            gh("api", "-X", "DELETE", "--silent", f"repos/{a.repo}/issues/{a.pr}/labels/ready-to-merge")
    print(note or "the latest review is current (or predates commit tracking)")
    return 0


def cmd_review_next(a) -> int:
    """After a review: start rework, hand the PR to the operator, or stop."""
    pr = gh_json("api", f"repos/{a.repo}/pulls/{a.pr}")
    comments = comments_of(a.repo, a.pr)
    reviews = [c for c in comments if is_review(c) and c["created_at"] >= a.since]
    latest = max(reviews, key=lambda c: c["created_at"]) if reviews else None
    step = after_review(pr, latest)
    if step == "rework":
        gh("workflow", "run", "claude-rework.yml", "--repo", a.repo, "--ref",
           pr["base"]["repo"]["default_branch"], "-f", f"pr={a.pr}")
        print(f"#{a.pr}: rework dispatched")
    elif step == "human":
        gh("issue", "edit", str(a.pr), "--repo", a.repo, "--add-label", "ready-for-human")
        comment(a.repo, a.pr, f"{REFUSED_MARK}\nEvery finding in the latest review needs a "
                "decision, so no rework runs: labelled `ready-for-human`.")
        print(f"#{a.pr}: every finding needs a decision; ready-for-human")
    else:
        if latest is not None and review_meta(latest)[1] == 0:
            # Clean review: a marker for the operator, removed by the next push.
            gh("issue", "edit", str(a.pr), "--repo", a.repo, "--add-label", "ready-to-merge")
            print(f"#{a.pr}: review found nothing; ready-to-merge")
        else:
            print(f"#{a.pr}: nothing to rework")
    return 0


def cmd_rework_outcome(a) -> int:
    """Label the PR ready-for-human when rework left any finding."""
    try:
        out = check_rework_output(os.environ.get("REWORK_OUTPUT", ""))
    except ValueError as e:
        print(f"::error::Rework returned no usable result: {e}")
        return 1
    if out["left"]:
        gh("issue", "edit", str(a.pr), "--repo", a.repo, "--add-label", "ready-for-human")
        print(f"#{a.pr}: left {out['left']}; ready-for-human")
    else:
        print(f"#{a.pr}: nothing left (pushed: {out['pushed']})")
    return 0


def cmd_implement_gate(a) -> int:
    issue = gh_json("api", f"repos/{a.repo}/issues/{a.issue}")
    owner, name = a.repo.split("/")
    q = ("query($o:String!,$n:String!,$i:Int!){repository(owner:$o,name:$n)"
         "{issue(number:$i){parent{number}}}}")
    parent = gh_json("api", "graphql", "-f", f"query={q}", "-f", f"o={owner}",
                     "-f", f"n={name}", "-F", f"i={a.issue}")["data"]["repository"]["issue"]["parent"]
    issue["parent"] = parent["number"] if parent else None
    prs = gh_json("pr", "list", "--repo", a.repo, "--state", "open", "--search",
                  f"head:agent/{a.issue}-", "--json", "number,headRefName")
    mine = [f"#{p['number']}" for p in prs
            if p["headRefName"] == f"agent/{a.issue}" or p["headRefName"].startswith(f"agent/{a.issue}-")]
    d = decide_implement(issue, comments_of(a.repo, a.issue), mine)
    if not d["proceed"]:
        print(f"#{a.issue}: not built here: {d['reason']}")
        if d.get("handoff"):
            gh("issue", "edit", str(a.issue), "--repo", a.repo, "--remove-label", "ready-for-agent",
               "--add-label", "ready-for-human")
            comment(a.repo, a.issue, f"{REFUSED_MARK}\nNot built in the cloud: {d['reason']}. "
                    "Labelled `ready-for-human`.")
        output(proceed="false")
        return 0
    # The claim: the label swap is what stops a second run on the same ticket.
    labels = {l["name"] for l in issue.get("labels", [])}
    edit = ["issue", "edit", str(a.issue), "--repo", a.repo, "--add-label", "in-progress"]
    if "ready-for-agent" in labels:
        edit += ["--remove-label", "ready-for-agent"]
    gh(*edit)
    comment(a.repo, a.issue, f"{IMPLEMENT_MARK}\nCloud implementer, attempt {d['attempt']} of "
            f"{IMPLEMENT_CAP}, on branch `{d['branch']}`. {os.environ.get('RUN_URL', '')}".rstrip())
    output(proceed="true", branch=d["branch"], attempt=str(d["attempt"]))
    return 0


def cmd_implement_check(a) -> int:
    """After the implementer: a PR must exist; firmware or no PR hands off."""
    prs = gh_json("pr", "list", "--repo", a.repo, "--state", "open", "--head", a.branch,
                  "--json", "number,files,url")
    if not prs:
        gh("issue", "edit", str(a.issue), "--repo", a.repo, "--remove-label", "in-progress",
           "--add-label", "ready-for-human")
        comment(a.repo, a.issue, f"{REFUSED_MARK}\nThe cloud implementer opened no pull request "
                "(see its comment above, or the run). Labelled `ready-for-human`.")
        print(f"::error::No PR from {a.branch}.")
        return 1
    pr = prs[0]
    fw = firmware_touched([f["path"] for f in pr["files"]])
    if fw:
        gh("issue", "edit", str(pr["number"]), "--repo", a.repo, "--add-label", "ready-for-human")
        comment(a.repo, pr["number"], f"{REFUSED_MARK}\nThis PR touches firmware the cloud cannot "
                f"build or check ({', '.join(fw[:6])}). Labelled `ready-for-human`: build and "
                "bench it on the operator's machine before merging.")
    print(f"#{a.issue}: {pr['url']}" + (f" (firmware: {fw})" if fw else ""))
    return 0


def cmd_tool_versions(a) -> int:
    """Keep one open issue listing pinned CI tools that are behind; close it when none are."""
    from datetime import datetime, timezone
    pins = pinned_tools(open(a.workflow, encoding="utf-8").read())
    if set(pins) != set(PINNED_TOOLS):
        print(f"::error::{a.workflow} pins {sorted(pins)}, expected {sorted(PINNED_TOOLS)}")
        return 1
    latest = {}
    for name in pins:
        rel = gh_json("api", f"repos/{PINNED_TOOLS[name]}/releases/latest")
        latest[name] = (rel["tag_name"], rel["published_at"])
    now = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    behind = tools_behind(pins, latest, now)
    found = gh_json("issue", "list", "--repo", a.repo, "--state", "open", "--search",
                    f'"{TOOLS_MARK}" in:body', "--json", "number", "--limit", "1")
    issue = found[0]["number"] if found else None
    if behind:
        body = (f"{TOOLS_MARK}\nVerification downloads these by version, so Dependabot does "
                f"not see them. Bump the version and its SHA256 in `{a.workflow}` "
                "(the digest is on the release's asset in GitHub's API), then run "
                "`make lint-workflows`.\n\n" + "\n".join(behind))
        if issue:
            gh("issue", "edit", str(issue), "--repo", a.repo, "--body-file", "-", input=body)
        else:
            issue = gh("issue", "create", "--repo", a.repo, "--title", "Pinned CI tools are behind",
                       "--label", "dependencies", "--body-file", "-", input=body).strip()
        print("\n".join(behind), f"\nrecorded on {issue}", sep="")
    elif issue:
        gh("issue", "close", str(issue), "--repo", a.repo, "--reason", "completed",
           "--comment", "Every pinned CI tool is on its latest release.")
        print(f"all current; closed #{issue}")
    else:
        print("all pinned CI tools current")
    return 0


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--repo", default=os.environ.get("GITHUB_REPOSITORY"))
    sub = p.add_subparsers(dest="cmd", required=True)

    s = sub.add_parser("rework-gate"); s.add_argument("--pr", type=int, required=True)
    s.set_defaults(fn=cmd_rework_gate)

    s = sub.add_parser("triage-gate"); s.add_argument("--issue", type=int, required=True)
    s.add_argument("--operator", required=True); s.add_argument("--action", required=True)
    s.set_defaults(fn=cmd_triage_gate)

    s = sub.add_parser("triage-apply"); s.add_argument("--issue", type=int, required=True)
    s.add_argument("--action", required=True); s.set_defaults(fn=cmd_triage_apply)

    s = sub.add_parser("retro-check"); s.add_argument("--since", required=True)
    s.set_defaults(fn=cmd_retro_check)

    s = sub.add_parser("guard"); s.add_argument("--number", type=int, required=True)
    s.add_argument("--since", required=True); s.add_argument("--user", default=BOT)
    s.add_argument("--mark", default=""); s.add_argument("--what", default="comment")
    s.add_argument("--workflow", default=""); s.add_argument("--event", default="")
    s.add_argument("--sha", default="HEAD")
    s.add_argument("--conclusion", default="", help="the action step's conclusion output")
    s.add_argument("--skip-note", default="", help="marker for a comment when the action skipped")
    s.add_argument("--require-findings", action="store_true",
                   help="count only review comments whose marker carries findings=<n>")
    s.set_defaults(fn=cmd_guard)

    s = sub.add_parser("review-stop"); s.add_argument("--number", type=int, required=True)
    s.add_argument("--since", required=True); s.set_defaults(fn=cmd_review_stop)

    s = sub.add_parser("implement-gate"); s.add_argument("--issue", type=int, required=True)
    s.set_defaults(fn=cmd_implement_gate)

    s = sub.add_parser("implement-check"); s.add_argument("--issue", type=int, required=True)
    s.add_argument("--branch", required=True); s.set_defaults(fn=cmd_implement_check)

    s = sub.add_parser("review-next"); s.add_argument("--pr", type=int, required=True)
    s.add_argument("--since", required=True, help="only reviews posted since this run started")
    s.set_defaults(fn=cmd_review_next)

    s = sub.add_parser("rework-outcome"); s.add_argument("--pr", type=int, required=True)
    s.set_defaults(fn=cmd_rework_outcome)

    s = sub.add_parser("review-staleness"); s.add_argument("--pr", type=int, required=True)
    s.set_defaults(fn=cmd_review_staleness)

    s = sub.add_parser("tool-versions")
    s.add_argument("--workflow", default=".github/workflows/verification.yml")
    s.set_defaults(fn=cmd_tool_versions)

    s = sub.add_parser("file-failure"); s.add_argument("--run-id", type=int, required=True)
    s.add_argument("--lines", type=int, default=60); s.set_defaults(fn=cmd_file_failure)

    a = p.parse_args(argv)
    if not a.repo:
        p.error("--repo or GITHUB_REPOSITORY is required")
    return a.fn(a)


if __name__ == "__main__":
    sys.exit(main())
