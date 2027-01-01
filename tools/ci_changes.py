#!/usr/bin/env python3
"""Which Verification jobs a change needs: changed paths in, one line per class out.

Reads the changed paths on stdin, one per line (a rename passes both its old
and its new path), and prints `<class>=true|false` for each class, in the
form `$GITHUB_OUTPUT` takes. `.github/workflows/verification.yml`'s `changes`
job runs it on the pull request's files or the pushed range, and every job
or step that can be skipped is skipped only on its own class saying `false`
(#355).

    git diff --name-only HEAD~1 | python3 tools/ci_changes.py

| Class      | Runs                          |
|------------|-------------------------------|
| `boards`   | the `artoo` and `firebeetle2` jobs |
| `native`   | Native tests                  |
| `analysis` | Static analysis               |
| `web`      | Web logic tests               |
| `tools`    | Tooling tests                 |

The drift checks, "Board jobs cover the budgets" and actionlint belong to no
class: they run on every event.

**It fails closed.** A path no rule names turns every class on, so a new
directory runs everything until someone decides what reads it. An empty list
does too. `--all REASON` prints every class on, for the cases the workflow
cannot list the files at all.

Each rule names the classes whose jobs READ the path, measured from the jobs
rather than guessed from the directory name:

- The board jobs build from `src/`, `include/`, `lib/`, `data/`, `boards/`,
  `partitions/` and `platformio.ini`, and run Python from `tools/`: the
  scripts `platformio.ini` names (`extra_scripts`) and the board jobs in
  `verification.yml` call, and whatever those reach. What they reach is
  computed on every run, not listed: `build_reach()` follows every import and
  every `<name>.py` string from those roots, so a new import is followed the
  day it lands. A `tools/**/*.py` inside that set turns `boards` on; one
  outside it, such as the software factory's scripts, runs the tooling tests
  only. If either root file cannot be read, every `tools/` Python file turns
  `boards` on, as before. `tools/*.json` always does.
- `astropixels/` is protoR2astropixels, the Dome Controller firmware
  (ADR 0072). The `artoo` job builds and size-checks it on the same framework
  pool, its native suites are in the native job, and the tooling tests read
  it (no dome file may reach `config.h`; its pages' colors are checked).
- `data/fw-version.json` and `data/fs-version.json` turn nothing on. Every
  build stamps both afresh from git (`tools/extract_version.py`, a `pre:`
  script), and no test reads the committed copies. They are what
  version-sync.yml commits to main after every push, so without this rule no
  push to main could come out documentation-only.
- The native suite (`test_filter = test_native/*`) compiles `src/`,
  `include/`, `lib/`, `test/stubs/`, and opens `data/console_help.txt`,
  `data/asset-sets/` and `test/fixtures/protocol_mirror.json` at run time.
- The web suite reads `data/`, plus `include/component_registry.inc`
  (`test/test_web/helpers/configuration_surface.js`) and
  `tests/fixtures/dome_layout_mk4.json` (`test_guided_setup.js`). Nothing
  else outside `data/`.
- The tooling tests read far more than `tools/`: they scan `src/` and
  `include/`, read `data/`, `docs/*.yaml`, `bench/`, `test/playwright/` and
  `tests/fixtures/`, and `.github/workflows/`; `make test-tools` also runs
  `tests/hooks/`, which runs `.claude/hooks/` (wired by
  `.claude/settings.json`), and `tools/make_brief.py`'s tests render the
  coordinate-epic skill's two brief templates. The rest of `.claude/` is
  inert. `.github/actions/` and this file turn everything on: they
  define the jobs. So does `verification.yml`, unless `--base-workflow` gives
  its copy at the range's base and the two differ only in the `changes` job,
  which runs on every event and so is exercised by the run itself; then it
  turns on the tooling tests alone. The set-up inputs turn on the
  jobs that consume them: `Makefile` the tooling tests (no board job runs
  make), `package.json` and its lock the web and tooling tests, plus the
  boards when esbuild changed (it minifies the image; nothing else in them
  reaches a board build). That needs `--base-packages`, the two files at the
  range's base; without them a package change builds the boards too.
  `tools/requirements.txt` turns on boards and tooling. Any other
  workflow turns on `tools` alone, and the rest of `.github/` nothing.
- A spec sheet is read only by the wiring-card and product drift checks,
  which run on every event, so it needs no class of its own.

The GitHub lookups the `changes` job needs (base copies, the merge check)
live here too, behind `gh_api`, so tests answer them from recorded
responses (test/test_tools/fixtures/ci_changes_merges.json) and
`--replay-push <sha>` reruns a past merge locally. docs/factory.md "What
GitHub does that we rely on" lists the behaviour they assume.

Two switches narrow a run, each with its reason in the output:
`--draft` holds the board builds until the pull request is marked ready;
`--covered CLASSES --covered-by TEXT` turns off classes an earlier run
already passed on the identical tree (a merge to main whose tree its pull
request's green run tested). Neither can turn a class on.

Stdlib only: the `changes` job runs it on the runner's own python3, with no
setup step in front of it.
"""

