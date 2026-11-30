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
| Review | A PR into main opens or leaves draft; `@claude review`; the `claude-review` label | One advisory comment against AGENTS.md and the linked issue. The run fails if no comment was posted. | Nothing | Reads it, merges | One run per PR at a time |
| Rework | The operator adds `claude-rework`. Never on an `epic/*` branch. | Fixes the findings in the latest review, minus any the operator struck in a comment (`skip 2, 3`). Nits only if trivial. Fast local checks, then push. | Verification CI on the push, then a fresh review | Labels again. The third rework on one PR is refused and the PR labelled `ready-for-human`. | The label is removed when the run starts |
| Implementer | The coordinator dispatches each sub-issue labelled `ready-for-agent`, after the operator approved the sliced epic. At most 2 at once. | Builds the slice in its own worktree and runs the slice gate | The coordinator's critic review, then a merge into the epic branch | The Closing Ticket's bench day, the epic's PR into main | `ready-for-agent` becomes `in-progress` at dispatch; one worker per sub-issue |
| Retro | Weekly (Monday), or run by hand | Reads the week's merged PRs, reviews, rework and CI runs. Opens at most one PR of changes to the repo's instructions (AGENTS.md, `.claude/` skills and agents). First, a script step keeps one issue open while the actionlint or zizmor pin in Verification is behind its latest release, past the 7-day cooldown, and closes it when they are current. | A review on that PR | Merges or closes it | Adds to the retro PR still open |
| Triage | A new issue opened by someone other than the operator with no parent epic, or the `triage` label | One of `needs-info`, `ready-for-human`, `wontfix` or `duplicate`, and one comment with the evidence. Never `ready-for-agent`: the label is checked against that list before it is applied. | Nothing | Decides what gets built | One run per issue |
| Failure filing | A factory run fails | Files the run link and log tail, or comments on the open `factory-failure` issue | Nothing | Fixes the factory | One open failure issue |

## Brakes

- **Automated checks:** Verification CI on every push, and the slice gate for implementer runs.
- **Automated review:** the review task on PRs into main, and the coordinator's critic review on every slice. Both use the repo's `code-reviewer` definition.
- **Human review:** the operator merges every PR. No cloud task merges, labels work `ready-for-agent`, or edits the operator's local memory. Only the coordinator labels `ready-for-agent`, and only on an epic the operator approved.

Each new trigger starts throttled: rework only on the operator's label, two
implementer runs at once, retro once a week.

## Where it lives

| Task | File |
|---|---|
| Review | `.github/workflows/claude-review.yml` |
| Rework | `.github/workflows/claude-rework.yml` |
| Retro | `.github/workflows/claude-retro.yml` |
| Triage | `.github/workflows/claude-triage.yml` |
| Failure filing | `.github/workflows/factory-failure.yml` |
| Implementer | `.claude/skills/coordinate-epic/SKILL.md`, "Dispatch by label" |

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

