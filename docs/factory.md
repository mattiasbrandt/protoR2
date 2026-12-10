# The software factory

How agents turn tickets and pull requests into merged code in this repo. The
terms are the `software-factory` skill's (mattpocock/skills): a **task** is a
kind of work, a **run** is one execution of it, a **trigger** starts a run, a
**runner** is where it executes. The decisions behind this page are
[ADR 0071](adr/0071-the-factory-runs-cloud-tasks-on-github-and-builds-epics-here.md).

## Services

| Slot | Product |
|---|---|
| Ticket tracker | GitHub Issues |
| Ticket source | None automated. A failed factory run files a `factory-failure` issue. |
| Git host | GitHub |
| Orchestrator | GitHub Actions for review, rework, retro, triage and failure filing. The `coordinate-epic` session for implementer runs. |
| Runner | GitHub-hosted Actions runners for the cloud tasks. Memory-capped Herdr workers on the operator's machine for implementer runs. |
| Observability | None, on purpose: the Actions run page and the issue comments show enough. |
| Board | One board, serialised by the coordinator. The operator is asked before every device session. |
| Shared toolchain | The PlatformIO pool on the operator's machine, behind the build lock. |

The last two slots are protoR2's own. A firmware slice builds anywhere, but
the board and the shared PlatformIO pool exist once, on one machine.

Cloud runs are paid by the operator's Claude Max plan
(`CLAUDE_CODE_OAUTH_TOKEN`), not an API key, and need the Claude GitHub App on
the repo. Dependabot and fork pull requests get no secrets, so no cloud task
runs on them.

## Tasks

| Task | Trigger | Does | Triggers next | Operator re-enters | Two runs, same work |
|---|---|---|---|---|---|
| Review | A PR into main opens or leaves draft; `@claude review`; the `claude-review` label | One advisory comment against AGENTS.md and the linked issue. The run fails if no comment was posted. | Rework when a finding is tagged `[fix]`; `ready-for-human` when every finding is `[decide]`; `ready-to-merge` when it found nothing (the next push removes it) | Reads it, decides `[decide]` findings, merges | One run per PR at a time |
| Rework | A review with `[fix]` findings, automatically; or the `claude-rework` label, or a writer's `@claude rework` comment. Never on an `epic/*` branch. | Fixes the `[fix]` findings in the latest review, minus any the operator struck (`skip 2, 3`). Leaves `[decide]` findings, findings it judges wrong, and fixes that need a decision. Fast local checks, then push. | Verification CI on the push, then a fresh review, and so on until a review finds nothing or the cap | `ready-for-human` whenever rework left something, at the two-run cap, or when every finding needs a decision | The label is removed when a run starts; one run per PR at a time |
| Implementer (epics) | The coordinator dispatches each sub-issue labelled `ready-for-agent`, after the operator approved the sliced epic. At most 2 at once. | Builds the slice in its own worktree and runs the slice gate | The coordinator's critic review, then a merge into the epic branch | The Closing Ticket's bench day, the epic's PR into main | `ready-for-agent` becomes `in-progress` at dispatch; one worker per sub-issue |
| Implementer (cloud) | `ready-for-agent` from triage, or set by the operator; never a sub-issue of an epic, and never a ticket labelled `built-locally`, which the coordinator builds on the operator's machine. To hand one to the factory, remove `built-locally`, then add `triage`. | Builds the ticket on an Actions runner without PlatformIO, runs the fast checks, opens the PR with `Closes #n` | Verification and a review on the PR | Merges the PR; `ready-for-human` when it opened none, touched firmware, or failed twice | `ready-for-agent` becomes `in-progress` at the start; one open agent PR per ticket |
| Retro | Weekly (Monday), or run by hand | Reads the week's merged PRs, reviews, rework and CI runs. Opens at most one PR of changes to the repo's instructions (AGENTS.md, `.claude/` skills and agents). First, a script step keeps one issue open while the actionlint or zizmor pin in Verification is behind its latest release, past the 7-day cooldown, and closes it when they are current. | A review on that PR | Merges or closes it | Adds to the retro PR still open |
| Triage | Every new issue not opened by a bot, not a sub-issue of an epic and not labelled `built-locally`, or the `triage` label. To hand a `built-locally` ticket to the factory, remove that label, then add `triage`. | One label and one comment with the evidence: `needs-info`, `ready-for-human`, `wontfix`, `duplicate`, or `ready-for-agent`, which `tools/factory.py` grants only to a ticket filed with write access, with acceptance criteria, needing neither firmware nor hardware, and not labelled `built-locally` | The cloud implementer, for `ready-for-agent` | Decides `ready-for-human` tickets | One run per issue |
| Failure filing | A software factory run fails | Files the run link and log tail on the open `factory-failure` issue, or opens one; a new issue dispatches one cloud implementer run to fix it | The fix PR's review | Merges or closes the fix | One open failure issue; a failed fix dispatches nothing |
| Dependabot auto-merge | A Dependabot PR | Patch and minor bumps: GitHub auto-merge, waiting on the required checks. Major: `ready-for-human`. Off, with a note, until `verification` is a required check | The merge | Major bumps | GitHub's own auto-merge |

