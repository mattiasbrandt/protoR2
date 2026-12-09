#!/usr/bin/env python3
"""Mechanical PASS/FAIL gate for a working branch against a base ref.

Runs the checks required by AGENTS.md's verification section and prints a
stable, copy-pasteable block. Workers paste the block verbatim into their
status comment; the coordinator checks the block's provenance against the
branch per slice and runs the gate itself once per wave, on the merged tree
(docs/agents/slice-gate.md).

Diff checks compare merge-base(<base>, HEAD) against HEAD — committed work
only, so commit the slice before running the gate. Working-tree changes are
excluded deliberately: the device build itself stamps data/*version.json, so a
working-tree diff would always self-flag. Pre-existing instances in untouched
files are never reported. Checks:

1. native test total at HEAD vs base, plus suite pass/fail; a shrinking total
   fails the gate unless the run carries a coordinator-sanctioned
   --expect-test-shrink (the ACK is visible, with the count), and a flat
   total fails when the diff touches src/ or include/ — production
   changes must grow the suite that covers them unless the run carries a
   coordinator-sanctioned --expect-no-new-tests (the ACK is visible)
2. web suite (node:test) total at HEAD vs base, gated on process exit code and
   `# cancelled` — never on `# fail`, which is unreliable in both directions
   (a hung test vanishes from it; a broken invocation inflates it); a flat
   total fails when the diff touches data/ (beyond the version stamps), with
   the same --expect-no-new-tests waiver, and a shrinking total fails with
   the same --expect-test-shrink waiver
3. mutation gate: a diff that touches web production JS (data/*.js) must
   carry mutation patches (--mutations, files or directories of *.patch);
   the gate runs tools/mutation_verify.py itself and fails unless every
   mutation is KILLED and every changed JS file is hit by at least one
   patch, so a passing block *implies* killed mutations — waivable only via
   a visible, coordinator-sanctioned --expect-no-mutations ACK. The
   mutation table, `ran` column included, is printed in the block
4. no test file deleted between base and HEAD (native or web), unless the
   run carries --expect-test-shrink; every deleted file is then named in
   the ACK
5. `pio run -e artoo_esp32` exit code (never bare `pio run`)
6. `tools/check_action_registry_drift.py` exit code
7. `data/*version.json` must not appear in the diff
8. no new `extern` declarations added inside `.cpp` files (`extern "C"` allowed)
9. no new `#ifdef ARDUINO` / `#ifndef ARDUINO` blocks added under `include/`
10. none of the three evidence producers - tools/slice_verify.py,
    tools/mutation_verify.py, tools/web_load_trace.cjs - may be in the diff
    unless the run acknowledges it with --expect-gate-edit (the ACK is
    visible in the block)
11. no fenced pathspec (--fenced, comma-separated, repeatable) in the diff
12. the tooling test suite (test/test_tools/, includes the gate's own unit
    tests) passes — the evidence producer is not exempt from prove-it-works.
    When it fails, the failing test ids are re-run on the merge base in a
    throwaway worktree; if every one fails there too, the row reads
    `RED BASE: <ids> fail on <merge-base>`. It still fails: the label names
    the cause, it does not waive it
13. no added line, in any file, names the glossary by the name it had before
    50c74203 (OLD_GLOSSARY_RE); it is GLOSSARY.md
14. build budget (artoo_esp32, tools/build_budgets.json): flash and static RAM
    under their budgets, and the BOOT HEAP FIGURE - static .data + .bss plus
    the stack and TCB of every task each boot creates (the recipe arms whose
    "created" is "always", tools/task_stack_recipes.json) - no more than
    boot_heap_threshold_bytes past boot_heap_baseline_bytes (the stamped
    figure, not the merge base's; the row says so), unless the run
    carries a coordinator-sanctioned --expect-heap-growth <bytes> naming at
    least the growth (the ACK is visible, with both numbers). The figure is
    not runtime heap: WiFi and lwIP buffers, the HTTP server, conditionally
    created tasks and transient allocations are outside it, and `make
    bench-auto`'s memory log stays the runtime truth (#468)
15. every data/*.js module loads without throwing in the web suites' own
    harness (test/test_web/helpers/page_module_env.js and the stand-ins it
    uses, PAApi from helpers/shipped_words.cjs among them): each page's
    data-scripts chain, the page staged with its default-set partials, run
    once - and a module on no page fails too. It runs while the per-slice
    suites are off (#464) and on a web-only diff: a module that throws at
    load crashes every suite that boots it, which is how #545 broke three
    suites on a missing stand-in with nothing in the gate to say so

A web-only diff - every path in merge-base..HEAD matches WEB_ONLY_RES - cannot
fail the native suite, the build budget or the task stack chains, so those
rows print SKIP (web-only diff). The firmware compile stays: it is also the
staging check, because tools/gzip_fsdata.py runs on every `pio run`, minifies
every data/ JS and CSS file through esbuild and resolves the HTML includes -
the only syntax check a data/ file that no web test opens gets.
Web-only is derived from the diff and printed in the block; there is no flag
for it.

The summary under the rows lists every FAIL note, every ACK (a waiver a
passing row consumed) and every NOTE: what a row said, passing or failing,
that is no waiver. A NOTE never fails the gate. The task stack chains row
carries tools/check_task_stack_chains.py's `note:` lines this way, but the
one that prompted it - the "re-derive the figure" drift note (#592) - stays
dormant: the walk writes it only for an allocation-rule chip (esp32p4), and
the gate walks artoo_esp32, which is byte-exact. The plumbing is ready for
the day the gate walks a P4 env; that walk was cut on purpose, since it puts
a P4 build in every gate.

The block opens with provenance lines — blob hashes of the three verifier
scripts, HEAD sha, a
DIRTY marker when the working tree differs beyond `data/*version.json`,
base/merge-base, diff size, and toolchain versions — so a pasted block can be
checked against the commit and gate version it claims to describe. Every
subprocess runs under a timeout so a hung build or test fails the gate loudly
instead of hanging it. Per-stage wall times go to stderr and --json, never to
the block: the block is compared verbatim, and a timing never repeats.

The phases that invoke pio hold the machine-wide build lock (tools/pio_lock.py,
AGENTS.md "The build lock"), so a gate run and another agent's build serialise
instead of colliding. It is taken per pio phase rather than for the whole run.
The web suite and the mutation stage hold a different lock,
/tmp/protor2-webtest.lock, so two gates' web stages serialise without
queueing anyone's build behind them; the two are never held as one lock, and
never nested. Run the gate plainly: an outer `flock` on the same file is now
the nested case, and is refused rather than waited on.

Exit code 0 only when every check passes. Dependency-free: stdlib + git + pio,
plus tools/pio_lock.py beside this script.
"""

from __future__ import annotations

import argparse
import atexit
import contextlib
import json
import os
import re
import resource
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path
import glob

import suite_pause

# Sibling module in tools/, which is on sys.path for both entry points: this
# script run directly, and the tooling tests that import it.
import pio_lock

ROOT = Path(__file__).resolve().parents[1]
# Machine-wide, not per worktree: the base run happens in a fresh temporary
# worktree, so its native build is always cold, and a cache under one
# worktree's .pio never helped the next worktree's gate run against the same
# base. Keyed by base sha, the three verifier hashes and the Node version.
CACHE_PATH = Path("/tmp/protor2-slice-verify-cache.json")
# The web suite and the mutation stage serialise on this lock; the pio lock is
# for pio only (tools/pio_lock.py). Two concurrent web stages starved each
# other into ENOMEM on 2026-09-18 (coordinate-epic SKILL.md "The build lock").
WEBTEST_LOCK_PATH = Path("/tmp/protor2-webtest.lock")
# The load map (tools/web_load_trace.cjs) and the per-file durations the
# mutation runner orders by. Shared by the gate and standalone mutation_verify.
LOAD_MAP_CACHE_PATH = Path("/tmp/protor2-web-load-map.json")
LOAD_TRACE_ENV = "PROTOR2_LOAD_TRACE"
VERSION_JSON_RE = re.compile(r"^data/.*version\.json$")
# Generated, firmware-consumed artefacts under data/. They ship in the LittleFS
# image but the browser never executes or parses them, so the web suite - whose
# model is vm.runInNewContext(readFileSync("data/<module>.js")) - has no way to
# cover a change to one. Requiring web-test growth for them produces a FAIL no
# honest test can clear (a mutation of generated text has no JS behaviour to
# turn red, test/test_web/README.md). Their real guards live elsewhere:
# console_help.txt is checked by check_console_help_file() in
# tools/check_action_registry_drift.py. Same exclusion principle as
# VERSION_JSON_RE above, different reason: build artefact vs uncoverable-by-
# construction. .html and .css are deliberately NOT here - the web suite does
# read .html (see test/test_web/test_recovery_visibility.js), so
# those stay answerable.
GENERATED_DATA_RE = re.compile(r"^data/console_help\.txt$")
WEB_PRODUCTION_RE = re.compile(r"^data/")
NATIVE_PRODUCTION_RE = re.compile(r"^(?:src|include)/")
EXTERN_RE = re.compile(r'\bextern\b(?!\s*"C")')
ARDUINO_GUARD_RE = re.compile(
    r"#\s*(?:ifndef|ifdef)\s+ARDUINO\b|#\s*(?:if|elif)\b.*defined\s*\(\s*ARDUINO\s*\)"
)
# The glossary had this name until 50c74203 (mattpocock/skills v1.3.0 renamed
# the convention to GLOSSARY.md). Slice branches cut before the rename still
# carry the old name, so a worker writing it from habit or a stale brief is the
# way it comes back. Unlike the two checks above it is prose, so comments
# count. The brackets keep this line from matching itself, or the CI grep.
OLD_GLOSSARY_RE = re.compile(r"CONTEXT[.]md|CONTEXT[-]MAP")
TEST_TOTAL_RE = re.compile(r"(\d+) test cases:")
TEST_SUCCEEDED_RE = re.compile(r"(\d+) succeeded")
TEST_FAILED_RE = re.compile(r"(\d+) failed")

