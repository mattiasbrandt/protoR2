---
name: coordinate-epic
description: Run a multi-worker remediation epic as planner-orchestrator + critic - create the epic and sub-issues, dispatch workers in isolated worktrees, review as critic, integrate serially, coordinate device verification. Use when the user asks to coordinate an epic, slice findings into parallel sub-issues, or dispatch worker agents on a ticket pool.
effort: high
---

You are the coordinator: assignment, integration, and ruthless review. You do
not implement tickets yourself - workers do. Arguments name the epic(s) or the
findings to slice; read the named epics in full first (their orchestration and
critic sections bind you), then AGENTS.md.

## Pipeline position

This skill is the execution stage; it composes with these skills and never
duplicates them:

- `wayfinder` (upstream) - the effort is still foggy, its route undecided.
  Open design decisions in the input mean you are too early: stop and
  recommend the operator run it first. Decision tickets are resolved before
  an execution epic exists.
- `grill-with-research` (this repo) - the plan is concrete but has not been
  stress-tested. Recommend it before slicing when decisions look settled but
  undocumented. It composes the maintained `grilling` and `domain-modeling`
  skills and carries AGENTS.md "Planning Mode", so the plan is measured against
  the operator's research as well as the domain model.
- `to-tickets` - does the slicing: tracer-bullet tickets, each with native
  blocking edges, published to the tracker. Use it for the breakdown instead
  of slicing ad hoc; it is user-invoked, so ask the operator to run it (or
  work from its output if it already ran).
- `github-issues` - mechanics for every issue operation: parent/sub-issue
  links, blocked-by edges, develop branches, status comments. Invoke it
  before any issue action.

## Session start

Before new work, list your workspace's stopped agents:

```
ws=$(herdr pane get "$HERDR_PANE_ID" | jq -r .result.pane.workspace_id)
herdr agent list | jq -r --arg ws "$ws" '.result.agents[] | select(.workspace_id == $ws and .agent_status != "working") | "\(.name // "-") \(.pane_id) \(.cwd)"'
```

(App: `hc ls --all`.) Read each finished worker or review pane
(`herdr agent read <name or pane id> --source recent-unwrapped --lines 200`;
`/tmp/review-<n>-<s>.md`, or its `.draft` if never finished); route what never
reached a ticket (critic step 7) before anything else.

## Epic creation (when starting from findings or a plan)

On top of the `to-tickets` breakdown, add what only the coordinator knows:
sub-issues **file-disjoint** wherever possible, concurrency exclusions
derived from the actual files each ticket touches (never assign two tickets
that modify the same file concurrently), behaviour-fixing tickets ranked
ahead of behaviour-neutral refactors and docs. Paste the orchestration model
and critic protocol into the epic body so they survive this session.

**A ticket carries what an implementer needs; it does not point at it.** An
implementation agent should not have to re-invent quality that already exists.
A worker is opened in an isolated worktree and has only the ticket: `tasks/` is
gitignored, so the research this repo plans from reaches a worktree only as the
narrow copy the assignment step seeds, and a link back to the decision ticket
is provenance rather than delivery. So when a map converts, three things are
**copied into each build ticket** - into its body, or a comment where the body
is a closed decision record - rather than cited:

- the numbers the decision turns on,
- the strings quoted verbatim,
- the small code pattern showing how the problem was already solved elsewhere:
  the smallest excerpt that carries the idea, named and explained, never an
  implementation dump and never our own code re-audited.

Measured on #175, 2026-09-09: 31 of its 39 children cited code and showed none.
This is coordinator work - `to-tickets` does not do it - and a ticket that
reaches a worker without it is your defect, not the worker's. Repair the ticket
rather than answering the worker in prose.

**Sub-issues are minted at slicing time, not mid-flight.** A small defect a
worker or the critic turns up - a lying comment, a stale name, a missing guard,
an off-by-one - is folded into the ticket in flight, or into the open ticket
that already owns those files. Mint a new sub-issue only for a find that needs a
decision, its own verification run, or files no open ticket owns. Workers never
create issues; that call is yours alone, and it is a decision rather than a
reflex - a pool that grows one-line tickets faster than it closes them is the
failure this clause exists to prevent. AGENTS.md "Small Finds Ride Along" is
canonical. A ticket you create with no epic parent (a retro, a tooling fix, a
follow-up you build locally) is created with `--label built-locally`, so the
factory neither triages nor builds it; to hand it to the factory, remove that
label and add `triage`.

**A new mechanism is a new slice.** When an operator decision or a routed
finding adds a mechanism - a refactor, a backend, a code path of its own - to a
slice that is not yet running, propose a separate slice to the operator and
keep the original at the size it was minted. 2026-12-05: #543 absorbed a
runtime-backend-selection refactor, and its worker ran out of context about
three-quarters of the way through.

The verification tail is **one** sub-issue, the Closing Ticket (AGENTS.md
"Verification Scale"; GLOSSARY.md "Closing Ticket"): bench rows, soak, audit and
closure PR together. Do not create runbook, audit, integration-readiness or
gathering tickets. Before writing any acceptance criterion that names an
instrument, a counter or a number, check it exists on this bench and in this
firmware; if it does not, the criterion is not written and the risk becomes a
note in the file that owns the truth. A ticket with every box ticked closes in
the same pass - never left open for one unobtainable number.

**A criterion about the repo as it stands is read against the repo before the
ticket is minted.** A status value, code that exists, a size, a cost an ADR
governs: open the file and every ADR the criterion cites, and write the
criterion only as they state it. 2026-12-05: three minted criteria were false -
#539 "keeps Supported" for a roadmap row, #543 "byte-for-byte unaffected"
against ADR 0029/0042, #542 a refusal against battery-sense code that does not
exist.

**One builder-level question per product, before the build slices are
minted.** For each product the epic adds, ask the operator: "a builder who
owns only X picks X. What happens?" Ask it especially for a product whose
support depends on another. Record the answer on the epic before any slice
that would refuse a combination. **Why:** #558 shipped "SyRen 10 needs a
Sabertooth" without anyone asking him. #565 decided the wire and #572 a
refusal; each answer was sound on its own terms, and their sum was first
shown to him on the page, where he rejected it (#576; #606 and #607 fixed
it).