from __future__ import annotations

import argparse
import ast
import io
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path, PurePosixPath

CLASSES = ("boards", "native", "analysis", "web", "tools")
ALL = CLASSES
NONE: tuple[str, ...] = ()

# Stamped by every build, from git: see the module docstring.
VERSION_STAMPS = frozenset({"data/fw-version.json", "data/fs-version.json"})

# Pictures outside data/ are not shipped in the image and no check reads them.
IMAGE_SUFFIXES = frozenset({".png", ".webp", ".jpg", ".jpeg", ".gif", ".svg"})

FIRMWARE = ("boards", "native", "analysis", "tools")


_REACH: set[str] | None | bool = False  # False: not computed yet

# verification.yml as it was at the range's base, when the caller supplies it
# (--base-workflow). None: unknown, so an edit to it runs everything.
BASE_WORKFLOW: str | None = None
WORKFLOW = ".github/workflows/verification.yml"


# package.json and package-lock.json at the range's base, when the caller
# supplies them (--base-packages). None: unknown, so a change to either keeps
# the board builds on.
BASE_PACKAGES: dict[str, str] | None = None
PACKAGE_FILES = ("package.json", "package-lock.json")


def esbuild_pins(package_json: str, lock: str) -> dict[str, object] | None:
    """Everything that decides which esbuild a build runs: its entry in
    package.json, and every `node_modules/esbuild` plus every
    `node_modules/@esbuild/*` platform package in the lock, nested copies
    included (version, resolved URL, integrity). None when
    either file is not JSON in the expected shape."""
    import json
    try:
        pkg, lck = json.loads(package_json), json.loads(lock)
        packages = lck["packages"]
    except (ValueError, KeyError, TypeError):
        return None
    if not isinstance(pkg, dict) or not isinstance(packages, dict):
        return None
    pins: dict[str, object] = {
        f"package.json {section}": (pkg.get(section) or {}).get("esbuild")
        for section in ("dependencies", "devDependencies", "optionalDependencies")
    }
    for key, entry in packages.items():
        # Nested copies too (`node_modules/x/node_modules/esbuild`): a
        # dependency that pins its own esbuild changes what a build may run.
        if key.endswith("node_modules/esbuild") or "node_modules/@esbuild/" in key:
            pins[key] = {k: entry.get(k) for k in ("version", "resolved", "integrity")}
    return pins


def packages_edit(base: dict[str, str] | None, root: Path) -> tuple[tuple[str, ...], str]:
    """What a change to the Node package files needs. esbuild minifies the web
    image every board build ships; nothing else in them reaches a board build."""
    on = ("boards", "web", "tools"), "Node packages: esbuild for the image, the web suite"
    if base is None:
        return on
    try:
        head = {name: (root / name).read_text(encoding="utf-8") for name in PACKAGE_FILES}
    except OSError:
        return on
    old = esbuild_pins(base.get("package.json", ""), base.get("package-lock.json", ""))
    new = esbuild_pins(head["package.json"], head["package-lock.json"])
    if old is None or new is None or old != new:
        return on
    return ("web", "tools"), "Node packages changed, esbuild did not: no board build reads them"


# --- GitHub lookups -----------------------------------------------------------
# Everything the `changes` job asks GitHub, in one place so a test can answer
# it from recorded responses and `--replay-push` can run it locally. Every
# function returns None (or nothing) on any failure, and the caller then keeps
# the classes on: a lookup that fails can only make a run heavier.