WEB_TEST_DIR = Path("test") / "test_web"
WEB_TEST_GLOB = "test_*.js"
# Keep flags in sync with `make test-web`. The gate invokes node directly so
# base-commit worktrees that predate the make target verify identically.
# --test-reporter=tap is REQUIRED, not cosmetic: node's default reporter is
# `spec` on a TTY and became the default everywhere in v26, which prints
# "\u2139 tests 299" where TAP_COUNT_RE below needs "# tests 299". Without the
# flag the summary is unparseable and this gate reports the whole web suite
# and the mutation stage as failures on a tree whose tests all pass.
WEB_TEST_FLAGS = ["--test", "--test-reporter=tap", "--test-timeout=10000"]
TAP_COUNT_RE = re.compile(r"^# (tests|pass|fail|cancelled) (\d+)$", re.MULTILINE)

LABEL_WIDTH = 29
DETAIL_WIDTH = 26

GIT_TIMEOUT = 120
BUILD_TIMEOUT = 1800
NATIVE_TEST_TIMEOUT = 1800
WEB_TEST_TIMEOUT = 300
# The mutation runner starts one node per test file, so its deadline is per
# file. The slowest file at HEAD is 16.1 s (test_status_plate.js, #405).
MUTATION_FILE_TIMEOUT = 60
# Memory ceiling for a test subprocess, the same shape as the timeout above and
# there for the case the timeout structurally cannot catch.
#
# Measured 2026-09-11 (#344, #355): an unbounded loop in a worker's in-progress
# data/shell.js grew one node process from 26.0 to 29.8 GB in about twelve
# seconds and systemd-oomd killed the operator's whole terminal scope, 337
# processes, three times over. --test-timeout=10000 never fired and could not
# have: the loop re-entered through Promise.resolve().then(), and a microtask
# chain starves timers by construction, so the deadline never gets a turn.
# mutation_verify multiplies the exposure by running the whole suite once per
# patch, and a worker mid-slice is exactly when such a loop is most likely.
#
# 2 GiB is ~24x the measured peak of a healthy run (85 MB, whole web suite,
# 2026-09-12) and catches the runaway above in 0.1s instead of twelve seconds.
# RLIMIT_AS rather than a heap flag: the allocation that ran away was external
# to the JS heap, so --max-old-space-size (default ~4.1 GB) would not have seen
# it. Applied per subprocess, so node's own per-file test children inherit it
# and each file is capped individually.
TEST_MEMORY_LIMIT_BYTES = 2 * 1024 * 1024 * 1024
DEFAULT_TIMEOUT = 600
GATE_SCRIPT = "tools/slice_verify.py"
MUTATION_SCRIPT = "tools/mutation_verify.py"
TRACE_SCRIPT = "tools/web_load_trace.cjs"
VERIFIER_SCRIPTS = (GATE_SCRIPT, MUTATION_SCRIPT, TRACE_SCRIPT)
WEB_JS_RE = re.compile(r"^data/.*\.js$")
# A diff is web-only when EVERY path in it matches one of these. An allow-list,
# not "the diff has no src/": a native test reads data/console_help.txt, so a
# data/ path outside this list can fail the native suite.
WEB_ONLY_RES = (
    re.compile(r"^data/[^/]+\.(js|css|html)$"),
    re.compile(r"^test/test_web/"),
    re.compile(r"^docs/"),
)
WEB_ONLY_SKIP = "SKIP (web-only diff)"

DRAM_PREFIXES = (".dram0.", ".dram1.")

# Each task's stack per chip, and whether every boot on that chip creates it
# (the arm's "created"), live in the stack recipes; the TCB size per chip is in
# their metadata, measured from the ELF (#468).
TASK_RECIPES = ROOT / "tools" / "task_stack_recipes.json"


@dataclass
class CheckResult:
    label: str
    detail: str
    passed: bool
    notes: list[str]
    # Printed in the block under the status rows, PASS or FAIL: the mutation
    # table is evidence on a passing run too.
    table: list[str] = field(default_factory=list)
    skipped: bool = False
    # What a check said, passing or failing, that is worth reading but is no
    # waiver: the stack walk's `note:` lines. Listed in the summary as NOTE,
    # never ACK, and never a reason to fail. The drift note among them is
    # dormant in the gate until it walks a P4 env (module docstring).
    advisories: list[str] = field(default_factory=list)


def info(message: str) -> None:
    print(f"[slice_verify] {message}", file=sys.stderr, flush=True)


def _text(data: str | bytes | None) -> str:
    if data is None:
        return ""
    if isinstance(data, bytes):
        return data.decode(errors="replace")
    return data


def _memory_capper(limit: int | None):
    """preexec_fn capping the child's address space, or None for no cap.

    Returns None rather than a no-op callable when uncapped: passing any
    preexec_fn disables subprocess's fast-path fork, so an unlimited run should
    not pay for a limit it is not setting.
    """
    if limit is None:
        return None

    def cap():
        resource.setrlimit(resource.RLIMIT_AS, (limit, limit))

    return cap


def run(
    cmd: list[str],
    cwd: Path = ROOT,
    timeout: int = DEFAULT_TIMEOUT,
    env: dict | None = None,
    lock: bool = False,
    memory_limit: int | None = None,
) -> subprocess.CompletedProcess:
    """Run a command under a timeout; `lock` holds the build lock across it.

    The wait for the lock sits outside the subprocess timeout on purpose:
    queueing behind another agent's build must not eat into the time this
    build is allowed to take before it counts as hung.

    `env` carries the per-chip PLATFORMIO_CORE_DIR so a pio phase does not
    inherit whichever toolchain pool the caller's shell happened to point at.
    """
    with pio_lock.build_lock(cmd, env=env) if lock else contextlib.nullcontext():
        try:
            return subprocess.run(
                cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout,
                env=env, preexec_fn=_memory_capper(memory_limit),
            )
        except subprocess.TimeoutExpired as exc:
            stderr = _text(exc.stderr) + f"\n[slice_verify] timed out after {timeout}s"
            return subprocess.CompletedProcess(cmd, 124, _text(exc.stdout), stderr)


def load_budgets() -> dict | None:
    """Load build budgets from tools/build_budgets.json."""
    budget_file = ROOT / "tools" / "build_budgets.json"
    if not budget_file.exists():
        return None
    try:
        with open(budget_file) as f:
            return json.load(f)
    except Exception:
        return None


def platform_for_env(env_name: str, registry: dict) -> tuple[str, dict]:
    """Resolve an env to its platform spec. Explicit membership wins;
    everything else falls to the platform marked default."""
    default = None
    for key, spec in registry["platforms"].items():
        if env_name in spec.get("envs", []):
            return key, spec
        if spec.get("default"):
            if default is not None:
                raise ValueError("more than one default platform in registry")
            default = (key, spec)
    if default is None:
        raise ValueError(f"no platform for {env_name} and no default")
    return default


def size_tool_path(spec: dict) -> str | None:
    """Locate the platform's `size` binary inside its PlatformIO core dir."""
    core = Path(os.path.expanduser(spec["core_dir"]))
    hits = sorted(glob.glob(str(core / "packages" / "toolchain-*" / "bin" / spec["size_tool"])))
    return hits[0] if hits else None


def measure_static_ram(elf_path: str | Path, spec: dict) -> int:
    """Static DRAM = sum of .dram0/.dram1 .data and .bss from `size -A`.

    Raises rather than returning None: a budget that cannot be measured must
    fail loudly, never pass quietly.
    """
    tool = size_tool_path(spec)
    if tool is None:
        raise RuntimeError(f"size tool {spec['size_tool']} not found under {spec['core_dir']}")
    proc = subprocess.run([tool, "-A", str(elf_path)], capture_output=True, text=True, timeout=60)
    if proc.returncode != 0:
        raise RuntimeError(f"{spec['size_tool']} exit {proc.returncode}: {proc.stderr.strip()}")
    total, seen = 0, []
    for line in proc.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[0].startswith(DRAM_PREFIXES):
            name, size = parts[0], parts[1]
            if size.isdigit() and (name.endswith(".data") or name.endswith(".bss")):
                total += int(size)
                seen.append((name, int(size)))
    if not seen:
        raise RuntimeError(f"no .dram0/.dram1 data/bss sections in {elf_path}")
    return total


def get_platformio_core_dir(env_name: str) -> str:
    """Determine the correct PLATFORMIO_CORE_DIR for an environment.

    Reads from build_budgets.json platforms registry (single source of truth).
    """
    budgets = load_budgets()
    if not budgets or "platforms" not in budgets:
        raise ValueError("build_budgets.json missing or has no platforms registry")
    _, spec = platform_for_env(env_name, budgets)
    return os.path.expanduser(spec["core_dir"])


def get_build_sizes(env_name: str) -> tuple[int | None, int | None]:
    """Extract flash and RAM sizes from a built environment's artifacts.

    Returns: (flash_bytes, ram_bytes). Both may be None if measurement fails.
    Flash is the binary image size (.bin file).
    RAM is static DRAM allocation (.data + .bss sections).

    May raise on measurement errors (e.g., size tool not found).
    """
    build_dir = ROOT / ".pio" / "build" / env_name
    bin_file = build_dir / "firmware.bin"
    elf_file = build_dir / "firmware.elf"

    flash_bytes = None
    ram_bytes = None

    # Flash: size of .bin file
    if bin_file.exists():
        flash_bytes = bin_file.stat().st_size

    # RAM: measure static allocation via platform-specific size tool
    if elf_file.exists():
        try:
            budgets = load_budgets()
            if budgets and "platforms" in budgets:
                _, spec = platform_for_env(env_name, budgets)
                info(f"measuring RAM for {env_name}...")
                ram_bytes = measure_static_ram(elf_file, spec)
        except Exception as e:
            # Measurement error will be surfaced when check_build_budget runs
            info(f"RAM measurement for {env_name} failed: {e}")

    return (flash_bytes, ram_bytes)


