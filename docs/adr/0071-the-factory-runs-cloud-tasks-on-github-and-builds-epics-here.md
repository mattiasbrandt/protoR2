# The software factory runs its cloud tasks on GitHub and builds epics here

Status: accepted (2026-11-29). Settled by grilling the operator with the
`software-factory` skill's language, after the review task went live (#516-#519).

## Context

Agents already build this repo, but only while the operator drives a
`coordinate-epic` session: every run starts because someone typed. The
`software-factory` skill assumes stateless remote runs that any trigger can
start. protoR2 has state no remote runner has: one board, and one shared
PlatformIO pool behind the build lock. The layout is in [docs/factory.md](../factory.md).

## Decision

**Tasks that need neither the board nor the pool run on GitHub-hosted Actions,
paid by the operator's Claude Max plan. Epic slices are still built on the
operator's machine, with `coordinate-epic` as their orchestrator.**

- Review, rework, retro, triage and failure filing are Actions workflows using
  `anthropics/claude-code-action` with `CLAUDE_CODE_OAUTH_TOKEN`. No API key.
- Review is advisory, never a required check. Rework stops at two runs per
  PR. (Amended 2026-12-01: rework now starts automatically; see below.)
- Rework never pushes to `epic/*`. An epic's integration branch advances
  locally under the coordinator, and pushing it is the operator's call
  (AGENTS.md "Push and remote policy").
- The operator approves a sliced epic once. The coordinator then labels each
  sub-issue `ready-for-agent` as its blockers close, and dispatches at most two at once.
  Slices keep the coordinator's critic review and merge straight into the epic
  branch: no PR per slice.
- Retro changes only repo instructions, and only through a PR. It never edits
  the operator's local memory or MemPalace.
- Triage sorts. It never labels `ready-for-agent`: what gets built is the operator's
  decision.
- A failed software factory run files an issue and attempts no fix, because a fix
  changes the software factory, and the operator reviews those.

## Rejected

- **Implementer runs on Actions runners.** Parallel and stateless, but each run
  would set up PlatformIO, the slice gate would have to work in CI, and workers
  would lose the memory caps and Herdr. Hardware checks wait for the Closing
  Ticket either way, so building remotely buys little.
- **A local daemon as orchestrator.** It would start workers with no session
  open, and it would need its own throttle and failure handling.
- **A PR per slice into the epic.** It would bring the review task to every
  slice, but it reverses CONTRIBUTING's "no per-ticket PRs" and pushes the epic
  branch after every merge.
- **Review labels rework itself.** That removes the operator between finding
  and fix while the review has not yet earned that trust. (Reversed
  2026-12-01, below.)
- **An API key.** The operator pays through the Max plan.

## Amendment, 2026-12-01: the review-rework loop runs itself

The operator found the label-only rework went unused: on #527 two reviews'
findings sat unfixed because a comment, not the label, was tried. Automation
the operator must remember to start is not used as designed, so the loop now
runs itself, and the brake moves from starting each run to deciding what is
left.

- The review tags each finding `[fix]` (clear, no decision) or `[decide]`
  (behaviour, architecture, contract or safety, or the review is unsure), and
  its marker records how many are `[fix]`.
- A review with `[fix]` findings dispatches rework. One whose findings are all
  `[decide]` labels the PR `ready-for-human` without a rework run.
- Rework fixes only `[fix]` findings, honours `skip N`, and leaves `[decide]`
  findings, findings it judges wrong, and fixes needing a decision. Anything
  left labels the PR `ready-for-human`, and so does the two-run cap.
- The label and a writer's `@claude rework` comment still start a run.
- Unchanged: never on `epic/*` or a fork; the operator merges every PR.

The evidence against it is recorded too: on #527 one review numbered a
finding that was wrong and would have broken working code. The `[decide]` tag,
"only report a finding you checked", and rework's own "left as wrong" are the
brakes for that.

## Amendment, 2026-12-01 (later): work starts without the operator typing

The operator asked for the whole software factory to run itself, with the
operator re-entering only where a decision is theirs. Three choices above
are reversed for work that needs neither firmware nor hardware:

- **Triage labels `ready-for-agent`**, and runs on every new issue, the
  operator's included. `tools/factory.py` grants it only when someone with
  write access filed the ticket, it carries acceptance criteria, and the
  model reports it needs neither firmware nor hardware; otherwise
  `ready-for-human`. A stranger's issue never starts a run that pushes code.
- **An implementer runs on Actions** (`claude-implement.yml`) for those
  tickets. The rejection above was about PlatformIO and the board, and it
  still holds: such tickets stay with `coordinate-epic` on the operator's
  machine, and a cloud PR that touches firmware anyway is labelled
  `ready-for-human`. Sub-issues of an epic are never built in the cloud.
- **A failed run gets one fix attempt** (the skill's Fix task). The fix is
  a PR through the same review to the operator; a failed fix triggers none.

Also: a review that finds nothing labels the PR `ready-to-merge` (cleared by
the next push), and Dependabot's patch and minor bumps auto-merge once the
required checks pass. Unchanged: the operator merges every other PR, and no
run merges one. Auto-merge needs `verification` to be a required check on
`main`, which only the operator can set; until then it stays off and says so.

## Amendment, 2026-12-10: `built-locally` counts as a sub-issue

"Sub-issues of an epic are never built in the cloud" now also covers a ticket
labelled `built-locally`. Having a parent was the factory's only sign that an
issue was not its job, and a retro ticket, a tooling fix or a follow-up the
coordinator builds has no epic to hang under. On 2026-12-08 four such tickets
(#591-#594) were triaged `ready-for-agent` within seconds of being created;
three cloud runs stopped with no PR and one opened a PR out of turn.

- Triage skips a `built-locally` issue when it is opened; the `triage` label
  still runs it, but never grants `ready-for-agent` while the label is on,
  since the implementer would refuse the run its comment announced. The
  implementer refuses one silently, whatever else it carries, so the
  coordinator's own `ready-for-agent` and `in-progress` never start a cloud
  run.
- The check lives in `tools/factory.py` beside the parent check, not in the
  workflows' `if:` expressions, so it has one home and that home is tested.
- To hand such a ticket to the factory, remove `built-locally`, then add
  `triage`.