def gh_api(path: str, raw: bool = False) -> str | None:
    """`gh api <path>`'s output, or None when the call fails."""
    cmd = ["gh", "api", path] + (["-H", "Accept: application/vnd.github.raw"] if raw else [])
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return r.stdout if r.returncode == 0 else None


def _json(text: str | None):
    try:
        return json.loads(text) if text else None
    except ValueError:
        return None


def run_classes(jobs: dict) -> set[str]:
    """The classes a Verification run passed: `boards` when both board jobs
    succeeded, and each classed step of `checks` that succeeded."""
    steps = {"Native tests": "native", "Static analysis": "analysis",
             "Web logic tests": "web", "Tooling tests": "tools"}
    out: set[str] = set()
    all_jobs = jobs.get("jobs") or []
    boards = [j.get("conclusion") for j in all_jobs if j.get("name") in ("artoo", "firebeetle2")]
    if len(boards) == 2 and all(c == "success" for c in boards):
        out.add("boards")
    for job in all_jobs:
        if job.get("name") != "checks":
            continue
        for step in job.get("steps") or []:
            if step.get("conclusion") != "success":
                continue
            for label, name in steps.items():
                if label in (step.get("name") or ""):
                    out.add(name)
    return out


def merge_coverage(repo: str, sha: str, before: str, api=gh_api) -> tuple[set[str], str] | None:
    """The classes a merge to main need not run again, and what passed them.

    A pull request's run tested the PR merged into main as main was then,
    which is the head's own tree only when the head already contained that
    main. main only grows, so it is enough that the head contains `before`,
    main just before this push (GitHub empties a merged PR's
    `pull_requests[].base` on its runs, so the run itself cannot say; #522).
    All must hold: main's tree is the head's tree, the head contains
    `before`, and the class passed in that run. None when any fails."""
    if not before or not before.strip("0"):
        return None
    commit = _json(api(f"repos/{repo}/git/commits/{sha}"))
    pulls = _json(api(f"repos/{repo}/commits/{sha}/pulls"))
    if not commit or not isinstance(pulls, list):
        return None
    merged = [p for p in pulls if p.get("merged_at")]
    if not merged:
        return None
    number, head = merged[0]["number"], merged[0]["head"]["sha"]
    head_commit = _json(api(f"repos/{repo}/git/commits/{head}"))
    if not head_commit or head_commit.get("tree", {}).get("sha") != commit.get("tree", {}).get("sha"):
        return None
    runs = _json(api(f"repos/{repo}/actions/workflows/verification.yml/runs"
                     f"?head_sha={head}&event=pull_request&status=success&per_page=1"))
    run = ((runs or {}).get("workflow_runs") or [None])[0]
    if not run:
        return None
    compare = _json(api(f"repos/{repo}/compare/{before}...{head}"))
    if not compare or compare.get("status") not in ("ahead", "identical"):
        return None
    classes = run_classes(_json(api(f"repos/{repo}/actions/runs/{run['id']}/jobs?per_page=100")) or {})
    if not classes:
        return None
    return classes, f"#{number}'s run (https://github.com/{repo}/actions/runs/{run['id']})"


def fetch_bases(repo: str, ref: str, paths: list[str], api=gh_api) -> None:
    """Fill BASE_WORKFLOW and BASE_PACKAGES from `ref`, each only when the
    change touches it. A failed fetch leaves it None (classes stay on)."""
    global BASE_WORKFLOW, BASE_PACKAGES
    if WORKFLOW in paths and BASE_WORKFLOW is None:
        BASE_WORKFLOW = api(f"repos/{repo}/contents/{WORKFLOW}?ref={ref}", raw=True)
    if any(p in PACKAGE_FILES for p in paths) and BASE_PACKAGES is None:
        got = {n: api(f"repos/{repo}/contents/{n}?ref={ref}", raw=True) for n in PACKAGE_FILES}
        if all(v is not None for v in got.values()):
            BASE_PACKAGES = got  # type: ignore[assignment]