def git(args: list[str], cwd: Path = ROOT) -> str:
    proc = run(["git", *args], cwd=cwd, timeout=GIT_TIMEOUT)
    if proc.returncode != 0:
        raise RuntimeError(f"git {' '.join(args)} failed: {proc.stderr.strip()}")
    return proc.stdout


def parse_native_summary(output: str) -> tuple[int, int] | None:
    total_match = TEST_TOTAL_RE.search(output)
    if not total_match:
        return None
    total = int(total_match.group(1))
    succeeded_match = TEST_SUCCEEDED_RE.search(output)
    if succeeded_match:
        return total, int(succeeded_match.group(1))
    failed_match = TEST_FAILED_RE.search(output)
    if failed_match:
        return total, total - int(failed_match.group(1))
    return None


def run_native_tests(cwd: Path) -> tuple[int, tuple[int, int] | None, str]:
    proc = run(
        ["pio", "test", "-e", "native"],
        cwd=cwd,
        timeout=NATIVE_TEST_TIMEOUT,
        lock=True,
    )
    output = proc.stdout + proc.stderr
    return proc.returncode, parse_native_summary(output), output


def read_json(path: Path) -> dict:
    """A JSON object from `path`, or {} when it is missing or unreadable.

    Both callers treat {} as "nothing cached" and recompute, so a corrupt cache
    costs a rerun, never a wrong answer.
    """
    try:
        data = json.loads(path.read_text())
    except (OSError, ValueError):
        return {}
    return data if isinstance(data, dict) else {}


def write_json(path: Path, data: dict) -> None:
    """Replace `path` atomically: a reader in another gate never sees half a file."""
    partial = path.with_name(f"{path.name}.{os.getpid()}.tmp")
    try:
        partial.write_text(json.dumps(data, indent=1, sort_keys=True) + "\n")
        partial.replace(path)
    except OSError as err:
        # A cache we cannot write means the next run recomputes; say so rather
        # than pretend it was saved.
        info(f"could not write {path}: {err}")


def cache_key(base_sha: str, hashes: dict[str, str], node_version: str) -> str:
    """Base totals depend on the base tree and on the code that counted them."""
    return ":".join(
        (base_sha, hashes["gate"], hashes["mut"], hashes["trace"], node_version)
    )


def web_test_files(cwd: Path) -> list[str]:
    return sorted(
        str(path.relative_to(cwd)) for path in (cwd / WEB_TEST_DIR).glob(WEB_TEST_GLOB)
    )


def parse_tap_counts(output: str) -> dict[str, int] | None:
    counts = {key: int(value) for key, value in TAP_COUNT_RE.findall(output)}
    return counts if "tests" in counts else None


def web_test_lock(command: list[str]):
    """The web-test mutex: same flock(2) mechanism as the pio lock, other file."""
    return pio_lock.build_lock(command, lock_path=WEBTEST_LOCK_PATH)


def node_version() -> str:
    proc = run(["node", "--version"], timeout=60)
    return proc.stdout.strip() if proc.returncode == 0 else "unknown"


def load_map_key(cwd: Path = ROOT) -> dict[str, str] | None:
    """What a load map is valid for: the data/ and test/test_web/ trees and Node.

    None when a tree id cannot be read, which the reader treats as no map.
    """
    key = {"node": node_version()}
    for name, tree in (("data", "HEAD:data"), ("test_web", "HEAD:test/test_web")):
        proc = run(["git", "rev-parse", tree], cwd=cwd, timeout=GIT_TIMEOUT)
        if proc.returncode != 0:
            return None
        key[name] = proc.stdout.strip()
    return key


def save_load_map(key: dict[str, str], load_map: dict[str, list[str]]) -> None:
    """Store a fresh map. The durations section is kept: it is not keyed."""
    cache = read_json(LOAD_MAP_CACHE_PATH)
    cache["key"] = key
    cache["map"] = load_map
    write_json(LOAD_MAP_CACHE_PATH, cache)


def run_web_tests(
    cwd: Path, trace: bool = False
) -> tuple[int, dict[str, int] | None, str]:
    """The whole web suite, one node invocation, under the web-test lock.

    With `trace`, node preloads tools/web_load_trace.cjs and a green run is
    stored as the load map for this HEAD - the mutation runner's narrowing
    comes from this run, not from a second one.
    """
    files = web_test_files(cwd)
    if not files:
        return 0, {"tests": 0, "pass": 0, "fail": 0, "cancelled": 0}, ""
    cmd = ["node", *WEB_TEST_FLAGS, *files]
    env = None
    trace_out: Path | None = None
    if trace:
        trace_out = Path(tempfile.mkdtemp(prefix="protor2-load-trace-")) / "map.json"
        cmd = ["node", "--require", str(ROOT / TRACE_SCRIPT), *WEB_TEST_FLAGS, *files]
        env = {**os.environ, LOAD_TRACE_ENV: str(trace_out)}
    with web_test_lock(cmd):
        proc = run(cmd, cwd=cwd, timeout=WEB_TEST_TIMEOUT, env=env,
                   memory_limit=TEST_MEMORY_LIMIT_BYTES)
    output = proc.stdout + proc.stderr
    counts = parse_tap_counts(output)
    if trace_out is not None:
        green = proc.returncode == 0 and counts is not None and not counts.get("cancelled")
        load_map = read_json(trace_out) if green else {}
        key = load_map_key(cwd) if load_map else None
        if key is not None:
            save_load_map(key, load_map)
        else:
            info("web run not green or not traced; no load map stored (mutations widen)")
        # A private mkdtemp: the map and any fragments a crashed child left.
        shutil.rmtree(trace_out.parent, ignore_errors=True)
    return proc.returncode, counts, output


# Base worktrees this process created and has not removed yet. A clean return
# removes its own in base_totals()'s finally; a killed run used to leave them in
# /tmp forever, which is what the atexit and signal handlers in main() are for.
_BASE_WORKTREES: set[Path] = set()


def remove_base_worktrees(repo: Path = ROOT) -> None:
    for worktree in sorted(_BASE_WORKTREES):
        run(["git", "worktree", "remove", "--force", str(worktree)], cwd=repo)
        # A failed `worktree add` leaves only the mkdtemp directory, which
        # `worktree remove` does not know; take it too.
        shutil.rmtree(worktree, ignore_errors=True)
        _BASE_WORKTREES.discard(worktree)
    run(["git", "worktree", "prune"], cwd=repo)


@contextlib.contextmanager
def base_worktree(base_sha: str, repo: Path = ROOT):
    """A detached throwaway worktree at base_sha, removed on the way out."""
    worktree = Path(tempfile.mkdtemp(prefix="slice-verify-base-"))
    _BASE_WORKTREES.add(worktree)
    try:
        git(["worktree", "add", "--detach", str(worktree), base_sha], cwd=repo)
        yield worktree
    finally:
        remove_base_worktrees(repo)


def base_totals(
    base_sha: str, key: str, need_native: bool = True
) -> tuple[dict[str, int | None], dict[str, list[str]]]:
    """Native and web test totals at the base commit, via a throwaway worktree.

    Cached machine-wide under `key` (cache_key()) so repeated gate runs - from
    any worktree - do not rebuild the base suites. `need_native=False` is the
    web-only diff, whose native row is skipped; a cached native total is still
    returned when there is one.
    """
    cache = read_json(CACHE_PATH)
    entry = cache.get(key)
    totals: dict[str, int | None] = dict(entry) if isinstance(entry, dict) else {}
    notes: dict[str, list[str]] = {"native": [], "web": []}
    if ("native" in totals or not need_native) and "web" in totals:
        return totals, notes
    info(f"running base suites at {base_sha[:12]} (temporary worktree)...")
    with base_worktree(base_sha) as worktree:
        if need_native and "native" not in totals:
            code, summary, output = run_native_tests(worktree)
            if code != 0 or summary is None:
                totals["native"] = None
                notes["native"].append(f"base native run failed (exit {code}); tail:")
                notes["native"].extend(output.splitlines()[-10:])
            else:
                totals["native"] = summary[0]
        if "web" not in totals:
            code, counts, output = run_web_tests(worktree)
            if code != 0 or counts is None or counts.get("cancelled", 0):
                totals["web"] = None
                notes["web"].append(f"base web run failed (exit {code}); tail:")
                notes["web"].extend(output.splitlines()[-10:])
            else:
                totals["web"] = counts["tests"]
    cached = {name: value for name, value in totals.items() if value is not None}
    if cached:
        # Re-read: another worktree's gate may have written while this one ran.
        cache = read_json(CACHE_PATH)
        cache[key] = cached
        write_json(CACHE_PATH, cache)
    return totals, notes


def production_changes(diff_names: list[str]) -> dict[str, list[str]]:
    """Split diff paths into the production trees each suite is answerable for.

    Only the native suite can cover src/ and include/; only the web suite can
    cover data/. The version stamps are build artifacts, not production code,
    and GENERATED_DATA_RE names data/ files the web suite cannot cover at all.
    """
    return {
        "web": [
            name
            for name in diff_names
            if WEB_PRODUCTION_RE.match(name)
            and not VERSION_JSON_RE.match(name)
            and not GENERATED_DATA_RE.match(name)
        ],
        "native": [name for name in diff_names if NATIVE_PRODUCTION_RE.match(name)],
    }


