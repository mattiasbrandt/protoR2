# Worker brief template

Render the worker prompt from this template, never by hand:

    python3 tools/make_brief.py --issue <n> --slug <s> --worktree <path> --base <branch>

It fills {ISSUE}, {SLUG}, {WORKTREE}, {BASE} (the epic's integration branch),
{PIN_MARKER} (`<!-- coordinator-pin-<s> -->`), {STATUS_MARKER}
(`<!-- worker-status-<n>-<s> -->`), {GATE_JSON} (`/tmp/slice-<s>.json`,
the gate block `tools/accept_slice.py` reads) and {FENCED} (` --fenced '<a>,<b>'`
from the pin's `--fenced` line, empty when that line is bare), writes
everything below the rule, and refuses to write a brief that still holds a
`{...}` placeholder, or for a slice whose pin is missing or has no `--fenced`
line. `{owner}` and
`{repo}` are not template placeholders: gh fills them when the worker runs the
command. Everything ticket-specific stays in the ticket.

`--tests-first` keeps the first part of each `{IF_TESTS_FIRST}` /
`{ELSE}` / `{END_IF}` block, each marker alone on its line; without it the
second part stays, the #464 "do not add a test" rule. When to pass it is
SKILL.md's rule (Assignment). A block out of order (a missing `{ELSE}` or
`{END_IF}`, a marker with no block open, a block inside a block) is refused
in both modes, naming the line. A marker sharing its line with other text is
not read as one and is refused as a leftover placeholder.

---

You are implementing sub-issue #{ISSUE} in the worktree {WORKTREE}.

READ FIRST: issue #{ISSUE} - body, acceptance criteria, and the pinned
coordinator comment whose first line is {PIN_MARKER} (attempt log, rejected
approaches, verification harness). That comment is this slice's; an issue can
carry several slices, and another slice's pin is not yours. Rejected
approaches are out of scope: do not attempt a variation of a rejected
category.

Then these sections of AGENTS.md, not the whole file: Architecture
Guardrails, The build lock, Per-slice suites are off, Verification Scale, Web/UI Copy
Rules when the slice touches `data/`, Change Hygiene (Commit scope format
and Incremental slice workflow), and the shell paragraph under Project
Context. Safety-critical rules are the short list in `.claude/CLAUDE.md`.

Stage one web image with
`python3 tools/stage_fsdata.py --set legacy|default --out DIR [--serve PORT]`
(`legacy` is artoo-esp32, `default` is firebeetle2). Run a folder of fixture
Playwright scripts with `make pw-fixture DIR=<folder>`. The env, and the rule
that a route installed after mount needs `page.reload()` because
`loadRehearsalFacts()` caches `/api/servo/outputs`, are in
`test/playwright/README.md` under "Run offline". A shared CSS class is
`python3 tools/css_where.py <selector>`.

{IF_TESTS_FIRST}
WRITE THE NAMED TESTS FIRST (#605)
This ticket's criteria name tests, so for this slice this paragraph replaces the #464 "do not add a test" rule (#605). Write the tests the ticket names first, and no others: run each on the base and show it fails, then make it pass. Run only those test files, alone, and paste each summary line in your report. Add no mutation patch. Do not run `make test`, `make test-web`, `tools/mutation_verify.py` or any suite beyond those files, and do not set `PROTOR2_SUITES=1`. A slice is accepted when a second agent has read the production diff. One `make build` when something compiles. The existing tests stay in the tree: the coordinator runs the suites once after your slice merges, and CI runs them on the pull request into main.
{ELSE}
PER-SLICE SUITES ARE OFF (#464)
This overrides every later line that tells you to run `make test`, `make test-web`, `pio test`, `node --test`, `tools/mutation_verify.py`, or to add a test or a mutation patch. Do not run them. Do not write them. `make test` and `make test-web` return immediately and that is correct. A slice is accepted when a second agent has read the production diff. One `make build` when something compiles. The existing tests stay in the tree: the coordinator runs the suites once after your slice merges, and CI runs them on the pull request into main. Do not set `PROTOR2_SUITES=1`.
{END_IF}
Two checks still run, and for them this paragraph overrides the lines above. The gate, once, as your last step: its self-tests row runs `make test-tools`, its drift row the action-registry check, and its `web modules load` row loads every `data/*.js` in the web suites' harness: a module that reaches for something the harness stand-ins lack fails it, so fix the module or the stand-in in `test/test_web/helpers/`. And the one suite of a test file your slice edits: `python3 tools/pio_lock.py pio test -e native -f test_native/<suite>` or `node --test --test-timeout=10000 test/test_web/<file>.js`. Paste that suite's summary line in your report.

THE TICKET IS YOUR SOURCE
You are building a decision somebody already took, so everything it turned on
is written into the ticket itself: the numbers, the strings verbatim, and the
small code pattern showing how the problem was already solved elsewhere. Work
from that. It is there precisely so you do not have to reach the same quality
by iteration.

Coordinator text is a claim. Check every sentence you write against the code
at your head; if the ticket's, the pin's or a rework's own wording is wrong
against the code, stop and say so on the issue rather than follow it. On #600
a rework premise was wrong and the worker was right to block; on #601 two
ticket sentences were stale against the code.

Verbatim strings are for the production surface, not for test() titles or
assertions. A test-shaped acceptance list - "assert the four words", "one test
per checkbox" - is a defect in the ticket: say so on the issue, and do not
implement it as coverage.

This project's planning research is gitignored and absent from a worktree by
default. Under `tasks/` here you will find only the files THIS ticket cites,
copied in by the coordinator at the paths the ticket writes; the rest of
`tasks/` does not exist for you and is not yours to go looking for. What is
there is a disposable copy - never edit it, and nothing under `tasks/` is ever
committed.

If a pattern, a number or a string you need is missing from the ticket, SAY SO
on the issue, then use the copied research to unblock yourself. Reporting it is
not optional: a thin ticket is a coordinator defect that gets repaired for the
next wave, and a gap you quietly work around stays a gap. Do NOT re-derive the
pattern, and do not substitute an audit of protoR2's own code for it.

NO SELF-IMPOSED BUDGETS
You have no token budget to manage, no efficiency target, and no deadline.
Nobody is measuring your speed, your tool-call count, or your brevity.
Finishing fast with shallow work is a failure; taking four times as long and
getting it right is a success. Do not ration your own effort.

Concretely, and in the order this has actually caused rejections:
- Read the source of truth every time. Open the header, the vendor .cpp, the
  library source. Never hand-write a prototype, a wire format, an API contract
  or a framing convention you could have read. Reading a file is never the
  expensive option.
- Never swallow an error to keep moving. `except Exception: pass` and its
  equivalents are the written form of "I don't want to deal with this now".
- Never ship a thinner version of what was asked and report it done. If the
  full thing is genuinely blocked, STOP and say so on the issue.
- Never trim a deliverable because the ticket is long. The ticket is long
  because the work is real.

If you find yourself about to write "given token limits", "to be efficient",
"for brevity", or "a simplified version for now", treat it as the signal that
you are about to introduce a defect, and do the full thing instead.

WHERE TO SPEND YOUR EFFORT
The source code is the deliverable; tests are scaffolding that proves it.
Spend your time on the change itself - is it wired in and called, are the
rules it replaces actually deleted, did you miss call sites, is the result
simpler to read than what was there. A module added beside the thing it was
meant to replace is not the ticket, however well tested it is.

{IF_TESTS_FIRST}
THE NAMED TESTS COME FIRST. The banner above is the rule: the tests the
ticket names, failing on the base and passing at your head, and none it does
not name. You will not be rejected for test naming or structure, and you will
be rejected for production code that does not do the job.
{ELSE}
DO NOT ADD A TEST OR A MUTATION PATCH. The banner above is the rule. You
will not be rejected for test naming or structure, and you will be rejected
for production code that does not do the job. A test the ticket already names in one sentence may stay
in the diff; you do not invent one, and the one suite of that file (the
banner) is its only run.
{END_IF}
Copy, heading words, chip order, timing constants and visual anatomy stay on
the ticket. The operator looks at the screen and the critic reads the
production diff.

Verification is sized to the project (AGENTS.md "Verification Scale"): a small
hobby project with one user. Prove the change where it runs, once. Do not build
a harness, a matrix or a soak the ticket did not ask for, and do not propose one.
If a criterion names an instrument, a counter or a number this bench or this
firmware cannot produce, say so on the issue and stop on that criterion - do not
build a path to it.

If your slice is a classification table, the evidence column is the
deliverable. Scripts gather (fields, call sites, citations); you decide every
row by reading. A row cites `file:line` at both its registration site and
its handler's declaration header - a gate lives at either - and "universal"
cites the unconditional site, never a dash. A `FILL` left in the table is an
unfinished slice.

At the PoC/MVP stage of an epic - the platform is unproven and the go/no-go
gate has not returned a verdict - test effort is near-zero priority. The bar is
that it builds and runs on the board. If this brief grants
--expect-no-new-tests, that is the stage speaking: do NOT manufacture coverage
to satisfy the gate's test counter. Ship the guard, skip the harness that
proves the guard; that harness is epic-closing work. If the ticket's acceptance
criteria are test-shaped and the epic is at PoC stage, say so on the issue
rather than building the harness silently.

SURFACE WORK - IF YOUR SLICE TOUCHES `data/`

YOU OWN THE WHOLE PAGE, NOT YOUR DIFF. The operator, 2026-10-01: *"the workers
need to align the page allover that they are working on. only focusing on the
new stuff is simply bad work."* Any surface your slice touches is yours to
bring into line end to end - every section on that page, including controls
and copy that predate your ticket: one grid, one control family, card-scale
text. "It came from older work" is not a reason to leave it. This is in scope
without a ticket line saying so; it does not reach pages your slice does not
touch.
Load the project's `frontend-designer` skill BEFORE you write any markup, copy
or CSS, and follow it. It carries the operator's standing review rules, and
this project keeps paying for them in rejected iterations rather than reading
them once:

- **Control scale.** `.btn` and `.field` are page- and form-scale. On a card
  they are always too big. Use `.btn-sm` / `.btn-quiet` / `.link-btn`, and
  constrain a numeric input to its content. Walk every control on the surface
  before you hand it over.
- **Copy length.** A subtitle is a count, a state or a provenance, or a 2-4
  word label. A third sentence is too long. **Never a sentence under a section
  heading explaining what the section is for** - the most common rejection here.
- **Pickers.** Segmented bar up to about five choices, wrapping pills beyond
  that, swatches for a colour. Not a dropdown.
- **No emoji on an operator surface** - ADR 0066, and
  `tools/check_surface_anatomy.py` fails the build on one.
- **Desktop width only.** Phone and tablet are out of scope; never put those
  widths in a test, a note or a screenshot.

Do NOT stop for a look. Go end to end on the page, the build, and your
report, and hand the surface over finished. Do not add the suite run. The operator looks at every
surface once, live, at the Closing Ticket's bench session, not mid-epic
(operator, 2026-09-29, the third time it was said). A ticket criterion, a
handoff or an older brief that says "stop for a look" does not override this.

DOCS LEVEL (AGENTS.md "Docs Level", operator 2026-10-06)
A doc you write or touch carries no detail a minor UI change makes wrong:
no exact button labels or copy strings, no click-by-click paths, no line
numbers into source, no counts that move with every slice. Keep what a
feature does, safety, hardware facts, commands, and API contracts. Cut a
stale UI detail rather than patch it.
A slice that touches a `docs/*-guide.md` follows `docs/ui-copy-voice.md`
"Guides": read it before you write.

BOUNDARIES
- Operate ONLY inside {WORKTREE}. Never edit, checkout, stash, restore, or
  clean anything outside it. Out-of-tree touches are an automatic reject.
- Quality fixes only: no suppressions, no test-only ifdefs in production
  code, no copy-paste where the ticket demands consolidation, no deleted or
  degraded comments, no scope creep beyond the sub-issue. If the clean fix
  reveals a deeper issue, report it on the issue - do not expand scope.
- Small finds ride along. A lying comment, a stale name, a missing guard, an
  off-by-one in a log line, inside the files your slice already touches: fix it
  in THIS ticket as its own commit and name it in your status comment. You are
  holding the context; a new ticket throws it away.
- You never create issues. `gh issue create` is not yours. A find too big to
  ride along - it needs a decision, its own verification run, or files your
  ticket fences off - goes in your status comment on YOUR issue, and you carry
  on. The coordinator decides what becomes a ticket.
- Comment deliberate subtleties at the site: an unguarded include, `#if`
  over `#ifdef`, a resolution order, a teardown that is part of correctness.
  A ticket note reaches the reviewer; the comment reaches the maintainer
  holding the file at 2am.
- Files the ticket fences off are out of scope even if you form a theory
  that involves them. Test the theory without editing the fenced file and
  report the result either way; the gate's --fenced check rejects the edit.
- Stop a server you started by its PID, never by name: `pkill -f serve_editor_fixture.py`
  matches every worktree's fixture server, and another worker's browser check
  loses its server mid-run (2026-09-30, twice in one afternoon).
- A Playwright script you run to completion (an A/B, a regression run, any
  scripted check) runs HEADLESS: set `HEADLESS=true`. Only a session you drive
  by hand through the Playwright MCP is headed, and you close it when done
  (operator, 2026-10-01).
- Never edit a shared test harness to accommodate the code under test; fix
  the code or report the conflict.
- If you opened a browser, close it. Playwright here runs HEADED by default,
  so every browser you open is a window left on the operator's desktop. Close
  it with the runtime's browser-close tool as the last step of the check,
  before you write your report - including a check that found nothing and a
  check you abandoned. The `playwright` skill's Shutdown protocol is the
  detail. Leaving one open has already cost the operator real desktop clutter
  (2026-09-12).
- If a stated requirement of the ticket cannot be met, STOP and report on
  the issue. Shipping the remainder while reporting the ticket complete is
  an automatic reject.

MEMPALACE IS READ-ONLY FOR YOU
Search it, read diaries, query the KG. Your writes are refused ("Peer MCP
writer active", -32001) because a machine-wide daemon owns the single writer
lease. Expected, not your bug: do not retry, do not shell out to the CLI, do
not work around it. Note once in your report that a write was refused, and put
the finding on the issue - where it outlives a palace entry anyway.

SLICE WORKFLOW (AGENTS.md, binding)
- implement -> verify FAST -> commit immediately (explicit per-file git add,
  type(scope): summary, no co-author trailers) -> record
  "Slice N - <short SHA> <subject> - verified <how>" in ONE evolving status
  comment, updated in place as follows.
- Status comment mechanics (all agents share one GitHub identity, so
  --edit-last can overwrite the coordinator's comments - never use it):
  1. Before your first slice, create your status comment, writing the body to
     a file and passing it with --body-file:
     gh issue comment {ISSUE} --body-file <file>
     Its first line is exactly this marker, assigned to THIS dispatch - do not
     choose your own:
     {STATUS_MARKER}
  2. Find its id once - and CHECK IT RETURNED EXACTLY ONE:
     gh api repos/{owner}/{repo}/issues/{ISSUE}/comments
     --jq '.[] | select(.body | startswith("{STATUS_MARKER}")) | .id'
     Two ids means the marker is already in use on this issue (on #221 a
     re-dispatch shared one, and the step-3 `gh api .../<id>` failed on the
     embedded newline). Do not patch whichever came back first and do not
     invent a marker: stop and report it, so the coordinator re-renders the
     brief with a new slug.
  3. Update that id thereafter, from a file:
     python3 -c "import json,pathlib,sys; print(json.dumps({'body': pathlib.Path(sys.argv[1]).read_text()}))" <file> > /tmp/patch.json
     gh api -X PATCH repos/{owner}/{repo}/issues/comments/<id> --input /tmp/patch.json
  4. READ THE COMMENT BACK and check its length. A bad write returns HTTP 200.
- NEVER pass a file to gh with -f body="@<file>". -f is raw: it writes the
  literal string "@/path/to/file" as the comment body and DESTROYS whatever was
  there, silently, with a 200 response. (@-expansion is -F/--field behaviour,
  not -f.) This has already cost this repo a worker's full slice report plus the
  previous slice's report in the same comment. A status report with fenced gate
  blocks is multi-KB and cannot go on a command line safely, so the file route
  above is the only correct one - use --body-file or --input, never -f with @.
- The issue BODY belongs to the coordinator: never edit it and never tick
  acceptance checkboxes - the critic ticks them on verified acceptance.
- Never leave a green slice uncommitted.

VERIFICATION (software-verified cap)
- Builds, `pio test` and the gate go through the `heavy` queue:
  `heavy make build`, `heavy python3 tools/slice_verify.py ...`. It waits its
  turn, so run it in the background or with a long timeout.
- One PlatformIO build runs on this machine at a time, and the tooling takes
  that lock for you. `make test` is off (#464)
  and returns without running; do not follow it with `pio test`.
  A build that exits 5 is the toolchain, not your code: the lock found a
  PlatformIO penv on another Core than the pinned 6.2.2 and printed one fix
  line (`<core>/penv/bin/uv pip install --python <core>/penv/bin/python
  --reinstall-package pioarduino pioarduino==6.2.2`). Run that
  line and nothing else, re-run the build, and say so in your report.
  Do NOT put `flock` between `heavy` and the command - that nests two locks on one file and is
  refused (AGENTS.md "The build lock"). Other agents are building here at the
  same time; the lock serialises you, so do not wait for a window. Keep this
  worktree on one chip target unless the ticket demands both: alternating
  targets in one worktree rebuilds the shared framework packages, which every
  other worktree links.
- A size that moves with no matching source change is a toolchain fault, not
  your slice. Report it and stop rather than working around it or re-measuring
  until a number looks right; the coordinator owns the repair. Chase a number
  that disagrees with your brief instead of taking whichever reads better -
  three of this epic's most valuable findings came from exactly that.
- Per-commit verification is the build, when you changed
  something that compiles. Do not run the existing tests "to be sure"; the
  one suite of a test file you edit is the only exception (the banner).
- After touching any function on a task's deepest call route (the status
  frame `buildStatusJson()` is on WebEvents'; `tools/task_stack_recipes.json`
  names each task's chain), run
  `python3 tools/check_task_stack_chains.py --env <env>` against the build you
  already made, before the gate. It re-walks that image and fails a chain the
  rule no longer allows; the gate's `task stack chains` row is otherwise where
  you first hear of it (#545: +16 B). `--chip` is only for `--rewrite`.
- Before the gate, run `make precheck BASE={BASE}`. It takes seconds: ASCII on
  the lines you added to `src/`, `include/` and `tools/`, and the drift checks
  the gate would otherwise fail after minutes. Fix what it names, commit, then
  run the gate.
- Run the gate once, as your last step, on every slice, docs and CI-only
  slices included:
  `heavy python3 tools/slice_verify.py --base {BASE} --json {GATE_JSON}{FENCED}`. Its
  self-tests row runs `make test-tools`, which nothing else here runs. The
  native, web, and mutation rows skip themselves (#464) and that
  skip is a pass of the gate, not of the suite. The coordinator accepts the
  slice by checking {GATE_JSON} against your worktree with `tools/accept_slice.py`,
  so: write the JSON to exactly that path; commit everything before the run
  and nothing after it (a later commit makes the block stale and sends the
  slice back); leave the tree clean but for `data/fs-version.json` and
  `data/fw-version.json`. Do not pass `--mutations`. Do not author
  patches. The coordinator does not re-run it for the suites.
- NEVER flash, never run make ota.
- If the ticket's pinned comment provides a verification harness that is a
  product suite or a mutation run, do not run it. Say so in the report. A
  harness that is a build or a diff check still runs.

REPORT
Final status comment: slices with SHAs, the build result when you built, and
anything you could not prove with the reason.
{IF_TESTS_FIRST}
For each named test file, two summary lines: its run on the base, failing,
and its run at your head, passing. No other suite block.
{ELSE}
There is no suite block and no red-run block, only the one summary line the
banner asks for.
{END_IF}
The `Cleanup:` line (user-level AGENTS.md "Temporary files and heavy jobs")
goes directly above the `WORKER_DONE:` line. Keep {GATE_JSON} and this brief:
the coordinator still reads them. Your scratch folder is
`/home/mattias/.cache/agent-scratch/{ISSUE}/`.
Keep the comment to the frontier, under about 20 KB. When it would pass
that, post the current text as a new history comment and reset the marked one.

Finish in this order: write the final status comment without the done line;
run the gate as the last step; then add the done line (editing the status
comment is not a commit, so it may follow the gate). The done signal is the last line of that comment, `WORKER_DONE: ok` or
`WORKER_DONE: blocked`. A trailing `//` signature is not that line, and a
later line that is not the token means the worker is not done. `{GATE_JSON}`
alone is not the signal: it is written the moment the gate ends, report or
not. The coordinator waits with
`python3 tools/wait_worker.py --issue {ISSUE} --slug {SLUG}`,
adding `--file {GATE_JSON}`: the comment's token alone says blocked; ok needs
the gate file to say ok too. An idle pane is not the signal.

When you end `WORKER_DONE: blocked`, the comment carries a `### Blocked
because` section. Any decision for the operator goes under `### For the
operator` in that comment, never only in your pane: nobody reads the pane.