def workflow_parts(text: str) -> dict[str, str] | None:
    """verification.yml split into its top (triggers, permissions,
    concurrency: everything before `jobs:`) and one entry per job, by text.
    None when it has no `jobs:` line. Stdlib, so no YAML parser."""
    lines = text.splitlines(keepends=True)
    try:
        start = next(i for i, l in enumerate(lines) if l.rstrip() == "jobs:")
    except StopIteration:
        return None
    parts = {"(top of the file)": "".join(lines[:start + 1])}
    name = None
    for line in lines[start + 1:]:
        m = re.match(r"^  ([A-Za-z0-9_-]+):\s*$", line)
        if m:
            name = m.group(1)
            parts[name] = ""
        if name is not None:
            parts[name] += line
        else:
            parts["(top of the file)"] += line
    return parts


def workflow_edit(base: str | None, head: str | None) -> tuple[tuple[str, ...], str]:
    """What an edit to verification.yml needs: the tooling tests alone when
    only the `changes` job differs (it runs on every event, so the edit is
    exercised by this very run), every class otherwise."""
    if base is None or head is None:
        return ALL, "every job is set up or defined by it (main's copy could not be compared)"
    old, new = workflow_parts(base), workflow_parts(head)
    if old is None or new is None:
        return ALL, "every job is set up or defined by it"
    differ = sorted(k for k in set(old) | set(new) if old.get(k) != new.get(k))
    if differ == ["changes"]:
        return ("tools",), "only its `changes` job differs, which runs on every event"
    if not differ:
        return ("tools",), "no job differs"
    return ALL, f"every job is set up or defined by it ({', '.join(differ)} differ)"


def build_reach(root: Path = Path(__file__).resolve().parents[1]) -> set[str] | None:
    """Every `tools/` Python file a board job can run: the scripts
    platformio.ini and the board jobs name, and all they reach through an
    import or a `<name>.py` string. None when a root file cannot be read,
    which the caller treats as "all of them"."""
    try:
        ini = (root / "platformio.ini").read_text(encoding="utf-8")
        wf = (root / ".github/workflows/verification.yml").read_text(encoding="utf-8")
    except OSError:
        return None
    start, end = wf.find("\n  artoo:"), wf.find("\n  checks:")
    if start < 0 or end < 0:
        return None
    pattern = r"\b(tools/[\w/]+\.py)"
    roots = set(re.findall(pattern, ini)) | set(re.findall(pattern, wf[start:end]))
    if not roots:
        return None
    modules = {p.stem: p.relative_to(root).as_posix() for p in (root / "tools").rglob("*.py")}
    seen: set[str] = set()
    todo = sorted(roots)
    while todo:
        rel = todo.pop()
        if rel in seen or not (root / rel).is_file():
            continue
        seen.add(rel)
        try:
            tree = ast.parse((root / rel).read_text(encoding="utf-8"))
        except (OSError, SyntaxError, ValueError):
            return None
        names: set[str] = set()
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                names |= {a.name.split(".")[0] for a in node.names}
            elif isinstance(node, ast.ImportFrom) and node.module:
                names.add(node.module.split(".")[0])
            elif isinstance(node, ast.Constant) and isinstance(node.value, str):
                names |= set(re.findall(r"(\w+)\.py\b", node.value))
        todo.extend(modules[n] for n in names if n in modules)
    return seen


def _reach() -> set[str] | None:
    global _REACH
    if _REACH is False:
        _REACH = build_reach()
    return _REACH  # type: ignore[return-value]


def _under(path: str, *prefixes: str) -> bool:
    return any(path.startswith(prefix) for prefix in prefixes)