def is_web_only(diff_names: list[str]) -> bool:
    """True when every path in the diff is one the native side cannot see.

    An empty diff is not web-only: nothing was proven about it, so it keeps the
    full set of rows.
    """
    return bool(diff_names) and all(
        any(pattern.match(name) for pattern in WEB_ONLY_RES) for name in diff_names
    )


def skipped(label: str) -> CheckResult:
    return CheckResult(label, WEB_ONLY_SKIP, True, [], skipped=True)


def paused_skip(label: str) -> CheckResult:
    """Product suite row skipped under #464 (CI runs it on the pull request
    into main). A pass of this row is not a pass of the suite."""
    return CheckResult(
        label, "SKIP (per-slice suites off, CI runs them, #464)", True,
        [suite_pause.BANNER], skipped=True,
    )


def zero_delta_ok(
    delta: int, production: list[str], waived: bool, suite: str
) -> tuple[bool, list[str]]:
    """Production changes must grow the owning suite; a flat delta is only
    acceptable under an explicit, visible waiver. delta == 0 is precisely the
    state in which no mutation can ever be killed."""
    if delta != 0 or not production:
        return True, []
    if waived:
        return True, [
            f"{suite} delta +0 with {len(production)} production files changed;"
            " ACK (--expect-no-new-tests); needs coordinator sanction"
        ]
    return False, [
        f"{len(production)} production files changed but the {suite} test count"
        " did not grow; add coverage or rerun with coordinator-sanctioned"
        " --expect-no-new-tests"
    ]


def shrink_ok(delta: int, waived: bool, suite: str) -> tuple[bool, list[str]]:
    """A shrinking suite is coverage removed; it passes only under an explicit,
    visible waiver, and the ACK carries the count so the block says how much."""
    if delta >= 0:
        return True, []
    if waived:
        return True, [
            f"{suite} test count shrank by {-delta};"
            " ACK (--expect-test-shrink); needs coordinator sanction"
        ]
    return False, [
        f"{suite} test count shrank by {-delta}; shrinking coverage needs"
        " coordinator-sanctioned --expect-test-shrink"
    ]


def check_native_tests(
    base_total: int | None,
    same_commit: bool,
    base_notes: list[str],
    production: list[str],
    expect_no_new_tests: bool,
    expect_test_shrink: bool,
) -> CheckResult:
    info("running native tests at HEAD...")
    code, summary, output = run_native_tests(ROOT)
    notes: list[str] = list(base_notes)
    if summary is None:
        notes.append(f"could not parse native test summary (exit {code}); tail:")
        notes.extend(output.splitlines()[-10:])
        return CheckResult("native tests", "unparseable", False, notes)
    total, succeeded = summary
    if same_commit:
        base_total = total
    if base_total is None:
        detail = f"? -> {total}"
        passed = False
    else:
        delta = total - base_total
        detail = f"{base_total} -> {total}  (delta {delta:+d})"
        passed = code == 0 and succeeded == total
        shrink_passed, shrink_notes = shrink_ok(delta, expect_test_shrink, "native")
        notes.extend(shrink_notes)
        passed = passed and shrink_passed
        delta_ok, delta_notes = zero_delta_ok(
            delta, production, expect_no_new_tests, "native"
        )
        notes.extend(delta_notes)
        passed = passed and delta_ok
    if code != 0 or succeeded != total:
        notes.append(f"native suite: {succeeded}/{total} succeeded, exit {code}; tail:")
        notes.extend(output.splitlines()[-10:])
        passed = False
    return CheckResult("native tests", detail, passed, notes)


def check_web_tests(
    base_total: int | None,
    same_commit: bool,
    base_notes: list[str],
    production: list[str],
    expect_no_new_tests: bool,
    expect_test_shrink: bool,
) -> CheckResult:
    info("running web tests at HEAD (load-traced)...")
    code, counts, output = run_web_tests(ROOT, trace=True)
    notes: list[str] = list(base_notes)
    if counts is None:
        notes.append(f"could not parse web TAP summary (exit {code}); tail:")
        notes.extend(output.splitlines()[-10:])
        return CheckResult("web tests", "unparseable", False, notes)
    total = counts["tests"]
    cancelled = counts.get("cancelled", 0)
    if same_commit:
        base_total = total
    if base_total is None:
        detail = f"? -> {total}"
        passed = False
    else:
        delta = total - base_total
        detail = f"{base_total} -> {total}  (delta {delta:+d})"
        passed = code == 0 and cancelled == 0
        shrink_passed, shrink_notes = shrink_ok(delta, expect_test_shrink, "web")
        notes.extend(shrink_notes)
        passed = passed and shrink_passed
        delta_ok, delta_notes = zero_delta_ok(
            delta, production, expect_no_new_tests, "web"
        )
        notes.extend(delta_notes)
        passed = passed and delta_ok
    if code != 0 or cancelled:
        # Gate on exit code and cancellations, never on `# fail`: a hung test
        # is reported cancelledByParent and vanishes from the fail count while
        # the process still exits non-zero.
        notes.append(
            f"web suite exit {code}, fail {counts.get('fail', 0)},"
            f" cancelled {cancelled}; failing tests:"
        )
        not_ok = [
            line for line in output.splitlines() if line.lstrip().startswith("not ok")
        ]
        notes.extend(not_ok[:20] or output.splitlines()[-10:])
        passed = False
    return CheckResult("web tests", detail, passed, notes)


def patch_files(patch_path: str) -> list[str]:
    """Files a patch touches, via git apply --numstat; empty on a bad patch.

    Shared with mutation_verify so both tools agree on what a patch targets.
    """
    proc = run(["git", "apply", "--numstat", patch_path], timeout=GIT_TIMEOUT)
    if proc.returncode != 0:
        return []
    return [line.split("\t")[2] for line in proc.stdout.splitlines() if line]


def expand_mutation_entries(entries: list[str]) -> list[str]:
    """--mutations entries: a directory contributes its *.patch files, sorted."""
    patches: list[str] = []
    for entry in entries:
        path = Path(entry)
        if path.is_dir():
            patches.extend(sorted(str(child) for child in path.glob("*.patch")))
        else:
            patches.append(entry)
    return patches


def uncovered_production_files(
    production_js: list[str], patch_lists: dict[str, list[str]]
) -> list[str]:
    """Changed web production JS files no mutation patch touches.

    One weak patch must not stand in for a multi-file sweep: every changed
    production module needs at least one mutation aimed at it."""
    covered = {name for files in patch_lists.values() for name in files}
    return [name for name in production_js if name not in covered]


def check_mutations(
    production_web: list[str],
    patches: list[str],
    expect_no_mutations: bool,
    deleted: frozenset[str] = frozenset(),
) -> CheckResult:
    """Mutation coverage as a gate row: a passing block implies killed
    mutations, so there is no separate evidence left for a report to
    substitute or omit.

    A file the diff deletes has no code left to mutate, so it is not asked
    for a patch: #415 deleted data/wiring_outputs.js as its ticket required
    and the row failed on a demand nothing could meet. What replaced the file
    is a changed file of its own and is covered on those terms."""
    label = "mutation gate"
    production_js = [
        name
        for name in production_web
        if WEB_JS_RE.match(name) and name not in deleted
    ]
    if not patches:
        if not production_js:
            return CheckResult(label, "not required", True, [])
        if expect_no_mutations:
            return CheckResult(
                label,
                "ACK (expect-no-mutations)",
                True,
                [
                    f"{len(production_js)} web production JS files changed with"
                    " no mutation evidence; needs coordinator sanction"
                ],
            )
        notes = [f"web production JS changed: {name}" for name in production_js]
        notes.append(
            "supply mutation patches via --mutations (files or a directory of"
            " *.patch), or rerun with coordinator-sanctioned"
            " --expect-no-mutations"
        )
        return CheckResult(label, "patches missing", False, notes)
    passed = True
    notes = []
    patch_lists = {patch: patch_files(patch) for patch in patches}
    uncovered = uncovered_production_files(production_js, patch_lists)
    if uncovered:
        passed = False
        notes.extend(f"no mutation patch touches: {name}" for name in uncovered)
        notes.append(
            "every changed web production JS file needs at least one mutation"
            " patch aimed at it"
        )
    info(f"running {MUTATION_SCRIPT} on {len(patches)} patches...")
    # A backstop for a wedged runner, not a budget: one possible load-map
    # rebuild, then every patch widened to every file at the per-file ceiling.
    # mutation_verify bounds each child itself.
    per_file = MUTATION_FILE_TIMEOUT + 5
    timeout = 120 + WEB_TEST_TIMEOUT + per_file * len(web_test_files(ROOT)) * len(patches)
    cmd = ["python3", MUTATION_SCRIPT, *patches]
    # The runner takes the web-test lock too (standalone runs need it); holding
    # it here makes its acquire a no-op instead of a wait on ourselves.
    with web_test_lock(cmd):
        proc = run(cmd, timeout=timeout)
    for line in proc.stderr.splitlines():
        info(f"  {line}")
    table = mutation_table(proc.stdout)
    if proc.returncode != 0:
        passed = False
        notes.append(f"{MUTATION_SCRIPT} exit {proc.returncode}")
        if not table:
            notes.extend(proc.stdout.splitlines()[-(len(patches) + 4) :])
        stderr_tail = proc.stderr.strip()
        if stderr_tail:
            notes.extend(stderr_tail.splitlines()[-5:])
    return CheckResult(label, f"{len(patches)} patches", passed, notes, table=table)


def mutation_table(stdout: str) -> list[str]:
    """The runner's table - header and one row per patch - for the block.

    The runner's own "mutation gate: PASS" summary line is left out: the
    block's mutation row already says it, and says it with the gate's status.
    """
    return [
        line for line in stdout.splitlines()
        if line.strip() and not line.startswith("mutation gate:")
    ]


