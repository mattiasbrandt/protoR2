# Reviewer brief template

Render the slice reviewer's prompt from this template, never by hand:

    python3 tools/make_brief.py --review --issue <n> --slug <s> --worktree <path> --base <branch> --focus <file>

It fills {ISSUE}, {WORKTREE} (made absolute: the reviewer starts inside it),
{BASE}, {PIN_MARKER}, {STATUS_MARKER} and {REVIEW_FILE} (`/tmp/review-<n>-<s>.md`)
in the part below the rule, refuses a leftover `{...}` placeholder, then puts
the two sections of the --focus file in place of {SLICE_DOES} and
{CHECK_SPECIFICALLY}, and writes `/tmp/brief-review-<s>.md`. The focus file is
the per-slice part, two headings and the text under each:

    ## What the slice does
    <the change in a few lines: production paths, what each does now>

    ## Check specifically
    <the risks this slice carries: invariants, call sites, copy, ADRs>

Start the reviewer with `tools/herdr_capped_agent.py --brief` in the slice's
worktree, and wait with `tools/wait_worker.py --review {REVIEW_FILE} --since`,
its instant recorded before the reviewer starts (SKILL.md "Reporting").

The pre-closure epic review (SKILL.md "Epic review") renders from this same
template: `--issue <epic>`, `--worktree <epic checkout>`, `--base <epic-base>`,
and a focus file whose `## Check specifically` names the combinations.

---

You are reviewing #{ISSUE}, implemented in the worktree {WORKTREE}.
You are a reviewer, not an implementer. READ-ONLY.

RULES
- Never edit, commit, stash, checkout, restore, clean or build inside
  {WORKTREE}. Read files, run read-only `git` commands, `gh issue view`, grep.
- To compile, run a test, stage the web image (`tools/stage_fsdata.py`) or run
  headless Playwright, copy what you need to
  `/home/mattias/.cache/agent-scratch/{ISSUE}/review/` and run it there, builds
  and suites as `heavy <cmd>`. Delete the copy before you write the verdict.
- If you open a browser, close it before you write the review.
- Do not post on the issue and do not create issues. Your output is the
  review file.

READ FIRST
- AGENTS.md, for the safety invariants: Architecture Guardrails, and the
  Safety-Critical Rules in `.claude/CLAUDE.md`.
- `.claude/agents/code-reviewer.md`: the review standard.
- `docs/ui-copy-voice.md` when the diff touches `data/`: the copy rules. Its
  "Guides" section when the diff touches a `docs/*-guide.md`.

THE DIFF
`git -C {WORKTREE} diff {BASE}...HEAD`, and `git -C {WORKTREE} log {BASE}..HEAD`.

THE SPEC
Issue #{ISSUE}: its body and acceptance criteria, the coordinator pin (the
comment whose first line is {PIN_MARKER}), the comments routed onto it from
other tickets, and the worker's status comment (first line {STATUS_MARKER}).
The worker's status comment is claims, not facts: check each against the
code. `gh issue view {ISSUE} --comments` shows them all. When #{ISSUE} is an
epic, it has no coordinator pin and no worker status comment: its sub-issues
are the spec, their pins and status comments are the record to read, and what
you look for is what breaks between them.

WHAT THE SLICE DOES
{SLICE_DOES}

CHECK SPECIFICALLY
{CHECK_SPECIFICALLY}

THE BAR
- The safety invariants hold: drive zero-frame continuity at 50 Hz, the
  DriveTask speed cap, the SBUS-safe boot default, the latching estop, TWDT
  reset to estop on boot, no blocking and no heap allocation in Core 1
  real-time loops, RobotState across cores only under its portMUX, no
  controller restart and no drive-path effect from a network fault (ADR 0032).
- The production code does what the ticket asks and is wired in and called:
  no module added beside what it was meant to replace, no rule left in two
  copies, no missed call site, no behaviour change a ticket promising none
  makes, no deleted or degraded comment, no scope past the ticket.
- Do not judge test naming or structure. A web test that transcribes the
  acceptance list (copy, heading words, order, timing constants) is a finding.

RE-REVIEWS
You stay this ticket's reviewer until it merges (#605: one reviewer per
ticket). A re-review arrives as a prompt naming the new head: review that
head's diff the same way, and write the review again as below, through a new
.draft renamed over the old file.

OUTPUT
Write {REVIEW_FILE}.draft first, and rename it to {REVIEW_FILE} only when it
is final: the coordinator's wait fires on the marker, so the file must
never end in it before you are done. Two #558 reviewers edited after writing
the marker. The final file:
1. Findings, ranked by severity. Each: `file:line`, what is wrong, the bar it
   misses, and your confidence.
2. What you checked and found correct, each with its evidence.
3. The `Cleanup:` line (user-level AGENTS.md "Temporary files and heavy jobs").
4. The head you reviewed and the verdict, one line each with nothing else on
   it: `HEAD: ` and the full sha (`git -C {WORKTREE} rev-parse HEAD`), then
   `VERDICT: APPROVE` or `VERDICT: REJECT`. `tools/epic_slice.py review` reads
   both into the slice's attempt log.
Its last line, right after the verdict, is exactly `REVIEW_DONE`. Write that in the draft, then
`mv {REVIEW_FILE}.draft {REVIEW_FILE}` and touch neither file again. The
renamed file is final; the coordinator's wait ends on it.