def classify(path: str) -> tuple[tuple[str, ...], str]:
    """The classes `path` turns on, and why. The first rule that matches wins,
    so a narrower rule sits above the broader one it carves out of."""
    p = PurePosixPath(path)
    suffix = p.suffix.lower()

    # What every job's set-up or definition reads, and these rules: a change
    # to which jobs run is checked by all of them.
    if path == WORKFLOW:
        try:
            head = (Path(__file__).resolve().parents[1] / WORKFLOW).read_text(encoding="utf-8")
        except OSError:
            head = None
        return workflow_edit(BASE_WORKFLOW, head)
    if _under(path, ".github/actions/") or path == "tools/ci_changes.py":
        return ALL, "every job is set up or defined by it"
    # Set-up inputs, each turning on the jobs that consume it. The `checks`
    # job installs them on every run too, for the always-on rows, so a broken
    # install fails a run whatever its classes.
    if path == "Makefile":
        # No board job runs make; the tooling tests and the always-on rows do.
        return ("tools",), "make targets the tooling tests and drift checks run"
    if path in PACKAGE_FILES:
        return packages_edit(BASE_PACKAGES, Path(__file__).resolve().parents[1])
    if path == "tools/requirements.txt":
        return ("boards", "tools"), "Python packages the build scripts and tools import"
    # Other workflows define no Verification job. test_release_workflows.py
    # reads some of them, so the tooling tests run; actionlint lints every
    # workflow on every event already. This holds only while every job is
    # inline in verification.yml: a workflow it calls with `uses:` belongs in
    # the every-class set above.
    if _under(path, ".github/workflows/"):
        return ("tools",), "another workflow, read by the tooling tests"
    # Named, not a `.github/` catch-all, so a new file there still fails
    # closed. actionlint.yaml: actionlint runs on every event anyway;
    # zizmor.yml: zizmor, like actionlint, runs on every event.
    if path in {".github/dependabot.yml", ".github/labels.yml",
                ".github/actionlint.yaml", ".github/zizmor.yml"} or _under(path, ".github/ISSUE_TEMPLATE/"):
        return NONE, "repository configuration no job reads"

    # Above the inert .claude/ below: `make test-tools` runs tests/hooks/,
    # which runs these hooks, and settings.json wires them. make_brief.py
    # renders the two brief templates, and its tests read the result.
    if _under(path, ".claude/hooks/") or path in {
            ".claude/settings.json",
            ".claude/skills/coordinate-epic/worker-brief.md",
            ".claude/skills/coordinate-epic/reviewer-brief.md"}:
        return ("tools",), "a hook, its wiring or a brief template the tooling tests run"
    # Inert: nothing a job builds or runs reads them.
    if _under(path, ".claude/", ".agents/") or path in {"LICENSE", "skills-lock.json"}:
        return NONE, "agent instructions, their lock file, or licence"
    if suffix == ".md" and not _under(path, "docs/spec-sheets/"):
        return NONE, "Markdown"
    if suffix in IMAGE_SUFFIXES and not _under(path, "data/"):
        return NONE, "a picture outside data/"
    if _under(path, "docs/spec-sheets/"):
        return NONE, "a spec sheet: its drift checks run on every event"
    if path in VERSION_STAMPS:
        return NONE, "a version stamp every build rewrites"

    if path == "platformio.ini":
        return FIRMWARE, "the build description"
    if path == "include/component_registry.inc":
        return FIRMWARE + ("web",), "firmware the web suite also reads"
    if _under(path, "src/", "include/"):
        return FIRMWARE, "firmware source"
    if _under(path, "astropixels/"):
        return ("boards", "native", "tools"), "the dome firmware and its embedded web"
    if _under(path, "lib/"):
        return ("boards", "native", "analysis"), "a vendored library"

    if path == "data/console_help.txt" or _under(path, "data/asset-sets/"):
        return ("boards", "native", "web", "tools"), "web image a native test opens"
    if _under(path, "data/"):
        return ("boards", "web", "tools"), "the web image"
    if _under(path, "boards/", "partitions/"):
        return ("boards",), "board or partition definition"

    if _under(path, "tools/") and suffix == ".json" and p.parent == PurePosixPath("tools"):
        return ("boards", "tools"), "data the board build may read"
    if _under(path, "tools/") and suffix == ".py":
        reach = _reach()
        if reach is None:
            return ("boards", "tools"), "Python the board build may run (its scripts could not be read)"
        if path in reach:
            return ("boards", "tools"), "Python the board build runs"
        return ("tools",), "Python no board build reaches"
    if _under(path, "tools/", "test/test_tools/"):
        return ("tools",), "tooling"

    if _under(path, "test/test_native/", "test/stubs/", "test/fixtures/"):
        return ("native",), "native suite"
    if _under(path, "test/test_web/"):
        return ("web",), "web suite"
    if _under(path, "tests/fixtures/"):
        return ("web", "tools"), "a fixture the web suite and a tool read"
    if _under(path, "test/playwright/", "bench/", "tests/hooks/"):
        return ("tools",), "read by the tooling tests"
    if _under(path, "docs/") and suffix in {".yaml", ".yml"}:
        return ("tools",), "a docs registry the tooling tests read"

    return ALL, "no rule names it"