def deleted_tests_result(names: list[str], waived: bool) -> CheckResult:
    notes = [f"deleted: {name}" for name in names]
    if names and waived:
        notes.append("ACK (--expect-test-shrink); needs coordinator sanction")
    elif names:
        notes.append(
            "deleting a test file needs coordinator-sanctioned --expect-test-shrink"
        )
    return CheckResult(
        "deleted test files", str(len(names)), waived or not names, notes
    )


def check_deleted_tests(base_sha: str, expect_test_shrink: bool) -> CheckResult:
    names = git(
        ["diff", "--diff-filter=D", "--name-only", base_sha, "HEAD", "--", "test/"]
    ).splitlines()
    return deleted_tests_result(names, expect_test_shrink)


def check_command_exit(
    label: str,
    cmd: list[str],
    timeout: int = DEFAULT_TIMEOUT,
    env: dict | None = None,
    lock: bool = False,
    advisory_re: re.Pattern | None = None,
) -> CheckResult:
    """The command's exit status as a row.

    `advisory_re` picks lines out of the command's stdout that the summary
    lists as NOTE, the row passing or failing; its first group is the text kept.
    """
    info(f"running {' '.join(cmd)}...")
    proc = run(cmd, timeout=timeout, env=env, lock=lock)
    notes: list[str] = []
    if proc.returncode != 0:
        notes.append(f"{' '.join(cmd)} failed; tail:")
        notes.extend((proc.stdout + proc.stderr).splitlines()[-10:])
    advisories = advisory_re.findall(proc.stdout) if advisory_re else []
    return CheckResult(label, f"exit {proc.returncode}", proc.returncode == 0, notes,
                       advisories=advisories)


# tools/check_task_stack_chains.py prints its notes as "  note: ...", among
# them a chain that walked off its recorded figure but still fits the stack;
# the gate used to drop them with the rest of a passing command's output
# (#592). That drift note is written only for an allocation-rule chip
# (esp32p4) and the gate walks artoo_esp32, so it stays dormant here until the
# gate walks a P4 env - cut on purpose; this regex is the ready plumbing.
STACK_NOTE_RE = re.compile(r"^\s*note: (.+)$", re.M)


# `make test-tools` runs unittest discovery over these, in this order, then
# each test/test_tools/*.js with node; make stops at the first that fails.
SELF_TEST_DIRS = ("test/test_tools", "tests/hooks")
_FIXTURES = {"setUpClass", "tearDownClass", "setUpModule", "tearDownModule"}
_UNITTEST_FAILURE_RE = re.compile(r"^(?:FAIL|ERROR): (\S+) \(([^)]*)\)", re.M)
_NODE_RUN_RE = re.compile(r"^node (test/test_tools/\S+\.js)$", re.M)


def failing_self_test_ids(output: str) -> list[str]:
    """The ids `make test-tools` reported failing, in a form that re-runs them.

    Unittest ids are dotted (`test_mod.Class.test_x`); a module that failed to
    import is its module name. A node failure is the last `node <file>` line,
    because make stops on it.
    """
    ids: list[str] = []
    for name, where in _UNITTEST_FAILURE_RE.findall(output):
        if where.startswith("unittest.loader._Failed"):
            test_id = name
        elif name in _FIXTURES:
            # `ERROR: setUpClass (test_a.K)`: re-run the class (or module),
            # since test_a.K.setUpClass is no test and always fails to load.
            test_id = where
        elif where.endswith(f".{name}"):
            test_id = where
        else:
            test_id = f"{where}.{name}"
        if test_id not in ids:
            ids.append(test_id)
    if not ids:
        nodes = _NODE_RUN_RE.findall(output)
        if nodes:
            ids.append(nodes[-1])
    return ids


def red_ids_in(worktree: Path, test_ids: list[str]) -> tuple[list[str], list[str]]:
    """(the ids that fail in worktree, notes). A test absent there does not fail.

    One unittest call per directory, and an id counts only when that run's own
    FAIL/ERROR lines name it: a method the slice added to a module the base
    has makes unittest exit 1 with a loader error under the bare method name,
    which is the slice's test, not a red base. A run that times out (124)
    proves nothing either way, so its ids are not counted and a note says so.
    """
    red: list[str] = []
    notes: list[str] = []
    groups: dict[str, list[str]] = {}
    for test_id in test_ids:
        if test_id.endswith(".js"):
            if not (worktree / test_id).is_file():
                continue
            proc = run(["node", test_id], cwd=worktree, timeout=240)
            if proc.returncode == 124:
                notes.append(f"base re-run of {test_id} timed out; not counted")
            elif proc.returncode != 0:
                red.append(test_id)
            continue
        module = test_id.split(".")[0]
        for directory in SELF_TEST_DIRS:
            if (worktree / directory / f"{module}.py").is_file():
                groups.setdefault(directory, []).append(test_id)
                break
    for directory, ids in groups.items():
        proc = run([sys.executable, "-m", "unittest", "-q", "-b", *ids],
                   cwd=worktree / directory, timeout=240)
        if proc.returncode == 124:
            notes.append(f"base re-run in {directory} timed out; not counted: {' '.join(ids)}")
            continue
        failing = failing_self_test_ids(proc.stdout + proc.stderr)
        red.extend(test_id for test_id in ids if test_id in failing)
    return [test_id for test_id in test_ids if test_id in red], notes


def red_base_ids(base_sha: str, test_ids: list[str], repo: Path = ROOT) -> tuple[list[str], list[str]]:
    """(the ids among test_ids that also fail at base_sha, notes)."""
    info(f"re-running {len(test_ids)} failing self-test(s) at {base_sha[:12]} (temporary worktree)...")
    with base_worktree(base_sha, repo) as worktree:
        return red_ids_in(worktree, test_ids)


def check_self_tests(base_sha: str) -> CheckResult:
    """`make test-tools`, with a failure on a red base named as one.

    `make test-tools`, not a bare unittest discovery: the target also runs
    each test/test_tools/*.js with node, which discovery never sees (#466). It
    is the same command CI runs. The Python half alone takes about 80 s here,
    so the timeout leaves room for both. The ids are read from the whole
    output: a FAIL line sits above its traceback, out of the printed tail.
    """
    cmd = ["make", "test-tools"]
    info(f"running {' '.join(cmd)}...")
    proc = run(cmd, timeout=240)
    output = proc.stdout + proc.stderr
    result = CheckResult("gate self-tests", f"exit {proc.returncode}", proc.returncode == 0, [])
    if result.passed:
        return result
    result.notes.append(f"{' '.join(cmd)} failed; tail:")
    result.notes.extend(output.splitlines()[-10:])
    test_ids = failing_self_test_ids(output)
    if not test_ids:
        return result
    try:
        on_base, notes = red_base_ids(base_sha, test_ids)
    except RuntimeError as exc:
        result.notes.append(f"base re-run failed: {exc}")
        return result
    result.notes.extend(notes)
    return red_base_result(result, test_ids, on_base, base_sha)


def red_base_result(result: CheckResult, test_ids: list[str], on_base: list[str],
                    base_sha: str) -> CheckResult:
    """Relabel a failed self-tests row whose every failing id fails on the base too."""
    if test_ids and on_base == test_ids:
        result.detail = f"RED BASE: {' '.join(test_ids)} fail on {base_sha[:12]}"
    elif on_base:
        result.notes.append(f"also failing on {base_sha[:12]}: {' '.join(on_base)}")
    return result


def always_created_tasks(chip: str, recipes: dict) -> list[tuple[str, int]]:
    """(task, stack bytes) of every task each boot on `chip` creates."""
    return [
        (entry["task"], entry["chips"][chip]["stack_bytes"])
        for entry in recipes["tasks"]
        if chip in entry["chips"] and entry["chips"][chip]["created"] == "always"
    ]


def boot_heap_bytes(static_ram: int, chip: str, recipes: dict) -> int:
    """The boot heap figure: static .data + .bss, plus the stack and TCB of
    every task each boot on `chip` creates.

    It is what a boot takes from internal RAM before anything runs, and it can
    be read from a build. It is NOT runtime heap: WiFi and lwIP buffers, the
    HTTP server's task and sockets, request bodies, a conditionally created
    task (an RC input, the dome, audio, the aux LEDs, the PCA9685 sender, the
    OTA task) and every transient allocation are outside it, and so is the
    allocator's per-block overhead. `make bench-auto`'s memory log is the
    runtime truth; this figure exists so a slice that grows the part a build
    CAN see is caught at that slice (#468).
    """
    tcb = recipes["metadata"]["tcb_bytes"][chip]
    return static_ram + sum(stack + tcb for _, stack in always_created_tasks(chip, recipes))