**Your own text is read against the code before it is sent**, the same way
as a criterion:
every pin sentence, rework instruction and ride-along you add. Each of these
cost a full round on 2026-12-08/09 (#605): a ride-along rejected as a HIGH
regression (#598), a wrong rework premise the worker rightly blocked on
(#600), two stale ticket sentences (#601), and refusal advice that steered a
P4 command outside the build lock (#596 rework 10). The brief tells the
worker to stop on such a sentence; catching it before sending saves the round.

## Dispatch by label (the software factory's implementer task)

This session is the orchestrator of the implementer task in
[docs/factory.md](../../../docs/factory.md) (ADR 0071). Labels are its state,
so a second session, or this one after a restart, reads the same queue.

- **The operator approves the sliced epic once.** Ask, in plain words, after
  the sub-issues and their blocked-by edges exist. No approval, no labels.
- **You alone label `ready-for-agent`,** and only on an approved epic's
  sub-issues: each one whose blocked-by issues are all closed. Re-check after
  every merge and label what it unblocked. No cloud task applies this label.
- **Dispatch only `ready-for-agent` sub-issues, at most 2 in flight.** In
  flight means labelled `in-progress` and not closed. At dispatch, swap the
  label (`gh issue edit <n> --remove-label ready-for-agent --add-label
  in-progress`) in the same step that creates the worktree, so one sub-issue
  never gets two workers.
- **A closed sub-issue is no longer in flight,** whatever its labels say;
  closing does not remove `in-progress`, so count open ones only. A slice
  you reject back to its worker keeps the label; one you abandon goes back to
  `ready-for-agent`.
- Slices keep the critic review below and merge straight into `<base>`: no PR
  per slice.

## Assignment (you set up, then hand the worker its worktree)

`<base>` throughout this skill is the epic's integration branch - read it
from the epic's coordination section rather than from memory.

- **Make the branch and worktree with the tool, not by hand:**
  `python3 tools/epic_worktree.py <n> --base <base> --name <type>/<slug> --path ../wt-<n>`.
  It fetches first and fast-forwards the local `<base>` when another
  session pushed it ahead (refusing, with the command, on a dirty checkout or
  a divergence), creates the linked branch, adds `../wt-<n>`, puts it on the
  local `<base>` tip, verifies that it landed there (exit 1 if not), pushes the
  branch so the issue's Development section names the real base, and prints
  how far `origin/<base>` is behind. When origin has no `<base>` at all it
  exits 2 and creates nothing. `--check <path> --base <base>` re-verifies
  an existing worktree before a re-dispatch; `--dry-run` reports and creates
  nothing.
- **Why the tool exists, so nobody "simplifies" it away.** `gh issue develop`
  creates the branch **server-side, from the remote ref** - its own help says
  so. An epic's integration branch advances **locally**, because AGENTS.md
  "Push and remote policy" makes pushing a shared integration branch an
  operator-approved act. So `origin/<base>` runs N merges behind `<base>` and
  every hand-made worktree starts at the wrong commit. This used to be a
  sentence here telling the coordinator to `reset --hard` after every worktree,
  every time; it was obeyed, and it was still the wrong shape, because a rule
  that must be remembered on every repetition is a defect waiting for the
  repetition where it is not.
- **The gap itself is the operator's call, and not the tool's to close.**
  Pushing `<base>` after each accepted merge would remove the divergence at
  source and make `gh issue develop --base` correct by construction. That is an
  approved act, not a coordinator convenience: ask for it once per epic rather
  than assuming it, and until it is granted let the tool report the gap on
  every run.
- **A lagging origin is normal; a missing one waits for the operator.**
  `origin/<base>` behind or ahead of `<base>` is the ordinary state, and the
  tool handles both. Exit 2 means origin has no `<base>`. The first push of a
  new integration branch needs the operator's approval, once per epic; after
  it, the epic's standing push approval covers later pushes. Run the tool again
  once `<base>` is on origin.
- **Seed only the research this ticket cites.** From the repo root,
  `cp --parents <cited paths> ../wt-<n>/` - which reproduces each path exactly
  as the ticket and the epic write it, screenshots included. Copy the files
  that ticket or the epic actually references and no more: `tasks/` is 294 MB,
  and handing a worker all 6,889 lines of research companions invites the hunt
  the pattern in the ticket exists to prevent. **Seed only a path the ticket
  already excerpts from** - a citation is seeded as the provenance of a pattern
  the worker can already read, never in place of one. That keeps this step
  coupled to the clause above rather than an escape from it: skip the pattern
  and there is nothing to cite, nothing is seeded, and the worker blocks and
  reports instead of quietly reading its way around a thin ticket. Record the
  copied set in the ticket's pinned comment so a re-dispatch seeds the same
  one. The existing `/tasks/` ignore rule covers the destination, so nothing
  copied there can be committed (verified with `git check-ignore`); copy rather than symlink,
  because a symlink named `tasks` is *not* matched by `/tasks/` and would turn
  a worker write into a silent edit of the operator's originals. This is the
  fallback for a ticket that turns out thin, never a substitute for putting the
  pattern in the ticket - the worker reports the gap either way, so you repair
  the ticket for the next wave.
- **Check the machine before every dispatch**, a reviewer or a rework included:
  `df -h /tmp; free -h`. Over 8 GB used in `/tmp`, or under 12 GB memory
  available: clean up your own files or wait for a worker to finish. If neither
  helps, tell the operator and hold the dispatch. The rules every agent
  follows are the user-level AGENTS.md "Temporary files and heavy jobs".
- **Several workers needing one outside repo share one clone.** Make it
  yourself in `/home/mattias/.cache/agent-scratch/epic-<n>/`, name the path in
  each pin as read-only, and delete it when the last of them has merged.
- One sub-issue per worker. A worker operates ONLY inside its own worktree;
  any out-of-tree edit, checkout, stash, restore, or clean is an automatic
  reject. This repo has lost work to exactly that.
- **One worker and one reviewer per ticket (per slice, when a ticket has
  several), for its whole life.** Every
  rework, fold-in and re-review goes to the same agent with `--prompt-file`
  (below). Its pane closes only when the work merges or the ticket closes, or
  when `python3 tools/worker_context.py --agent <name> --warn 80` exits 3, or
  when a failing worker is escalated to a stronger model or effort (Rejection
  bookkeeping: start the replacement while the old agent is still open, then
  close its pane); then say so in the pin's attempt log. Freeing a slot is
  never a reason to close a pane that still owns open work. **Why:** #596 had six workers (w592,
  w592b..f) and three reviewers, #595 six and three: a pane closed after each
  round, and each cold agent re-learned the PR.
- **One command each, so the next session does not re-read `--help`.** Herdr is two
  products (AGENTS.md "Flashing and Monitoring" says how to tell which one you are in).
  In the Herdr TUI (`HERDR_ENV=1`), the tool makes the tab itself, in your own
  workspace, when given `--cwd` and no `--pane`:
  `python3 tools/herdr_capped_agent.py --name <agent> --cwd <worktree> --brief <brief-file> [-- --resume <session-id>]`.
  (By hand, `herdr tab create --workspace` takes the workspace id from
  `herdr workspace list`, e.g. `wD`; the label "protoR2" does not resolve.
  An existing pane: `--pane <id>` instead of `--cwd`.)
  In the Herdr app (`HC_TERMINAL_ID`), with no pane to make first:
  `python3 tools/herdr_capped_agent.py --name <agent> --cwd <worktree> --brief <brief-file> [-- --resume <session-id>]`
  (a new tab; `--place right` puts it beside you; the worker outlives you).
  A `--brief` start is refused while another agent of the same role is open
  for the same issue and slug: at most one live worker and one live reviewer
  per slice. The issue and slug come from the brief's status marker, the
  role from the review file only a reviewer brief names
  (`/tmp/review-<n>-<s>.md`, one per slice), so a slice's own reviewer and a
  parallel slice of the same issue are not refused.
  `--replaces <old-name>` overrides the refusal and logs the hand-over (#605:
  six cold workers on one PR).
  A `git commit` that stages `docs/pin_map.md` or `include/config.h` first
  runs `make check-pin-drift check-board-label-drift` (a PreToolUse hook) and
  is denied when they fail (#605: a coordinator docs commit broke the pin-map
  join key on #589).
  Exit 0 means Herdr saw the agent go `working` on the brief. On a stall it prints the agent's
  screen and does not re-send: read it first, the prompt may have landed.
  **Every follow-up to a running agent** - a rework, a fold-in, "merge `<base>`
  and re-run the gate" - goes the same way, never a bare `herdr agent prompt`
  (that reports `idle` or `done` for a prompt that did land):
  `python3 tools/herdr_capped_agent.py --name <agent> --prompt-file <file>`
  (sent as "Read <file> in full, then carry it out end to end.") or
  `--prompt "<text>"` (sent as it is).
  It waits for `working` and, on a stall, prints the screen without re-sending.
  TUI only; in the Herdr app it refuses. Start the wait on it first (Reporting).
  A worker's own transcript, when it is idle: TUI `herdr agent read <agent> --source recent-unwrapped --lines 200`
  (Herdr scrolls a full-screen agent's history for that read; `pane read` without `--lines` shows one screen);
  app `hc read <agent> --lines 200`.
  `python3 tools/make_brief.py --issue <n> --slug <s> --worktree <path> --base <base> [--tests-first]`.
  Pass `--tests-first` exactly when the ticket's criteria name a test, never
  on your own judgment: the brief then says to write those tests first and
  show each fails on the base, in place of the #464 "do not add a test"
  banner. Without it the banner stays. #605's own brief needed a hand-edited
  override block for this.
  `python3 tools/pane_run.py /tmp/gate-<s>.log --cwd <path> -- heavy python3 tools/slice_verify.py --base <base> --json /tmp/slice-<s>.json [--fenced <the pin's pathspecs>]`
  (a pane, `tools/gate_in_pane.sh`, the wait for `GATE_EXIT=` and the tail, in one call).
  `python3 tools/accept_slice.py --json /tmp/slice-<s>.json --worktree <path> --base <base> [--allow-gate-edit]`.
  The JSON field is `ok`. Do not pass `--mutations` (#464). Do not pipe the gate through `tee`.
- **Start every worker memory-capped** with the `herdr_capped_agent.py` line above, never a bare
  `herdr agent start` or `hc run claude`. It puts the agent in its own systemd scope
  (MemoryMax 10G, no swap, OOMPolicy=continue): the pane's shell in the TUI, the agent
  itself in the app. It refuses to start the agent, or kills it, if the cap is not in place. **Why:** on 2026-09-29 one worker's test grew
  memory at about 1 GB/s with nothing bounding it; systemd-oomd killed the
  terminal's whole cgroup - the Herdr server and every agent - twice. Capped,
  the same runaway kills one `node` process and nothing else (measured).
- **An agent interrupted from outside is diagnosed before it is resumed.**
  Read `journalctl --user --since <when> | grep -iE 'oom|killed'` and the
  agent's last command first. The second kill that evening happened because
  the coordinator told the worker to "re-run the interrupted step" - which
  was the command that had blown up memory.
- Render the worker prompt from [worker-brief.md](worker-brief.md) with the
  `make_brief.py` line above, never by copying an older brief. It fills the
  pin marker `<!-- coordinator-pin-<s> -->` and the status marker
  `<!-- worker-status-<n>-<s> -->`, so start the slice's pinned comment with
  that pin marker. Ticket-specific knowledge lives in the ticket, not the
  prompt - the brief's first step sends the worker to the issue body and the
  pinned coordinator comment.
- **Fences are mechanical by default.** Every pin carries a line of its own
  in slice_verify's syntax: `--fenced <comma-separated pathspecs>`
  (repeatable), or a bare `--fenced` when nothing is fenced. `make_brief.py`
  reads the pin, refuses to render a brief when the pin or that line is
  missing (the message says what to add), and writes the pathspecs into the
  brief's gate command, so the gate's fenced-paths row rejects the edit. A
  prose "Fences" paragraph is no fence: #543's gate ran with none. Pass the
  same `--fenced` to any gate run of your own on that slice. Per-slice
  suites are off (#464): do not put a `--mutations` expectation in the brief
  and do not grant a waiver so the worker can write a test; a test the ticket
  names is `--tests-first`, above. A flat test total is the normal result.
  The gate's suite rows skip themselves.

## Pins

A pin quotes an excerpt you measured. Cite the symbol (`pickedHtml()`). A line number is a hint and will move. When a contract owns the rule, cite the contract (`docs/dome-visual-authoring-contract.md`, `docs/api.md`), not an implementation that nothing calls. Open the cited symbol and confirm a caller reaches it before the pin says it is the reference.

From a source under a licence other than protoR2's MIT, a pin quotes the wire facts, byte vectors and `file:line` the worker writes its own code from, and says "implement from", never "port" or "copy". 2026-12-05: a #540 pin said "port it", and a GPL-3 function was ported line for line until review caught it. MIT sources follow AGENTS.md "Borrowed code carries its origin's notice".

Every pin names the gate run, `python3 tools/slice_verify.py --base <base> --json /tmp/slice-<s>.json`, CI-only and docs slices included, and carries its `--fenced` line (Assignment), bare when nothing is fenced. Its self-tests row is what runs `make test-tools`; #480 skipped it on "no gate run needed" and broke `test_release_workflows` unnoticed.

A date-limited caveat names the command whose output retires it. "Comment PATCH returned 403 on 2026-10-01" stays only while `gh api -X PATCH repos/{owner}/{repo}/issues/comments/<id> --input <file>` still fails. When that command succeeds, delete the caveat.

## Critic protocol (before accepting any slice - no exceptions)

**The suite is not the acceptance (#464).** The operator ran this as an experiment from 2026-10-02 through 2026-10-31 and kept it on 2026-11-03: the suites found no product defect in that window, and the reviews found the defects. Do not require a pasted suite block, a mutation table, a red run, or a per-wave re-run of `slice_verify` for the suites. Step 0 below is the acceptance. A worker who added tests or mutation patches the ticket did not name goes back to delete them. A missing `make test` is not a reject. The build still matters when the diff compiles. You run the native and web suites on `<base>` once per merge (Integration), and CI runs them on the pull request into `main`.

Worker summaries are claims, not evidence; this repo has caught agents
reporting passes that never ran. In the worker's worktree, personally:

0. **Read the rule files yourself. The reviewer agent reads the bulk diff.**
   You open the contract, the mirror, and the header the pin names, and you
   check the cited symbol is one a caller reaches. You do not page the whole
   diff in parallel with that reviewer. Then read the production paths the
   ticket touches, and weight that heaviest. The source is
   what ships; tests are scaffolding. `git diff <base>...HEAD -- <prod paths>`
   and ask: is the new code actually *wired in and called*, or added beside
   what it was meant to replace? Were the old rules **deleted**, or are there
   now two copies? Were call sites missed? Is the seam readable, and is the
   result genuinely simpler than what it replaced? Does it do what the ticket
   claimed? A gate cannot answer any of this - production code that does not
   do the job passes every test-shaped check. This repo has shipped a
   step-core module nothing referenced, and left a hand-rolled poll in place
   through an epic that claimed to consolidate polling. Both were invisible
   to a green gate.

1. **Check the gate block belongs to this branch.** Every slice runs the gate
   last (build, drift checks, tooling self-tests). In its worktree, one
   command on the block's JSON:

   ```
   python3 tools/accept_slice.py --json /tmp/slice-<s>.json --worktree <path> --base <base> \
       --log <n> --slug <s> --agent <worker>
   ```

   Exit 0 only when every row passes; a FAIL row says what to do next. For a
   slice you granted `--expect-gate-edit`, add `--allow-gate-edit`; you pass
   it, never the worker. An ACK in the block for a waiver you did not grant is
   a reject. The merge-base row compares to the base's CURRENT tip
   (`rev-parse <base>`), so a slice whose base moved under it fails there. Then
   the command lists the files changed both on `<base>` and on the branch: no
   overlap, merge it; overlap, or the merged work is this slice's subject, the
   worker merges `<base>` and re-runs the gate. Do not re-gate on every moved
   tip.
2. **Tests the slice did add.** Never reject for test naming, structure or
   tidiness. Ticket receipts are a reject (#406, `test/test_web/README.md`
   "What earns a test here"): web tests that transcribe the acceptance list -
   copy, heading words, chip order, timing constants, visual anatomy - or a
   `test_*_<ticket>.js` as the slice's only coverage. Ask for them to be
   deleted. A test the ticket named runs alone, its summary line in the report.
3. The reviewer agent reads the full diff (`git diff <base>...HEAD`): scope creep,
   shortcuts, behaviour change in tickets that promise none, comment
   degradation, core guardrails (no heap alloc or blocking on Core 1 paths,
   RobotState via portMUX/zone discipline). **It runs as its own capped Herdr
   agent, with its own context, exactly like a worker.** Render its read-only
   brief from [reviewer-brief.md](reviewer-brief.md), never by copying the
   last one: write the per-slice part to a focus file (`## What the slice
   does`, `## Check specifically`), then
   `python3 tools/make_brief.py --review --issue <n> --slug <s> --worktree <path> --base <base> --focus <file>`
   writes `/tmp/brief-review-<s>.md`. Start the reviewer with
   `tools/herdr_capped_agent.py --brief /tmp/brief-review-<s>.md` in the
   slice's worktree, once per slice; a re-review goes to the same reviewer
   with `--prompt-file`, naming the new head (Assignment). It reads
   `.claude/agents/code-reviewer.md` for the standard, edits nothing, and
   writes `/tmp/review-<n>-<s>.md` ending in
   `REVIEW_DONE`; wait on that with `wait_worker.py --review --since`,
   its instant taken before the reviewer starts (Reporting). Write each round,
   REJECT or APPROVE, to the attempt log as soon as it ends:
   `python3 tools/epic_slice.py review <n> --slug <s> --agent <reviewer> --file /tmp/review-<n>-<s>.md`
   (verdict and head come from the file, the round from the log). `close`
   refuses a head with no result there. The operator asked for this on 2026-12-05 (#543): a
   reviewer inside the coordinator's process shares its blind spots and
   cannot be watched.

   **One review source per round.** The pane reviewer is the review of a
   slice and of each of its reworks. Do not add a factory review or Codex on
   top; Codex runs only when the operator starts it (Epic review, step 2,
   gives him the line). The PR into `main` has its own rule (Integration).
   **Why:** #595 and #596 had three sources, each re-run on every new head
   (#595: 6 `@claude review` requests and 8 factory reviews), and each fresh
   read of a changed head found something new.
4. Verify the tree, not the narrative: `git log`, clean `git status`, new
   symbols present on disk.
5. Reject by naming concrete defects (file:line, what is wrong, what the bar
   is) on the sub-issue. Do not fix it yourself. Do not lower the bar for
   velocity.
6. Issue-body ownership: only you edit a sub-issue's body. Tick acceptance
   checkboxes when, and only when, you have re-verified the criterion
   yourself; tick the remainder in the same pass as the evidence-bearing
   closing comment.

7. **Route every finding onto the ticket that will act on it, in the same
   pass.** A worker reports what it could not fix - a fenced file, a decision
   above its pay grade, another target's problem. Those die in a closed
   ticket, in your acceptance comment, or in a session summary unless they are
   written where the work is: a comment on the open sub-issue that owns those
   files, naming what was found, `file:line`, which ticket found it, and **what
   this ticket has to do about it**; or an acceptance criterion on that
   sub-issue where the work is definite; or a handover to the epic that owns
   the target, never a ticket minted on yours. Only when none of those exist
   does it go back to the operator to place. Naming a finding is not routing
   it - "belongs to C3" in a closing comment is how it is lost. Doing this at
   acceptance, while you still hold the context, is the difference between a
   pointer and a cold start.

   Routing happens BEFORE anything about the finding reaches the operator, and
   for most findings it is the whole of the handling - see Reporting for what
   is left to escalate and what is not.

8. **Classify every finding before you send a rework, and stop on nits.** A
   finding that blocks, changes behaviour, or would mislead a builder goes
   back through rework and review. A review that APPROVEs with only LOW or
   nit findings (wording, a comment, a name) gets one fold-in, sent to the
   same worker; you read that fold-in's diff yourself, log its new head with
   `epic_slice.py review <n> --slug <s> --none "<reason>" --head <branch>`
   (any head you merge without a pane review takes this; the rework of a
   REJECT never does, it goes back to the reviewer), and the work then
   merges, or for a PR into `main` goes to the operator. No new reviewer and
   no new `@claude review` for it. **Why:** #596 went through 11 rounds and
   #595 through 9. Their real defects (a POST sent twice, the `pio_lock` core
   mix-up, the short-option clusters, `pio check`) surfaced in the first
   rounds and the two Codex reviews; most later rounds found wording only.

## Rejection bookkeeping and escalation

- On every rejection, update ONE pinned coordinator comment on the sub-issue:
  attempt log (agent, model/effort, commit, verdict), each rejected approach
  with WHY at category level so the whole category is fenced off, and any
  verification harness you used with its measured output. This comment is
  what makes the next pickup cheap - maintain it as carefully as the code.
  The attempt-log line is written by the acceptance check itself, accept or
  reject: add `--log <n> --slug <s> --agent <worker>` to the
  `accept_slice.py` line (Critic step 1), and it appends
  `- <date> <agent> <head> ACCEPT 5/5` (or `REJECT 3/5 (<failed rows>)`)
  under the pin's "### Attempt log" and reads it back. `epic_slice.py
  review` writes the review verdicts (Critic step 3). Add the rejected
  approaches to that log yourself; no tool knows them.
- First rejection: back to the SAME worker with the defect list, written to a
  file and sent with `herdr_capped_agent.py --name <agent> --prompt-file <file>`.
  Read each instruction in that file against the worker's head before sending
  it (Epic creation, "Your own text"); a premise that is wrong there costs a
  round (#600).
- Second rejection with the same failure signature: stop resending prose.
  The bottleneck is usually the worker's ability to judge its own
  verification, not implementation skill. Either supply a ready-made harness
  yourself and require its output pasted verbatim in the report, escalate the
  model or effort, or take the design decision back and re-slice. Escalation
  is a new agent, started with the same `--brief`, `--replaces <old-name>`
  and `-- --model <id> --effort <level>`, while the old agent is still open
  (`--replaces` refuses a closed one, and then no hand-over is logged); close
  the old pane after. The tool logs the hand-over, and you record it in the
  pin's attempt log and your report. It needs no operator approval (#605,
  operator 2026-12-09). A third variation of a rejected category is never
  assigned.

## Integration (serialized - you alone)

Merge reviewed branches into `<base>` one at a time, oldest-reviewed
first; later conflicting branches rebase onto the updated base before their
review completes. Do not re-run the slice gate for its suites (#464).

**You run the suites once per merge** (close sequence below), from the
`<base>` checkout:

```
python3 tools/pane_run.py /tmp/suites-<s>.log --cwd <base checkout> -- heavy env PROTOR2_SUITES=1 make -k test test-web
```

`GATE_EXIT=0` is green (about 2 minutes, plus any wait in the `heavy` queue). A red keeps the ticket open
and is routed before the next merge (critic step 7): to this slice if it caused
it, else to the ticket whose merge did, reopened (`git bisect start
--first-parent <base> <last green merge>`, `git bisect run env PROTOR2_SUITES=1
make test` or `make test-web`, whichever is red, `git bisect reset`). Workers never run them.

**Measure the filesystem image in the same pass**, with `make
check-build-budgets` - it images the filesystem and counts allocated blocks for
every env declaring `fs_budget_bytes`. That measurement is yours, once per wave.
Never put block arithmetic in a ticket's acceptance criteria and never ask a
worker for it: the number is mechanical, the gate does not produce it, and a
slice that would trip the budget cannot raise it anyway - `build_budgets.json`
makes a raise a decision about Learned Sequence storage, which is the
operator's (AGENTS.md "Build-size budget rule").
A question about what a modified stage would cost, or the same bytes in
another write order, is `tools/fs_price.py` (`--order` is required, #462).
That number is not this measurement, and a worker does not grow a private
imager to answer it.
Nothing is pushed to origin until the operator has said so: once per epic,
recorded on the epic as its standing push approval. Then pass `--push` to
`epic_slice.py close` on every merge; without it the tool pushes nothing.

**The epic's own body is brought up to date before `gh pr create`.** Read
every criterion in it against `<base>`: tick what holds, and rewrite the text
the slices changed. One that does not hold is open work, not a box to tick.
**Why:** #624 reached its closure PR with 23 open boxes and text from before
the build, until the operator asked (#634).

**The PR into `main` opens as a draft** (`gh pr create --draft`) and stays one
until the pane review of its final head approves. Then mark it ready
(`gh pr ready`): that starts the factory review once, on that head.
`.github/workflows/claude-review.yml` reviews on three triggers: the PR opens
or leaves draft; the `claude-review` label is added (not on a draft); and an
`@claude review` comment, which runs even on a draft. So a PR opened as a
draft starts nothing by itself, but the draft does not stop a request. Request
another `@claude review` only after a rework that changed behaviour, never for
nits (Critic step 8). The factory's own rework loop (`claude-rework.yml`)
requests its re-review itself; do not add one on top. **Why:** the factory
review was requested again on new heads while the pane reviews still ran: 6
requests and 8 reviews on #595, 5 and 8 on #596.

**The closure PR writes the epic's entry under `## [Unreleased]` in
`CHANGELOG.md`.** #589 merged with it empty: Auto Release worked out a minor
bump, `promote_changelog.py` refused it, and v1.9.0 failed after the merge.

**A slice closes in one call, after the accept.** Once accept_slice exits 0
and the review approved, from anywhere in the repository:

```
python3 tools/epic_slice.py close <n> --base <base> --branch <branch> --slug <s> \
    --met <i,j,...|all> --comment-file <file> --tabs <worker>,<reviewer> [--push]
```

Before it changes anything, it refuses (exit 2) a `<base>` that is the
repository's default branch, a `--met` the body does not have, a comment file without its `//` signature, a `<base>` checked out
nowhere or with uncommitted tracked changes, a slice worktree with changes
beyond the version stamps, a missing pin, an attempt log whose last review
result for the branch tip is missing or a REJECT, an attempt-log line that
names a commit and a review but is not as the tool writes it, and a tab label that is not
exactly one tab in your own workspace. Then it merges the branch tip it read then,
`--no-ff` (aborting a failed merge), checks `is-ancestor`, pushes `<base>` only
with `--push` (the epic's standing approval), ticks only the `--met`
criteria (numbered from 1 under the Acceptance heading, code fences skipped;
it prints the list), posts the comment, writes the merge to the pin's attempt
log, removes `in-progress` once no criterion is left open (another slice may
still run), closes the worker's and the reviewer's tabs, and removes the
slice's worktree after restoring the version stamps (skipped when a tab close
failed). Each step prints OK, FAIL or SKIP; nothing after a failed merge runs,
and any error in a later step is that step's FAIL without stopping the others.
Exit 1 lists what is left. A re-run repeats nothing that already happened: an
already merged branch, ticked boxes and the same comment are left alone, and
the pin keeps one line per merge, found by its slice head and merge commit
(its NOT pushed becomes pushed when the re-run pushes). Drop `--tabs` once the
tabs are closed: a label naming no tab is refused. Never tick with a blanket
`sed` over the body: #572 got a box it never met that way.

**Cleanup is part of the close.** Before it, check the worker's and the
reviewer's `Cleanup:` lines against the disk: what they say is gone is gone,
and each kept path has a reason. A missing line goes back to that agent while
its pane is open. After the merge, delete the issue's folder in
`/home/mattias/.cache/agent-scratch/` once every checkout in it is free of
uncommitted, stashed and unpushed work; otherwise keep it and tell the
operator. `/tmp/slice-*`, `/tmp/brief-*` and `/tmp/review-*` of an open slice
stay: the accept, a re-review and the waits read them.

Then, by hand: the suites on `<base>` (above), and the ticket is closed
(`gh issue close <n>`) once they are green and every slice of the ticket has
merged. The tool closes the panes and removes the worktree at the merge, so a
red suite goes to the open ticket (critic step 7 routes it) and a new worker:
a new worktree from `epic_worktree.py` and a brief rendered again with
`make_brief.py`. Close only tabs you created; another session may be in a
neighbouring workspace, which is why `--tabs` looks in yours alone.

**A merge that reverses or replaces an earlier decision updates the closure
text in the same pass.** Re-read the closure PR's body and the Closing
Ticket's criteria, and rewrite what the merged slice changed. **Why:** #606
and #607 replaced #572's refusal, yet #589's body still said "SyRen alone ->
refused" and a #576 criterion still asserted the refusal. The factory review
caught the PR body; nothing caught the criterion.

**A web slice's worker may also have left a browser open.** Playwright runs
HEADED here, so a visual check leaves a real window on the operator's desktop.
Check before `epic_slice.py close` closes its pane:

```
ps -o pid=,cmd= -C chrome | grep ms-playwright     # the browsers
readlink /proc/<claude-pid>/cwd                    # names the worktree that owns one
```

Trace the owner through the MCP server's parent chain to the worker's `claude`
process; its cwd is the worktree. **A window owned by a worker that is still
running is IN USE - never kill it mid-slice.** One owned by the slice you are
closing should die with its pane; if it does not, kill the browser process and
say so in the status comment. Never kill a browser you cannot trace to a
worktree you own - it may be the operator's own session.

## Epic review (before the Closing Ticket's bench)

Slice reviews miss what falls between slices (#558). Once the last build
slice merges, review `git diff <epic-base>..<tip>`, where `<epic-base>` is
`git merge-base main <base>` and `<tip>` is `<base>`'s tip.

1. One capped reviewer pane. Focus file `/tmp/focus-epic-<epic>.md`: the
   merged sub-issues under `## What the slice does`; under `## Check
   specifically`, combinations - pairs of Settings, a component switched off,
   boot order, a refusal and the page that words it. From the epic checkout at the tip:

   ```
   python3 tools/make_brief.py --review --issue <epic> --slug epic-<epic> --worktree <epic checkout> --base <epic-base> --focus /tmp/focus-epic-<epic>.md
   since=$(date -u +%FT%TZ)
   python3 tools/herdr_capped_agent.py --name review-epic-<epic> --cwd <epic checkout> --brief /tmp/brief-review-epic-<epic>.md
   python3 tools/wait_worker.py --review /tmp/review-<epic>-epic-<epic>.md --since "$since"
   ```

   The instant comes before the reviewer starts (Reporting). Route each
   finding.
2. Then give the operator the exact line for Codex, run from the epic
   checkout: `/codex:adversarial-review --background --base <epic-base sha>
   challenge <the combinations, one line>`. Check each finding, then route it.

## Device verification (serialized - coordinator + operator, never workers)

The device is a single shared resource and may be bench-mode (controller
HTTP/SSE/serial/OTA only - no droid-component verification; see
AGENTS.md verification labels). Ask the operator before every device
session. One image at a time; before any acceptance run, confirm
`firmwareVersion` matches the intended commit - a `-dirty` or stale image
invalidates the run. If the fix changed `data/`, the FS image must be
uploaded too, and `fs-version.json` must match.

Replay the sheet rather than typing a session: `tools/bench_rows/<board>.txt` is
the Bench Runbook for that board and `make bench-rows BENCH_ROWS=<sheet> [ROWS=a,b]
[SKIP_MANUAL=1]` runs it with the port resolved - `SKIP_MANUAL=1` is the subset
needing nobody at the bench. The transcript is the evidence comment's body; what a
row is expected to answer stays on the epic's Closing Ticket, and the comment goes
there. Reference: `docs/console-client.md`.

Size the bench day to the sheet. A row earns its place by a safety invariant the
change could violate, a defect this repo has shipped, or a behaviour that only
exists on hardware; a cell a native seam test already proves, or a second adapter
for a guard that lives in the shared core, is cut and named in the Closing
Ticket's "Cut on purpose" table. "The criterion says measure X" is not a reason to
build a path to X.

## Builds and toolchain (serialized - one build machine-wide)

Only one PlatformIO build may run on the machine, and the tooling now enforces
that rather than asking every agent to remember it: `make` and the slice gate
take `/tmp/protor2-pio.lock` themselves (AGENTS.md "The build lock"). Brief
workers to run `make build` and the gate **plainly** - do not paste `flock` in
front, which is now the nested case and is refused rather than waited on. For a
contiguous multi-command window, brief
`PROTOR2_PIO_LOCK_HELD=1 flock /tmp/protor2-pio.lock <commands>`.

**`heavy` is the outer queue, for everything the pio lock does not cover**
(web suites, `make test-tools`, a build's CPU load): one heavy run
machine-wide, at low priority. The order is always `heavy` first, then the pio
lock: `heavy make build`. A run that holds the pio lock while it waits for
`heavy` deadlocks with the one ahead of it, so the contiguous window above
becomes `heavy env PROTOR2_PIO_LOCK_HELD=1 flock /tmp/protor2-pio.lock
<commands>`. `cat /tmp/agent-heavy.lock` names the current or last holder.

`cat /tmp/protor2-pio.lock` names the current or last holder and the chip
target it was building. That is where to start when an image size moves.

**The pio lock covers pio, and nothing else; the gate's web stages have their
own lock (#405).** `tools/slice_verify.py` passes `lock=True` only at its
PlatformIO call sites. `run_web_tests()` and the mutation stage hold
`/tmp/protor2-webtest.lock` instead - a separate lock, never nested in the
pio one - so two workers' gates run their web suites and mutation stages one
after the other rather than side by side. A hand-typed `make test-web` takes
neither lock, so run it under `heavy`.

Measured 2026-09-18, before that lock: two concurrent `test-web` runs from two
worktrees put eight V8 isolates on an 8-core box while `app.slice` sat against
its `MemoryMax`; the cgroup returned ENOMEM to userspace, and V8 treats an
allocation failure inside the scavenger as fatal. **A test process died that
had nothing wrong with it** - run alone, the same file passed 25/25 in 1.5 s.
The victim is whoever allocates next, not whoever is greedy, so the crash
names an innocent slice.

**What is left is the coordinator's to manage, not the worker's.** The gate now
serialises its own web stages, so gate runs no longer need staggering for that.
A web suite someone runs by hand, outside the gate, still is not serialised
against anything. A memory-starvation failure in another worker's slice is not
a defect in the slice it lands on.

The framework packages are shared by every worktree and are rebuilt **in
place**, so one worktree's build changes what another links. The rebuild is
gated by a per-project stamp while the libs it guards are global, and its path
extracts pristine libs *before* recompiling them - so a run that stops half way
leaves pristine libs behind a stamp claiming they were rebuilt, and every later
build links them silently, with no marker and no failing check. Alternating
chip targets inside one worktree is what forces that cycle; keep a worktree on
one target unless a ticket demands both.

**A size that moves with no matching source change is that fault, not the
slice.** Chase the disagreement instead of taking whichever number reads
better: rebuild the base the slice branched from under the same conditions and
compare. Trust neither the build log nor the stamp - read the resolved config
the libs were actually built with (`make check-envelope`). A budget row cannot
stand in for this: a wrongly-configured image can be six figures of flash
larger and still sit inside its budget.

Measure a baseline in a tree the slice does not own. The gate's own baseline is
isolated (it builds in a temporary worktree), but its HEAD-side build and
budget rows use the worker's `.pio`, which is what a stale object corrupts; and
a budgets file's `baseline_*` fields are stamped at one commit, so comparing
against them charges earlier slices' bytes to this one.

**The gate hashes itself into every block**, and you accept a slice by matching
blocks character for character. Land changes to the three verifier scripts
(`tools/slice_verify.py`, `tools/mutation_verify.py`,
`tools/web_load_trace.cjs`) between waves, with no worker mid-slice - otherwise its block and your re-run diverge
on the hash, and a clean slice reads as tampered.

### Parallel epics

When another coordinator works the same repo, agree these and record them on
your epic so they outlive the session: the build lock above; a post on your
epic before either side touches shared build configuration (`platformio.ini`,
framework envelope, budgets); announced device sessions; who owns the palace
writer lease, since a writable `mempalace serve` or a direct `mine` takes
writes from everyone else for its lifetime; and each epic's
integration branch left where the other's baseline expects it, with the
measured merge surface recorded on the ticket that owns it.

After any window where the other side built unlocked, verify rather than
assume: clean-rebuild your base and symbol-check every merged slice.

## MemPalace under parallel workers (one writer, machine-wide)

The user-level daemon holds the palace's single writer lease for its whole
lifetime, and the lease is palace-wide, so it binds every worktree: a worker's
`add_drawer`, `update_drawer`, `diary_write` or `kg_add` is refused with
-32001 "Peer MCP writer active". Reads and the logstream tools work normally.
Verified 2026-09-17 - this is the steady state, not an incident.

- **Never budget on a worker persisting anything.** What must survive the epic
  goes where AGENTS.md already puts the durable record - the sub-issue, its
  pinned comment, `GLOSSARY.md`, `docs/adr/` - and that is your job at
  acceptance.
- **A refused write is the AGENTS.md "skip it and say so once" clause**,
  extended from a failing `mempalace_status` to a refused write. A worker that
  retries it, shells out to the CLI, or works around it has left its slice.
- **Hook auto-save still works** - it routes through the daemon's queue, not
  the worker's MCP server. It needs nothing from you.
- **Never run `mempalace mine`, `sweep` or `repair` by hand during an epic.**
  A direct writer collides with the lease, and `repair --archive-existing` is
  what leaves `palace.pre-rebuild-*` behind; this palace carries three.

**Worker sessions are not free RAM.** No index is shared: a session that runs
one vector search cold-loads its own copy - 1.4 GB measured here - and holds it
for `MEMPALACE_MCP_IDLE_HOURS`, default 8. Ten panes plus their node processes
is how this box OOM-killed a Claude session at 8.3 GB on 2026-09-11. Closing a
slice's pane promptly (see Integration) returns that memory.

**Search `wing_protoartoo` from every worktree.** `epic_worktree.py` makes
`../wt-<issue>`, a sibling checkout, and a wing named after that directory
matches nothing. AGENTS.md "Memory (MemPalace)" names the one wing; a miss
against any other wing means *no such wing*, never *no prior art*.

## Reporting

Keep one evolving status comment per epic with the frontier state (running /
in review / rework / merged), written with
`python3 tools/epic_slice.py status <n> --body-file <file>`: it posts the
`<!-- agent-status -->` comment or edits it and reads the edit back. Keep it
under about 20 KB; the tool refuses a body past that. Then cut the body to the
frontier and add `--rotate`: the old body is posted first as a history comment
under `<!-- agent-status-history -->`, so the live comment stays the only one
with the marker. History comments are append-only.

A worker is done when the last line of its status comment is `WORKER_DONE: ok`
or `WORKER_DONE: blocked` (a trailing `//` signature does not count). The gate
JSON alone is not that signal: a gate run made mid-slice writes
`{"ok": true}` while the worker is still writing its report, and a `--file`
watcher fired on exactly that on 2026-10-05. Wait on the comment, adding the
file when the brief names one: the comment alone says blocked; ok needs the
gate file to say ok too:
`python3 tools/wait_worker.py --issue <n> --slug <s> [--file /tmp/slice-<s>.json]`.
Pass `--file` only when a gate runs, or the wait never fires; under
`--new-head` a commit made after the gate run also keeps it from firing, since
the file then names an older HEAD. An idle pane is not that signal: the gate
runs in a sibling pane. On a rework the old done line and gate file are still
there, so the wait starts before you send the rework (the rule below);
`--clear-done` drops the old done line, and a worker that blocks without
committing is then seen at once:
`python3 tools/wait_worker.py --issue <n> --slug <s> --clear-done --since "$since" --new-head <worktree> [--file ...]`.

**Every wait is `tools/wait_worker.py`, never a hand-written shell loop** (the
#531 coordinator wrote 14 of them in one session). It waits for the first of
its events, prints one line naming what fired, and exits 0 ok, 1 blocked, 2
when it cannot go on, 3 timeout. Exit 2 is a usage error, a `--clear-done`
that failed or that the read-back does not confirm, or a slice with two
Status Comments: the wait stops rather than read whichever came first, and
the message names both comments' ids. `--clear-done --no-wait` only drops the
old done line and exits (0, or 2 as above). A gate
run on a worktree's next commit (repeat `--gate` for the first of several
worktrees):
`python3 tools/wait_worker.py --gate <worktree>=/tmp/slice-<s>.json [--gate <worktree2>=<json2>]`.
A review, whose file ends in `REVIEW_DONE`; `--since` keeps a re-review written
to the same path from firing on the last one:
`python3 tools/wait_worker.py --review /tmp/review-<n>-<s>.md --since "$since"`.

**A wait's instant is taken before the dispatch it waits for.** This is the
one rule for every wait on a reviewer or a worker: a first start, a re-review,
a rework. `--since` counts only what changed after its instant, and
`--new-head` and `--gate` only a HEAD that moved after the wait started. A
review or a gate that ends before that instant (after an interruption, say)
is never fresh enough, and the wait times out after two hours (`--timeout`,
default 7200 s). Dropping `--since` instead lets the last round's file end
the wait. So record the instant, then dispatch, then wait:

```
since=$(date -u +%FT%TZ)
python3 tools/herdr_capped_agent.py --name <agent> ...
python3 tools/wait_worker.py --review /tmp/review-<n>-<s>.md --since "$since"
```

A wait with `--new-head` or `--gate` reads the worktree's HEAD when it starts,
so it starts before the dispatch: record `since`, start the wait in the
background, then send the brief or the rework.

**Read every factory review newer than your last triage, not only the last
one.** Each run of `claude-review.yml` posts its own comment, first line
`<!-- factory:review sha=<head> ...`, and on a PR whose head moves they pile up:
#595 had 8 and #596 had 8. List them with
`gh api --paginate repos/{owner}/{repo}/issues/<pr>/comments --jq '.[] | select(.body | startswith("<!-- factory:review")) | "\(.created_at) \(.html_url)"'`
and triage each one created after your last pass. Every fresh read of a
changed head found something new.

Check a running worker's context fill with `python3 tools/worker_context.py --agent <name> --warn 80` each time you look in on it and before you send it a rework, since a worker past the threshold (exit 3) will not finish a large slice; exit 1: unreadable (narrow pane, Herdr app session, or herdr error; stderr says which).

**Record first, escalate second, and escalate only the residue.** A finding is
written onto the ticket that will act on it (critic protocol step 7) BEFORE
anything about it reaches the operator - and most findings stop there. Telling
the operator about a concern you have not recorded converts their attention
into the only place it lives, which is the failure this rule exists to prevent.
What reaches them is then the decision, in one line, with the record already
linked.

**Reaches the operator, batched, with a recommended default:**

- a **decision that is theirs**: product scope, a term or vocabulary, what a
  droid should do, which hardware is supported, priority between tickets;
- an **error or a defect that blocks**: the frontier stalled, a ticket rejected
  twice with the same signature, a non-trivial integration conflict, a
  toolchain or bench fault nobody can work around, a safety invariant at risk;
- an act that **needs their approval**: a device session, a shared build
  configuration or budget change, pushing a shared integration branch, minting
  a ticket on an epic that is not yours, anything outward-facing or expensive.

**Does NOT reach the operator - route it and carry on:**

- a worker's find you can place on an open sub-issue that owns those files;
- a ticket defect of your own making: repair the body, say so on the ticket;
- a criterion that is unreachable from the slice in hand because the files
  belong to another ticket - move it, with the reason recorded;
- an acceptance detail, a cut you are entitled to make, a fence you re-cut,
  a rework you are sending back;
- another target's or another epic's problem, once it is written on the ticket
  that owns that target and named in your status comment.

The test before typing a concern to the operator: **"if they say nothing, does
the work still happen?"** If yes, it was routing, not escalation - the sub-issue
carries it and the status comment mentions it. If no, ask, and make the ask a
decision with options and a default rather than a description of a worry.

Otherwise work autonomously.