def decide(paths: list[str]) -> tuple[dict[str, bool], dict[str, list[tuple[str, str]]]]:
    """Each class's verdict, and the (path, reason) pairs that turned it on."""
    why: dict[str, list[tuple[str, str]]] = {name: [] for name in CLASSES}
    for path in paths:
        classes, reason = classify(path)
        for name in classes:
            why[name].append((path, reason))
    return {name: bool(why[name]) for name in CLASSES}, why


def headline(verdict: dict[str, bool], why: dict[str, list[tuple[str, str]]],
             off: dict[str, str]) -> str:
    """One sentence on why the run is the size it is, for the top of the comment."""
    on = [n for n in CLASSES if verdict[n]]
    if not on:
        return "**Light run:** no class needed, only the always-on checks. " + (
            "; ".join(sorted(set(off.values()))) if off else "") + "\n"
    every = [(p, r) for p, r in why["boards"] if r.startswith("every job is set up or defined by it")]
    if len(on) == len(CLASSES) and every:
        names = ", ".join(f"`{p}`" for p, _ in every[:4])
        return (f"**Full run:** {names} define{'s' if len(every) == 1 else ''} how "
                "Verification itself runs, so every job is checked.\n")
    held = "".join(f" `{n}` held: {r}." for n, r in off.items())
    return f"**Runs:** {', '.join(f'`{n}`' for n in on)}.{held}\n"


def explain(verdict: dict[str, bool], why: dict[str, list[tuple[str, str]]],
            shown: int = 3, off: dict[str, str] | None = None) -> str:
    """Markdown for the run summary: a headline, which classes ran, and the
    first few files that turned each one on."""
    off = off or {}
    lines = [headline(verdict, why, off)]
    for name in CLASSES:
        if not verdict[name]:
            lines.append(f"- `{name}`: " + (f"held, {off[name]}" if name in off else "skipped"))
            continue
        first = ", ".join(f"`{path}` ({reason})" for path, reason in why[name][:shown])
        more = len(why[name]) - shown
        lines.append(f"- `{name}`: ran for {first}" + (f" and {more} more" if more > 0 else ""))
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--all", metavar="REASON",
                        help="turn every class on without reading stdin, for REASON")
    parser.add_argument("--explain", metavar="FILE",
                        help="also write the Markdown reasons to FILE")
    parser.add_argument("--base-workflow", metavar="FILE",
                        help=f"{WORKFLOW} at the range's base, to compare job by job")
    parser.add_argument("--base-packages", metavar="DIR",
                        help="a directory holding package.json and package-lock.json at the range's base")
    parser.add_argument("--repo", help="owner/name, for the GitHub lookups below")
    parser.add_argument("--base-ref", metavar="REF",
                        help="fetch the base copies of verification.yml and the package files from REF")
    parser.add_argument("--push-sha", metavar="SHA",
                        help="a push to main: hold the classes its PR's run passed on this exact tree")
    parser.add_argument("--push-before", metavar="SHA", help="the push's `before`")
    parser.add_argument("--replay-push", metavar="SHA",
                        help="classify a past push to main locally, as the changes job did: files "
                             "since the release tag, base copies and the merge check from GitHub")
    parser.add_argument("--draft", action="store_true",
                        help="a draft pull request: hold the board builds until it is ready")
    parser.add_argument("--covered", default="", metavar="CLASSES",
                        help="comma-separated classes already passed on this exact tree")
    parser.add_argument("--covered-by", default="an earlier run", metavar="TEXT",
                        help="what passed them, for the reasons")
    args = parser.parse_args(argv)
    global BASE_WORKFLOW, BASE_PACKAGES
    if args.base_packages:
        try:
            BASE_PACKAGES = {name: (Path(args.base_packages) / name).read_text(encoding="utf-8")
                             for name in PACKAGE_FILES}
        except OSError:
            BASE_PACKAGES = None
    if args.base_workflow:
        try:
            BASE_WORKFLOW = Path(args.base_workflow).read_text(encoding="utf-8")
        except OSError:
            BASE_WORKFLOW = None
    covered = {c.strip() for c in args.covered.split(",") if c.strip()}
    unknown = covered - set(CLASSES)
    if unknown:
        parser.error(f"--covered names unknown classes: {', '.join(sorted(unknown))}")

    if args.replay_push:
        return replay_push(args.replay_push, args.repo, args.explain)

    if args.all is not None:
        verdict = {name: True for name in CLASSES}
        reasons = "".join(f"- `{name}`: ran ({args.all})\n" for name in CLASSES)
    else:
        paths = list(dict.fromkeys(line.strip() for line in sys.stdin if line.strip()))
        if paths and args.repo and args.base_ref:
            fetch_bases(args.repo, args.base_ref, paths)
        if paths and args.repo and args.push_sha:
            got = merge_coverage(args.repo, args.push_sha, args.push_before or "")
            if got:
                covered |= got[0]
                args.covered_by = got[1]
        if paths:
            verdict, why = decide(paths)
            off: dict[str, str] = {}
            for name in sorted(covered):
                if verdict[name]:
                    verdict[name] = False
                    off[name] = f"already passed on this exact tree by {args.covered_by}"
            if args.draft and verdict["boards"]:
                verdict["boards"] = False
                off["boards"] = "a draft pull request; the boards build when it is marked ready"
            reasons = explain(verdict, why, off=off)
        else:
            verdict = {name: True for name in CLASSES}
            reasons = "".join(f"- `{name}`: ran (no changed files listed)\n" for name in CLASSES)

    for name in CLASSES:
        print(f"{name}={'true' if verdict[name] else 'false'}")
    if args.explain:
        with open(args.explain, "w", encoding="utf-8") as out:
            out.write(reasons)
    return 0