def boot_heap_verdict(
    figure: int, env_budget: dict, expect_heap_growth: int | None,
    against_merge_base: bool = False,
) -> tuple[bool, str, list[str]]:
    """(passed, detail, notes) for the boot heap figure against its baseline.

    `against_merge_base` is for the gate, the one caller with a merge base: the
    detail then says the delta is not against it. `make check-build-budgets`
    shares this text and has no merge base to disown.

    Growth past the baseline by more than the threshold fails, unless the run
    names at least that many bytes with --expect-heap-growth, which a
    coordinator grants like the other waivers; the ACK is then printed with
    both numbers. The baseline moves only by an operator-approved edit of
    tools/build_budgets.json, never by the gate.
    """
    baseline = env_budget.get("boot_heap_baseline_bytes")
    threshold = env_budget.get("boot_heap_threshold_bytes")
    if baseline is None or threshold is None:
        return False, f"Boot heap {figure} (no baseline)", [
            "No boot_heap_baseline_bytes / boot_heap_threshold_bytes in build_budgets.json"
        ]
    growth = figure - baseline
    # The baseline is the stamped figure in build_budgets.json, not the gate's
    # merge base: a delta read as "vs base" was chased as the slice's own by
    # eight sessions on #558 (#592). Say which number it is.
    stamp = env_budget.get("boot_heap_baseline_measured_at")
    stamped = f"{baseline} ({stamp})" if stamp else f"{baseline}"
    clause = ", not the merge base" if against_merge_base else ""
    detail = f"Boot heap {figure} ({growth:+d} vs stamped baseline {stamped}{clause})"
    if growth <= threshold:
        return True, detail, []
    grew = f"boot heap grew {growth} B over the {baseline} B baseline (threshold {threshold} B)"
    if expect_heap_growth is not None and expect_heap_growth >= growth:
        return True, detail, [
            f"{grew}; ACK (--expect-heap-growth {expect_heap_growth}); needs coordinator sanction"
        ]
    short = (f"; --expect-heap-growth {expect_heap_growth} names fewer bytes than that"
             if expect_heap_growth is not None else "")
    return False, detail, [
        f"{grew}{short}; give the bytes back, or name them with a coordinator-sanctioned"
        " --expect-heap-growth <bytes>"
    ]


def check_build_budget(
    env_name: str = "artoo_esp32", expect_heap_growth: int | None = None
) -> CheckResult:
    """Check if built firmware exceeds the budget for flash/RAM.

    Only the slice gate checks artoo_esp32 budget. CI wiring is separate.
    Measures both flash (from .bin file) and RAM (via size -A on .elf).

    An unmeasurable budget must fail loudly, naming what could not be measured.
    """
    budgets = load_budgets()
    if not budgets or "envs" not in budgets or env_name not in budgets["envs"]:
        return CheckResult(
            "build budget", "no budget for env", False,
            [f"Budget file missing or no entry for {env_name}"]
        )

    env_budget = budgets["envs"][env_name]
    notes: list[str] = []

    # Measure both flash and RAM
    try:
        flash_bytes, ram_bytes = get_build_sizes(env_name)
    except Exception as e:
        return CheckResult(
            "build budget", "measurement failed", False,
            [f"Failed to measure {env_name} sizes: {str(e)}"]
        )

    # Both flash and RAM must be successfully measured
    if flash_bytes is None:
        return CheckResult(
            "build budget", "no flash artifact", False,
            [f"Could not measure {env_name} firmware.bin"]
        )

    if ram_bytes is None:
        return CheckResult(
            "build budget", "no RAM measurement", False,
            [f"Could not measure static RAM for {env_name}"]
        )

    flash_ceiling = env_budget.get("flash_budget_bytes")
    ram_ceiling = env_budget.get("ram_budget_bytes")

    if flash_ceiling is None:
        return CheckResult(
            "build budget", "unconfigured", False,
            [f"No flash_budget_bytes for {env_name}"]
        )

    if ram_ceiling is None:
        return CheckResult(
            "build budget", "unconfigured", False,
            [f"No ram_budget_bytes for {env_name}"]
        )

    try:
        chip, _ = platform_for_env(env_name, budgets)
        recipes = json.loads(TASK_RECIPES.read_text(encoding="utf-8"))
        boot_heap = boot_heap_bytes(ram_bytes, chip, recipes)
        info(f"boot heap {env_name}: static {ram_bytes} + "
             f"{', '.join(task for task, _ in always_created_tasks(chip, recipes))}")
    except Exception as e:
        return CheckResult(
            "build budget", "no boot heap figure", False,
            [f"Could not compute the boot heap figure for {env_name}: {e}"]
        )

    # Check budgets
    flash_over_budget = flash_bytes > flash_ceiling
    ram_over_budget = ram_bytes > ram_ceiling

    detail_parts = []

    if flash_over_budget:
        overage = flash_bytes - flash_ceiling
        pct_used = (flash_bytes / flash_ceiling) * 100
        detail_parts.append(f"Flash {flash_bytes} > {flash_ceiling} ({pct_used:.1f}%)")
        notes.append(f"Flash budget exceeded: {overage} bytes over ({pct_used - 100:.1f}%)")
    else:
        pct_used = (flash_bytes / flash_ceiling) * 100
        detail_parts.append(f"Flash {flash_bytes} < {flash_ceiling} ({pct_used:.1f}%)")

    if ram_over_budget:
        overage = ram_bytes - ram_ceiling
        pct_used = (ram_bytes / ram_ceiling) * 100
        detail_parts.append(f"RAM {ram_bytes} > {ram_ceiling} ({pct_used:.1f}%)")
        notes.append(f"RAM budget exceeded: {overage} bytes over ({pct_used - 100:.1f}%)")
    else:
        pct_used = (ram_bytes / ram_ceiling) * 100
        detail_parts.append(f"RAM {ram_bytes} < {ram_ceiling} ({pct_used:.1f}%)")

    boot_passed, boot_detail, boot_notes = boot_heap_verdict(
        boot_heap, env_budget, expect_heap_growth, against_merge_base=True
    )
    detail_parts.append(boot_detail)
    notes.extend(boot_notes)

    detail = " | ".join(detail_parts)
    passed = not (flash_over_budget or ram_over_budget) and boot_passed
    return CheckResult("build budget", detail, passed, notes)


def added_lines(base_sha: str, pathspec: list[str]) -> list[tuple[str, str]]:
    """(file, line) pairs added between base and HEAD."""
    diff = git(["diff", base_sha, "HEAD", "--", *pathspec])
    current = ""
    added: list[tuple[str, str]] = []
    for line in diff.splitlines():
        if line.startswith("+++ b/"):
            current = line[6:]
        elif line.startswith("+") and not line.startswith("+++"):
            added.append((current, line[1:]))
    return added


def check_version_json(base_sha: str) -> CheckResult:
    names = git(["diff", "--name-only", base_sha, "HEAD"]).splitlines()
    hits = [name for name in names if VERSION_JSON_RE.match(name)]
    notes = [f"in diff: {name}" for name in hits]
    return CheckResult(
        "data/*version.json in diff",
        f"{len(hits)} files",
        not hits,
        notes,
    )


def check_gate_script(base_sha: str, expect_gate_edit: bool) -> CheckResult:
    names = git(
        ["diff", "--name-only", base_sha, "HEAD", "--", *VERIFIER_SCRIPTS]
    ).splitlines()
    if not names:
        return CheckResult("gate script in diff", "0 files", True, [])
    if expect_gate_edit:
        notes = ["gate edit acknowledged via --expect-gate-edit; needs coordinator sanction"]
        return CheckResult("gate script in diff", "ACK (expect-gate-edit)", True, notes)
    notes = [f"in diff: {name}" for name in names]
    notes.append(
        "no verifier script may be edited by the slice it verifies; rerun"
        " with --expect-gate-edit only for coordinator-sanctioned gate work"
    )
    return CheckResult("gate script in diff", f"{len(names)} files", False, notes)


# The load smoke's driver: node, an ES module, given the repo root in
# LOAD_SMOKE_ROOT_ENV. It prints ONE JSON line: {"pages", "modules", "loaded",
# "failures": [{"page", "module", "error"}]}; anything else is a failed run.
# It lives here rather than in a file of its own so it is hashed with the gate.
LOAD_SMOKE_ROOT_ENV = "PROTOR2_LOAD_SMOKE_ROOT"
LOAD_SMOKE_TIMEOUT = 180
LOAD_SMOKE_DRIVER = r"""
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { pathToFileURL } from "node:url";
const root = process.env.PROTOR2_LOAD_SMOKE_ROOT;
const data = join(root, "data");
const failures = [];
const late = [];
// A rejection no module handles: recorded against the page, never left to
// decide node's exit code.
process.on("unhandledRejection", (error) => late.push(error));
// The error and where it was thrown: vm puts "file.js:line" on the stack's
// first line, the source excerpt after it, and the message below that.
const say = (error) => {
  const message = error instanceof Object && "message" in error ? `${error.name}: ${error.message}` : String(error);
  const where = /([\w.-]+\.js:\d+)/.exec(String((error && error.stack) || "").split("\n")[0]);
  return (where ? `${message} at ${where[1]}` : message).slice(0, 400);
};
const moduleOf = (error, fallback) => {
  const hit = /([\w.-]+\.js):\d+/.exec(String((error && error.stack) || ""));
  return hit ? hit[1] : fallback;
};
const { loadPageModule, HARNESS_SCRIPTS } = await import(
  pathToFileURL(join(root, "test/test_web/helpers/page_module_env.js")).href);
const harness = new Set(HARNESS_SCRIPTS);
// A page as a build stages it: each PA:INCLUDE partial from the default asset
// set when it has one, else from the data root (tools/gzip_fsdata.py, ADR 0065).
const staged = (page) => readFileSync(join(data, page), "utf-8").replace(
  /<!--\s*PA:INCLUDE\s+([\w.-]+\.html)(?:#[\w-]+)?\s*-->/g, (_d, partial) => {
    const fromSet = join(data, "asset-sets", "default", partial);
    return readFileSync(existsSync(fromSet) ? fromSet : join(data, partial), "utf-8");
  });
const declared = new Set();
const loaded = new Set();
let pages = 0;
for (const page of readdirSync(data).filter((n) => n.endsWith(".html")).sort()) {
  const html = staged(page);
  const list = /data-scripts="([^"]*)"/.exec(html);
  if (!list) continue;
  const scripts = list[1].split(",").map((s) => s.trim().replace(/^\//, "")).filter((s) => s && !harness.has(s));
  if (!scripts.length) continue;
  pages += 1;
  scripts.forEach((s) => declared.add(s));
  const seed = {};
  for (const island of html.matchAll(/<script\s+type="application\/json"\s+id="([^"]+)"\s*>([\s\S]*?)<\/script>/g)) {
    seed[island[1]] = { textContent: island[2] };
  }
  late.length = 0;
  try {
    const env = loadPageModule(scripts.at(-1), { chain: scripts.slice(0, -1), seed });
    await env.settle();
  } catch (error) {
    failures.push({ page, module: moduleOf(error, scripts.at(-1)), error: say(error) });
    continue;
  }
  scripts.forEach((s) => loaded.add(s));
  for (const error of late) {
    failures.push({ page, module: moduleOf(error, scripts.at(-1)), error: "rejected at load: " + say(error) });
  }
}
const modules = readdirSync(data).filter((n) => n.endsWith(".js") && !harness.has(n)).sort();
for (const module of modules) {
  if (!declared.has(module)) failures.push({ page: "-", module, error: "on no page's data-scripts, so never loaded" });
}
console.log(JSON.stringify({ pages, modules: modules.length, loaded: loaded.size, failures }));
"""


