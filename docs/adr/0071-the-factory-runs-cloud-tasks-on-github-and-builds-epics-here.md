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
- Review is advisory, never a required check. Rework starts only on the
  operator's `claude-rework` label, never loops on its own, and stops at two
  runs per PR.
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
  and fix while the review has not yet earned that trust.
- **An API key.** The operator pays through the Max plan.