def replay_push(sha: str, repo: str | None, explain_to: str | None) -> int:
    """Classify a past push to main the way the `changes` job did."""
    repo = repo or (subprocess.run(["gh", "repo", "view", "--json", "nameWithOwner", "-q",
                                    ".nameWithOwner"], capture_output=True, text=True).stdout.strip())
    commit = _json(gh_api(f"repos/{repo}/commits/{sha}"))
    if not commit:
        sys.exit(f"cannot read {sha} in {repo}")
    sha = commit["sha"]
    before = (commit.get("parents") or [{}])[0].get("sha", "")
    # CI described the pushed commit itself, before auto-release tagged it.
    # Replayed later, that commit may carry its own release tag, which would
    # make the range empty; its parent reaches the tag CI saw.
    tag = subprocess.run(["git", "describe", "--tags", "--abbrev=0", "--match", "v*", f"{sha}^"],
                         capture_output=True, text=True).stdout.strip()
    if not tag:
        sys.exit("no release tag before that commit in the local clone (git fetch --tags)")
    compare = _json(gh_api(f"repos/{repo}/compare/{tag}...{sha}"))
    if not compare:
        sys.exit(f"cannot compare {tag}...{sha}")
    files = [x for f in compare.get("files", []) for x in (f["filename"], f.get("previous_filename")) if x]
    print(f"push {sha[:8]}, before {before[:8]}, {len(compare.get('files', []))} files since {tag}",
          file=sys.stderr)
    capped = len(compare.get("files", [])) >= 300
    with tempfile.TemporaryDirectory() as tmp:
        out = explain_to or str(Path(tmp) / "reasons.md")
        argv = ["--repo", repo, "--base-ref", tag, "--push-sha", sha, "--push-before", before,
                "--explain", out]
        if capped:
            # As the changes job does: GitHub caps a compare at 300 files, so
            # the list may be cut short and every class runs.
            argv = ["--all", f"{tag}...{sha[:8]} lists 300 files or more", "--explain", out]
        old_stdin = sys.stdin
        try:
            sys.stdin = io.StringIO("\n".join(files) + "\n")
            rc = main(argv)
        finally:
            sys.stdin = old_stdin
        if not explain_to:
            print(Path(out).read_text(encoding="utf-8"), file=sys.stderr)
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