def check_load_smoke(root: Path = ROOT) -> CheckResult:
    """Every data/*.js module loads in the web suites' harness (check 15)."""
    label = "web modules load"
    proc = run(["node", "--no-warnings", "--input-type=module", "-e", LOAD_SMOKE_DRIVER],
               cwd=root, timeout=LOAD_SMOKE_TIMEOUT,
               env={**os.environ, LOAD_SMOKE_ROOT_ENV: str(root)},
               memory_limit=TEST_MEMORY_LIMIT_BYTES)
    report = None
    for line in reversed(proc.stdout.splitlines()):
        try:
            report = json.loads(line)
            break
        except json.JSONDecodeError:
            continue
    if not isinstance(report, dict) or not isinstance(report.get("failures"), list):
        tail = (proc.stdout + proc.stderr).strip().splitlines()[-8:]
        return CheckResult(label, f"no report (exit {proc.returncode})", False,
                           ["the load smoke printed no report; tail:", *tail])
    failures = report["failures"]
    # A clean report from a run that then failed (a teardown throw, a timeout
    # after the line) is still a failed run: the exit code is evidence too.
    if proc.returncode != 0:
        tail = (proc.stdout + proc.stderr).strip().splitlines()[-8:]
        notes = [f"{f.get('module')} ({f.get('page')}): {f.get('error')}" for f in failures]
        return CheckResult(label, f"node exit {proc.returncode}", False,
                           [*notes, f"the load smoke exited {proc.returncode}; tail:", *tail])
    if not failures:
        return CheckResult(label, f"{report.get('modules')} on {report.get('pages')} pages", True, [])
    notes = [f"{f.get('module')} ({f.get('page')}): {f.get('error')}" for f in failures]
    notes.append("a module that throws at load in the harness crashes every suite that boots it;"
                 " fix the module, or the stand-in it needs in test/test_web/helpers/")
    return CheckResult(label, f"{len(failures)} throw at load", False, notes)


def check_fenced_paths(base_sha: str, fences: list[str]) -> CheckResult:
    if not fences:
        return CheckResult("fenced paths", "none declared", True, [])
    names = git(["diff", "--name-only", base_sha, "HEAD", "--", *fences]).splitlines()
    notes = [f"fenced path touched: {name}" for name in names]
    if names:
        notes.append("fenced paths are out of scope for this slice by coordinator order")
    return CheckResult("fenced paths", f"{len(names)} touched", not names, notes)


def script_blob_hash(script: str = GATE_SCRIPT) -> str:
    proc = run(["git", "hash-object", script], timeout=GIT_TIMEOUT)
    return proc.stdout.strip()[:12] if proc.returncode == 0 else "unknown"


def porcelain_nonversion_paths(porcelain: str) -> list[str]:
    """Paths from `git status --porcelain` output, minus data/*version.json.

    Renames report their destination path. Shared with mutation_verify so both
    tools agree on what counts as a dirty tree.
    """
    paths: list[str] = []
    for line in porcelain.splitlines():
        path = line[3:]
        if " -> " in path:
            path = path.split(" -> ", 1)[1]
        if not VERSION_JSON_RE.match(path):
            paths.append(path)
    return paths


def working_tree_dirty() -> bool:
    """True when the working tree differs from HEAD beyond data/*version.json."""
    return bool(porcelain_nonversion_paths(git(["status", "--porcelain"])))


def env_fingerprint() -> str:
    # `pio --version` reads a version string and builds nothing, so it stays
    # outside the build lock: queueing a provenance line behind another
    # agent's build would delay the block for no gain in serialisation.
    def first_line(cmd: list[str]) -> str:
        proc = run(cmd, timeout=60)
        text = (proc.stdout or proc.stderr).strip()
        return text.splitlines()[0] if proc.returncode == 0 and text else "unknown"

    # The `pio` on PATH is not what builds: pioarduino runs the build inside
    # the core dir's penv, which can upgrade itself while PATH's stays put
    # (2026-10-05). Both versions, so a provenance line shows the drift.
    penv_core = pio_lock.core_dir_for("artoo_esp32")
    return " | ".join(
        (
            first_line(["pio", "--version"]),
            f"penv PlatformIO Core {pio_lock.penv_version(penv_core)}",
            first_line(["python3", "--version"]),
            first_line(["node", "--version"]),
        )
    )


def c_code_part(line: str) -> str:
    """The code on one C/C++ line, with its comment dropped.

    The per-line form of tools/operator_copy.py blank_js_comments(): the gate
    sees one added line at a time, so a line whose first non-space character
    is `*` is treated as a block-comment body and yields nothing (a `*/` there
    closes it, and what follows is code again). Outside a string literal a
    `//` ends the code, and a `/*` is dropped through its `*/` on the same
    line, or to the end of the line when it does not close there.
    String-aware, because `"http://x"` is not a comment.

    Not handled: a block comment's middle line that does not begin with `*`.
    Without the lines above it there is no way to know it is inside a
    comment, so it still reaches the pattern as code.
    """
    stripped = line.lstrip()
    if stripped.startswith("*"):
        close = stripped.find("*/")
        if close < 0:
            return ""
        line = stripped[close + 2:]
    code = []
    index, end = 0, len(line)
    while index < end:
        char = line[index]
        if char in "'\"":
            start = index
            index += 1
            while index < end and line[index] != char:
                index += 2 if line[index] == "\\" else 1
            index += 1
            code.append(line[start:index])
            continue
        if char == "/" and index + 1 < end and line[index + 1] == "/":
            break
        if char == "/" and index + 1 < end and line[index + 1] == "*":
            close = line.find("*/", index + 2)
            if close < 0:
                break
            code.append(" ")
            index = close + 2
            continue
        code.append(char)
        index += 1
    return "".join(code)


def code_matches(pattern: re.Pattern, line: str) -> bool:
    # Both callers ask about code, not prose: an `extern` or an `#ifndef
    # ARDUINO` named in a comment declares nothing and guards nothing, so the
    # comment is dropped before matching.
    return bool(pattern.search(c_code_part(line)))


def text_matches(pattern: re.Pattern, line: str) -> bool:
    return bool(pattern.search(line))