## Brakes

- **Automated checks:** Verification CI on every push, and the slice gate for implementer runs.
- **Automated review:** the review task on PRs into main, and the coordinator's critic review on every slice. Both use the repo's `code-reviewer` definition.
- **Human review:** the operator merges every PR. No run merges a PR (Dependabot's own auto-merge aside), and none edits the operator's local memory. `ready-for-agent` comes from triage, under the limits above, or from the coordinator on an epic the operator approved.

Each new trigger starts throttled: rework at most twice per PR, two
implementer runs at once, retro once a week.

If a review finishes without posting its marked comment, a Stop hook gives
it one continuation to finish and post. The post-run guard still fails the
run if the comment is missing; the hook neither posts a substitute review
nor starts another workflow run.

The review step sets `CLAUDE_CODE_DISABLE_BACKGROUND_TASKS=1` so its delegated
reviewer finishes before the parent continues and posts the comment. The marker
records `complete=1` only for a finished diff review. An unfinished review posts
its blocker with `complete=0`; both the Stop hook and the post-run guard require
`complete=1`, so posting a blocker leaves the run red. The hook still gives one
continuation, rather than looping indefinitely on a blocker.

## Where it lives

| Task | File |
|---|---|
| Review | `.github/workflows/claude-review.yml` |
| Rework | `.github/workflows/claude-rework.yml` |
| Retro | `.github/workflows/claude-retro.yml` |
| Triage | `.github/workflows/claude-triage.yml` |
| Failure filing | `.github/workflows/factory-failure.yml` |
| Implementer (cloud) | `.github/workflows/claude-implement.yml` |
| Dependabot auto-merge | `.github/workflows/dependabot-automerge.yml` |
| Implementer (epics) | `.claude/skills/coordinate-epic/SKILL.md`, "Dispatch by label" |

Every refusal, label check and "did it post" guard is in `tools/factory.py`,
not in a prompt, so it holds whatever the model does. Its tests are
`test/test_tools/test_factory.py`. Comments carry hidden markers
(`<!-- factory:review -->`, `<!-- factory:rework -->`) because review and
rework both post as `claude[bot]`.

## What the action does that we rely on

The workflows depend on these behaviours of `anthropics/claude-code-action`
at the pinned SHA (`4411a9e9`, v1.0.290). Each was read in its source, and
three of them caused the worst defects found in review on #521. **When
Dependabot moves the pin, re-read each file below at the new SHA before
merging,** and update this list.

| Behaviour | What it means here | Source |
|---|---|---|
| A session runs in **auto mode** unless `allowed_bots` or `allowed_non_write_users` is set; in auto mode `--allowedTools` only steers a classifier | Rework and retro pass `--permission-mode default`, so their tool list is a hard list | `src/modes/permission-mode.ts`, `src/modes/agent/index.ts` |
| On any PR event, `.claude`, `.mcp.json`, `CLAUDE.md`, `AGENTS.md`, `.husky` and other paths are replaced with the base branch's copies before Claude runs, and left unstaged | Rework must never stage them; its post-step fails if a push touches them | `src/github/operations/restore-config.ts` (`SENSITIVE_PATHS`) |
| Project settings and every project MCP server load (`enableAllProjectMcpServers`) | Every Claude step passes `--strict-mcp-config` and denies the desk tools `.claude/settings.json` allows | `base-action/src/setup-claude-code-settings.ts`, `base-action/src/parse-sdk-options.ts` |
| The app token refuses a workflow whose file differs from the default branch's, and the action then returns success with no session | A PR that edits a Claude workflow cannot run it; guards pass only when `conclusion` is empty and the file differs | `src/github/token.ts`, `src/entrypoints/run.ts` |
| The `conclusion` output is written only after a session ran, or on cancel | An empty `conclusion` is the skip signal the guards read | `src/entrypoints/run.ts` |
| Pushes and comments use the Claude app token, which starts other workflows; `github_token` input skips the app token entirely | Rework's push starts Verification and its `@claude review` starts a review; triage's writes (workflow token) start nothing | `src/github/operations/git-config.ts`, `src/github/token.ts` |
| The app token gets `contents`, `pull_requests` and `issues` write only | Retro adds `additional_permissions: actions: read` for `gh run` | `src/github/token.ts` (`DEFAULT_PERMISSIONS`) |
| Bots are refused unless named in `allowed_bots`; users need write access unless `allowed_non_write_users` (with `github_token`) | Review names `claude` so rework and retro can ask for reviews; triage uses `'*'` with read-only tools | `src/github/validation/actor.ts`, `src/github/validation/permissions.ts` |

## What GitHub does that we rely on

GitHub's own behaviour, as the workflows and `tools/ci_changes.py` depend on
it. Two of these were found the hard way, each fixed in its own PR, so a row
here names where it was seen.

| Behaviour | What depends on it | Seen |
|---|---|---|
| A `pull_request` run tests `refs/pull/<n>/merge`: the PR merged into its base as the base was then, not the head alone | The merge skip holds only when the head already contains main's `before` | GitHub docs; the reasoning in `merge_coverage()` |
| Once a PR merges, its runs' `pull_requests[]` comes back empty, so a run cannot say what base it tested | The merge skip uses the push's `before` instead | Run `46529470932` read `base=none` on #521's merge; fixed in #522 |
| `commits/<sha>/pulls` finds the PR behind a squash or rebase merge commit | The merge skip finds the PR's run from main's commit | #521, #522, #524 merges |
| A push event's `before` is the branch tip just before the push | The merge skip's ancestor check | #522, #524, #526 merges ran light |
| Workflow expressions cannot trim, split or match patterns; `startsWith` misses a leading space | Comment triggers use `contains` for people, exact match only for bots | Run `46541029799` skipped ` @claude review`; fixed in #525 |
| Writes made with `github.token` start no workflows; writes with an app token or a deploy key do | Rework's push starts Verification; version-sync's bot commit starts a run that `changes` turns away | `verification.yml` and `version-sync.yml` headers |
| `issue_comment`, `schedule`, `workflow_run` and `workflow_dispatch` run the workflow file from the default branch | A fix to a comment-triggered workflow is testable only after merge | #516, #517 |
| A PR with merge conflicts starts no `pull_request` run | `claude-rework` does nothing on a conflicted PR until it is resolved | GitHub docs |
| A run's logs cannot be read until the run completes | `tools/run_wait.py` waits before reading the sizing line | Run `46532154006` |
| `contents/<path>?ref=<ref>` with `Accept: application/vnd.github.raw` returns the file as it was at `ref` | Base copies of `verification.yml` and the package files | `fetch_bases()`; #524's checks |

`tools/ci_changes.py --replay-push <sha>` classifies a past merge with the
same code and the same lookups CI uses. Run it on a real merge before changing
any row above.

Two limits worth knowing. GitHub starts no `pull_request` run on a PR with
merge conflicts, so `claude-rework` does nothing there and the label stays
until the conflict is resolved and the label added again. A retro that adds to
its open PR asks for a fresh review itself, since the review does not run on
pushes.

`make lint-workflows` runs zizmor and actionlint over `.github/`; the few
ignores carry their reason on the line they excuse. Verification runs both
at the versions pinned in `verification.yml`, which may be newer than the
Arch packages installed locally; CI is the version that counts.

`tools/factory_dryrun.py` runs a workflow's own prompt and tools through the
local `claude` against a real PR or issue, with every GitHub write captured
instead of sent. A workflow that edits `.github/workflows/` cannot run its
action before it reaches main, so this is how a change to one is checked
before its PR.