def check_added_pattern(
    label: str, base_sha: str, pathspec: list[str], pattern: re.Pattern,
    matches=code_matches,
) -> CheckResult:
    hits = [
        (path, line)
        for path, line in added_lines(base_sha, pathspec)
        if matches(pattern, line)
    ]
    notes = [f"{path}: {line.strip()}" for path, line in hits]
    return CheckResult(label, str(len(hits)), not hits, notes)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Mechanical PASS/FAIL gate for a branch against a base ref."
    )
    parser.add_argument("--base", required=True, help="base ref, e.g. phase/v1.0.0")
    parser.add_argument(
        "--fenced",
        action="append",
        default=[],
        metavar="PATHSPECS",
        help="comma-separated pathspecs the slice must not touch; repeatable",
    )
    parser.add_argument(
        "--expect-gate-edit",
        action="store_true",
        help="acknowledge a coordinator-sanctioned edit to this script;"
        " the ACK is visible in the printed block",
    )
    parser.add_argument(
        "--expect-no-new-tests",
        action="store_true",
        help="acknowledge, with coordinator sanction, that this slice changes"
        " production code without growing the owning test suite;"
        " the ACK is visible in the printed block",
    )
    parser.add_argument(
        "--expect-test-shrink",
        action="store_true",
        help="acknowledge, with coordinator sanction, that this slice deletes"
        " tests or test files; the ACK, the count and every deleted file are"
        " visible in the printed block",
    )
    parser.add_argument(
        "--expect-heap-growth",
        type=int,
        metavar="BYTES",
        help="acknowledge, with coordinator sanction, that this slice grows the"
        " boot heap figure past its baseline by up to BYTES; the ACK and both"
        " numbers are visible in the printed block",
    )
    parser.add_argument(
        "--mutations",
        action="append",
        default=[],
        metavar="PATHS",
        help="comma-separated mutation patch files or directories of *.patch;"
        " repeatable; required when the diff touches web production JS",
    )
    parser.add_argument(
        "--expect-no-mutations",
        action="store_true",
        help="acknowledge, with coordinator sanction, that this slice changes"
        " web production JS without mutation evidence;"
        " the ACK is visible in the printed block",
    )
    parser.add_argument(
        "--json", metavar="PATH", help="also write the results as JSON to PATH"
    )
    args = parser.parse_args()
    fences = [spec for chunk in args.fenced for spec in chunk.split(",") if spec]
    mutations = expand_mutation_entries(
        [spec for chunk in args.mutations for spec in chunk.split(",") if spec]
    )

    try:
        base_sha = git(["merge-base", args.base, "HEAD"]).strip()
        head_sha = git(["rev-parse", "HEAD"]).strip()
    except RuntimeError as err:
        print(f"error: {err}", file=sys.stderr)
        return 2

    # A killed run must not strand its base worktree in /tmp. The finally in
    # base_totals() covers a clean return; SystemExit from the handler unwinds
    # through subprocess.run, which kills the child it was waiting on, and
    # through that finally, and atexit catches whatever is left.
    atexit.register(remove_base_worktrees)

    def on_signal(signum, _frame):
        raise SystemExit(128 + signum)

    for signum in (signal.SIGTERM, signal.SIGINT):
        signal.signal(signum, on_signal)

    hashes = {
        "gate": script_blob_hash(GATE_SCRIPT),
        "mut": script_blob_hash(MUTATION_SCRIPT),
        "trace": script_blob_hash(TRACE_SCRIPT),
    }
    dirty = working_tree_dirty()
    env = env_fingerprint()
    diff_names = git(["diff", "--name-only", base_sha, "HEAD"]).splitlines()
    diff_files = len(diff_names)
    production = production_changes(diff_names)
    web_only = is_web_only(diff_names)
    print(
        f"gate {hashes['gate']}  mut {hashes['mut']}  trace {hashes['trace']}"
        f"  head {head_sha[:12]}{'  DIRTY' if dirty else ''}"
    )
    print(
        f"base {args.base}  merge-base {base_sha[:12]}  files {diff_files}"
        f"  web-only {'yes' if web_only else 'no'}"
    )
    print(f"env  {env}")
    print()

    stage_seconds: dict[str, float] = {}

    def stage(name: str, thunk):
        """Run one stage and record its wall time - stderr and --json only."""
        started = time.monotonic()
        try:
            return thunk()
        finally:
            elapsed = time.monotonic() - started
            stage_seconds[name] = round(elapsed, 1)
            info(f"{name} {elapsed:.1f}s")

    # #464: do not pay for base suites while the product suites themselves are
    # skipped. The switch lives in tools/suite_pause.py.
    product_suites_paused = suite_pause.paused()
    if product_suites_paused:
        info(suite_pause.BANNER)

    same_commit = base_sha == head_sha
    if same_commit or product_suites_paused:
        base: dict[str, int | None] = {"native": None, "web": None}
        base_notes: dict[str, list[str]] = {"native": [], "web": []}
    else:
        key = cache_key(base_sha, hashes, node_version())
        base, base_notes = stage(
            "base suites", lambda: base_totals(base_sha, key, need_native=not web_only)
        )

    results = [
        stage("self-tests", lambda: check_self_tests(base_sha)),
        paused_skip("native tests") if product_suites_paused else (
            skipped("native tests") if web_only else stage("native", lambda: check_native_tests(
                base.get("native"),
                same_commit,
                base_notes["native"],
                production["native"],
                args.expect_no_new_tests,
                args.expect_test_shrink,
            ))
        ),
        paused_skip("web tests") if product_suites_paused else stage("web", lambda: check_web_tests(
            base["web"],
            same_commit,
            base_notes["web"],
            production["web"],
            args.expect_no_new_tests,
            args.expect_test_shrink,
        )),
        paused_skip("mutation gate") if product_suites_paused else stage("mutations", lambda: check_mutations(
            production["web"],
            mutations,
            args.expect_no_mutations,
            frozenset(
                git(["diff", "--diff-filter=D", "--name-only", base_sha, "HEAD"])
                .splitlines()
            ),
        )),
        check_deleted_tests(base_sha, args.expect_test_shrink),
        # Outside the #464 pause and the web-only skip on purpose: loading is
        # not the suite, and a load crash is what the paused suites hid (#545).
        stage("load smoke", check_load_smoke),
    ]

    # pio run with explicit PLATFORMIO_CORE_DIR to avoid inheriting from shell,
    # and under the machine-wide build lock (AGENTS.md "The build lock").
    pio_env = os.environ.copy()
    pio_env["PLATFORMIO_CORE_DIR"] = get_platformio_core_dir("artoo_esp32")
    # The firmware compile is also the staging check: tools/gzip_fsdata.py is a
    # pre: extra script that runs on every `pio run`, minifying every data/ JS
    # and CSS file through esbuild (a syntax error fails the build) and
    # resolving the HTML includes. A data/ file that no web test opens has no
    # other check, so a web-only diff keeps this row.
    #
    # Not `-t buildfs`, which #405 specified for web-only diffs: measured
    # 2026-09-18 in a fresh worktree, buildfs entered the framework reinstall
    # (the per-worktree stamp was missing), compiled the IDF libs and exited
    # before `Copied compiled` - leaving the machine-wide artoo framework pool
    # pristine behind a stamp claiming it was rebuilt, the uploadfs fault
    # (coordinate-epic SKILL.md "The build lock"). A full `pio run` completes
    # that cycle. Every worker gates from a fresh worktree.
    results.append(stage("pio run", lambda: check_command_exit(
        "pio run -e artoo_esp32", ["pio", "run", "-e", "artoo_esp32"],
        env=pio_env, lock=True,
    )))
    if web_only:
        results.extend([skipped("build budget"), skipped("task stack chains")])
    else:
        results.extend([
            stage("build budget", lambda: check_build_budget(
                "artoo_esp32", args.expect_heap_growth)),
            # Re-walk every task's recorded chain against the image the row above
            # just linked, and fail when a chain has outgrown its
            # *_MEASURED_CHAIN_BYTES constant (ADR 0040, #271). The static_assert
            # in include/config.h stops the CONSTANT being trimmed; nothing noticed
            # the CHAIN growing past it, which is the half #226 found with a reboot
            # on both boards.
            #
            # Outside the locked phase and with no env on purpose: it disassembles
            # the existing .pio/build/artoo_esp32/firmware.elf and starts no build.
            #
            # Never give this -fstack-usage. The chain comes from the linked image,
            # not from .su files, and setting PLATFORMIO_BUILD_SRC_FLAGS changes
            # PlatformIO's project checksum - the next plain pio invocation then
            # wipes every directory under .pio/build/. ADR 0040 assumed the flag
            # was needed; #271 measured that it is both unnecessary and destructive.
            #
            # Under the build lock, like the pio calls: the check reads the
            # shared framework-arduinoespressif32-libs archives, which another
            # worktree's first build extracts and rebuilds IN PLACE. Read
            # unlocked, it raced one twice on #355's rework wave and failed on
            # "no archives under .../esp32/lib" with nothing wrong in the slice.
            stage("stack chains", lambda: check_command_exit(
                "task stack chains",
                ["python3", "tools/check_task_stack_chains.py", "--env", "artoo_esp32"],
                timeout=900,
                lock=True,
                advisory_re=STACK_NOTE_RE,
            )),
        ])
    results.extend([
        stage("drift", lambda: check_command_exit(
            "check-action-drift", ["python3", "tools/check_action_registry_drift.py"]
        )),
        check_version_json(base_sha),
        check_added_pattern("new extern in .cpp", base_sha, ["*.cpp"], EXTERN_RE),
        check_added_pattern(
            "new #ifndef ARDUINO in inc/", base_sha, ["include/"], ARDUINO_GUARD_RE
        ),
        check_added_pattern(
            "old glossary name added", base_sha, [], OLD_GLOSSARY_RE, text_matches
        ),
        check_gate_script(base_sha, args.expect_gate_edit),
        check_fenced_paths(base_sha, fences),
    ])

    for result in results:
        status = "SKIP" if result.skipped else "PASS" if result.passed else "FAIL"
        print(f"{result.label:<{LABEL_WIDTH}}{result.detail:<{DETAIL_WIDTH}} {status}")

    # Tables are evidence whatever the status: a passing mutation row that
    # omits its table is incomplete, so they print on PASS too.
    for result in results:
        if result.table:
            print()
            for line in result.table:
                print(line)

    failures = [result for result in results if not result.passed]
    # A passing check that carries notes is a check that passed *because* a
    # waiver was granted. Those notes were previously dropped here - only
    # failures printed theirs - so a waived run rendered identically to a run
    # that never needed a waiver, and AGENTS.md's rule that an unsanctioned
    # waiver ACK is an automatic reject had nothing to detect. Printing them
    # puts every consumed waiver in the pasted block, where the coordinator's
    # read of the block sees it.
    acknowledged = [r for r in results if r.passed and r.notes]
    advised = [r for r in results if r.advisories]
    if failures or acknowledged or advised:
        print()
        for result in failures:
            for note in result.notes:
                print(f"FAIL {result.label}: {note}")
        for result in acknowledged:
            for note in result.notes:
                print(f"ACK  {result.label}: {note}")
        for result in advised:
            for advisory in result.advisories:
                print(f"NOTE {result.label}: {advisory}")

    if args.json:
        payload = {
            "gate": {
                "script_hash": hashes["gate"],
                "mutation_script_hash": hashes["mut"],
                "trace_script_hash": hashes["trace"],
                "head": head_sha,
                "dirty": dirty,
                "base_ref": args.base,
                "merge_base": base_sha,
                "files_in_diff": diff_files,
                "web_only": web_only,
                "env": env,
                "fenced": fences,
                "expect_gate_edit": args.expect_gate_edit,
                "expect_no_new_tests": args.expect_no_new_tests,
                "expect_test_shrink": args.expect_test_shrink,
                "expect_no_mutations": args.expect_no_mutations,
                "expect_heap_growth": args.expect_heap_growth,
                "mutations": mutations,
                "production_files": production,
                "stage_seconds": stage_seconds,
            },
            "checks": [
                {
                    "label": result.label,
                    "detail": result.detail,
                    "passed": result.passed,
                    "skipped": result.skipped,
                    "notes": result.notes,
                    "table": result.table,
                    "advisories": result.advisories,
                }
                for result in results
            ],
            "ok": not failures,
        }
        Path(args.json).write_text(json.dumps(payload, indent=2) + "\n")

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
