# Contributing to protoR2

Thank you for your interest in contributing. protoR2 is safety-critical
firmware for a 20 kg wheeled robot. Quality, clarity, and traceability are not
optional here — they are part of the deliverable.

This document covers:
- Commit message format (Conventional Commits)
- Branch strategy
- Pull request checklist
- Code standards summary
- What never goes in a commit

For project-specific terms and abbreviations (for example `RobotState`, NVS,
Marcduino, SBUS, AP/STA), see `docs/terminology.md`. For resolved project
language decisions and status wording, see `GLOSSARY.md`.

Issue labels live in `.github/labels.yml` and are split into domain labels and
work-type labels. Keep new issues and PR notes in that same vocabulary.

## Getting started

For a new clone, run the setup wizard to configure your build environment:

```bash
make setup
```

This writes `user.mk` (gitignored) with your OTA IP, USB upload port, and audio
backend choice. Run `make help` to see all available targets.

Use the Makefile for firmware build and upload commands. It selects the isolated
PlatformIO core directory required by each chip target; bare `pio run` can swap
incompatible Arduino toolchains in place. Install `make` rather than bypassing
that selection for `artoo_esp32` or `firebeetle2`.

---

## Working with AI agents

This project uses AI coding agents extensively, and human and agent
contributors follow the same rules below. The canonical, model-agnostic
policy for agents — workflow, subagent orchestration, the MemPalace memory
protocol, verification-status labels, and the branch/commit invariants
referenced throughout this document — lives in [`AGENTS.md`](AGENTS.md) at
the repo root. This document doesn't duplicate that policy; if something
here and `AGENTS.md` ever disagree, `AGENTS.md` wins.

---

## Commit message format — Conventional Commits

Every commit in this repository follows
[Conventional Commits 1.0.0](https://www.conventionalcommits.org/en/v1.0.0/).

### Structure

```
<type>(<scope>): <short description>

[body — what and why, not how. Wrap at 72 characters.]

[footer(s) — BREAKING CHANGE:, Closes #n, Refs #n]
```

The short description must be:
- Imperative mood ("add", "fix", "remove" — not "added", "fixes", "removed")
- Lowercase
- No trailing period
- 72 characters or fewer including the `type(scope): ` prefix

### Types

| Type | Use for | Version effect |
|---|---|---|
| `feat` | New user-facing feature | MINOR bump |
| `fix` | Bug fix or safety correction | PATCH bump |
| `feat!` / `fix!` | Feature/fix with breaking change | MAJOR bump |
| `refactor` | Code restructure, no behaviour change | none |
| `test` | Add or fix tests | none |
| `docs` | Documentation, comments, README, plan | none |
| `chore` | Build config, deps, `.gitignore`, CI | none |
| `style` | Formatting only (clang-format pass) | none |
| `perf` | Performance improvement, no behaviour change | none |

A breaking change is anything that requires changes to hardware wiring, breaks
the REST API, renames an NVS key, or changes the heartbeat protocol before the
dome fork is updated. It must be declared with either:
- `!` after the type: `feat!(drive): rename speed field to spd_raw`
- Or a `BREAKING CHANGE:` footer in the body

### Scopes

Always include one:

| Scope | Covers |
|---|---|
| `drive` | DriveTask, hoverboard UART, failsafe |
| `sbus` | RCInputTask, the RC receivers (SBUS, PWM) |
| `failsafe` | Any of the five Failsafe Layers, estop, TWDT |
| `dome` | DomeLinkTask, bidirectional serial, heartbeat |
| `astropixels` | protoR2astropixels, the Dome Controller firmware in this repository |
| `audio` | AudioTask, AudioDriver, DY-SV5W, track mapping |
| `servo` | ServoTask, arm servos, LEDC PWM |
| `web` | Web server, REST API, web UI, SSE |
| `nvs` | NVS config, Preferences, boot sequence |
| `wifi` | AP/STA, OTA, network manager |
| `hw` | Hardware config, pin map, PCB trace results |
| `plan` | Firmware plan document, architecture decisions |
| `test` | Test files, mocks, test infrastructure |
| `ci` | platformio.ini, static analysis, build flags |

### Examples

```
feat(sbus): a puppet string moves a Part in proportion to its RC stick (#442)

An RC Map entry whose action is puppet_part and whose payload is a Part id.
Half the stick's travel spans the Part's close-to-open throw; a released
stick commands the close end. Nothing moves until the stick does: a string
takes a baseline on its first frame and engages past 5% of the throw, so a
save, a boot, an estop clearing or a signal gap moves no Part. Targets go
out on a 1% step at most once per ServoTask frame, never into the last four
servoCmdQueue places, and a target extending a move in progress waits for
it to arrive (ServoTask plans every move from rest). SERVO_CMD_PUPPET is
dropped on an Output the dial or a Find by Moving run holds. A latched estop
lets a string go. Strings never touch a drive or dome-speed binding; a
channel stays one binding, so a control is a string or a cue, never both.
```

```
fix(failsafe): set sbusSignalLost=true as boot default

Previously defaulted to false, allowing web API drive commands before any
SBUS frame was confirmed. This is a safety regression — the droid could be
driven before the RC system is confirmed present.

Boot default is now true; clears on first valid SBUS frame only.
```

```
feat(hw)!: confirm UART1 drive pins from PCB trace — update config.h

BREAKING CHANGE: PIN_DRIVE_TX and PIN_DRIVE_RX now have confirmed
values from Phase 0 PCB trace. TBD placeholder values are removed.
Any build relying on the old TBD compile-error guards will fail differently.

PIN_DRIVE_TX = 16
PIN_DRIVE_RX = 17
```

```
docs(plan): mark dome fork implementation complete (Section 3)

Dome-side body link protocol fully implemented in
mattiasbrandt/AstroPixelsPlus. 95%+ plan alignment confirmed.
Two minor acceptable deviations documented in Section 3.5.
All Phase 0 dome items closed.
```

### What is NOT acceptable

```
fix stuff
update
wip
asdf
.
fixed the bug
made it work
```

These will not be accepted in a pull request.

---

## Branch strategy

Through the `v1.0.0` release, protoR2 used a phase-oriented branch model:
all work for a development phase landed on a single long-lived
`phase/vX.Y.Z` branch, merged into `main` (non-fast-forward, PM-approved) at
phase completion. That model is retired as of `v1.0.0` — documented below
only as history, not current practice.

```
main
└── phase/v1.0.0        ← phase branch (v1.0.0 and earlier work, historical)
    ├── (feat commits)
    └── (fix/docs/chore commits)
```

**Current model (post-`v1.0.0`): short-lived feature branches.** Branch off
`main`, PR back into `main`, delete after merge. Multiple independent
branches may coexist — there's no "one active line of work at a time"
constraint anymore. `AGENTS.md`'s "Branch model" section is canonical for
full detail; summary here:

### Branch naming

| Branch | Purpose |
|---|---|
| `main` | Stable, released state. Tagged at every version. Substantive changes land only via a Mattias-approved PR merge; docs, chore, and agent-facing maintenance commits may land directly. |
| `feature/<what>` | New user-facing functionality. |
| `fix/<what>` | Bug fixes. |
| `refactor/<what>` | Code restructuring, no behavior change. |
| `chore/<what>` | Build config, deps, CI, tooling. |
| `docs/<what>` | Documentation only. |
| `epic/<name>` | Rare multi-ticket effort tracked by one epic issue. Sub-issue slices commit directly to the branch (no per-ticket PRs); the branch merges to `main` via one PM-approved PR at epic closure, with optional PM-called milestone merges. Not a phase revival — scoped to one epic issue. |
| `exp/<topic>` | Exploratory or speculative work. Start here if you're not sure where your contribution fits. Never merged directly to `main`. |

`phase/vX.Y.Z` and `dev` branches are retired as of `v1.0.0`. Releases are
small and frequent: `main` is tagged per semver as merged work accrues — no
umbrella releases accumulating months of features.

### Merge strategy

"Rebase and merge" into `main` for feature-branch PRs — matches the
historical linear/no-merge-commit pattern. (The one-time `phase/v1.0.0` ->
`main` merge used "Create a merge commit" instead, specifically to satisfy
the non-fast-forward invariant for that historical branch; that mechanism
doesn't apply to ongoing feature-branch PRs.)

### Current practice

In practice, protoR2 is maintained solo, with AI coding agents doing much
of the implementation work under human review directly on feature branches.
Mattias approves and merges every PR into `main`, unconditionally — no
agent self-merge regardless of how low-risk a change appears.

If you're an external contributor: fork the repository, branch from
`main`, and open a PR against it. `main` is protected. After your work is
merged, your branch will be deleted.

### Pushing branches

Pushing a branch you own (`feature/`, `fix/`, `refactor/`, `chore/`, `docs/`,
`test/`, `exp/`, or a `gh issue develop` branch) needs no approval, and is
encouraged: commits that exist only in one local worktree have no backup, and
origin is the backup. A push to a branch you own triggers no workflow —
`verification` and `dependency-review` run on pull requests into `main`,
`verification` also on pushes to `main` and to `epic/**` branches, `version-sync`
and `auto-release` on pushes to `main`, `release` on `v*.*.*` tags — so it
consumes no CI and publishes no project state. `verification` and `release` can
also be dispatched by hand on any branch; a dispatched `release` is a dry run
that builds and stages the images and never publishes.
Pushing to a shared integration branch, opening or merging a PR, and pushing a
tag by hand each need explicit operator approval; pushing to `main` or
self-merging a PR never happens. CI tagging `main` after an approved merge is
not a person pushing a tag — see "Versioning and releases". (An earlier blanket
"nothing is pushed until the operator says so" broke on the workflow's own first
step, `gh issue develop`, which is itself a remote write — a rule the prescribed
workflow breaks gets read loosely.) The repo is public:
pushed work is world-visible before review, an accepted trade against losing it.

### Commit scope

All commits use Conventional Commits format with a scope (see "Scopes"
above): `type(scope): summary`. Through `v1.0.0`, that scope also carried a
phase/task tag — `type(phase:vX.Y.Z/T<NN>): summary` — visible throughout
this repo's git history through that release if you need a reference. That
token is dropped entirely going forward; the post-`v1.0.0` commit scope is
just the plain Conventional Commits form above, using the domain scopes from
the "Scopes" table.

---

## Pull request checklist

Before opening a PR from your branch to `main`, confirm the items that apply. These are risk-scaled per `AGENTS.md`'s
verification policy, not a flat checklist every PR must clear in full: a
docs-only or copy change needs inspection, not a full test run; a
change touching a failsafe layer, protocol parsing, or shared state needs
the full build/test/check pass below. When in doubt, scale up.

**Builds** — required for any firmware source change
- [ ] `make build BUILD_ENV=<affected-env>` completes successfully (for example,
  `artoo_esp32` or `firebeetle2`; project-source build flags include `-Werror`)

**Tests** — required when safety, protocol parsing, shared state, config
persistence, or JSON/API contracts are touched (see `AGENTS.md`
"Verification and Reporting" for the full rule)
- [ ] `make test` (native), `make test-web` (web behaviour) and `make test-tools`
  (tooling) pass. There is no on-device suite.
- [ ] The local native and web suites do not run per change (#464,
  `tools/suite_pause.py`): `make test` and `make test-web` return at once, a
  second reviewer's read of the diff stands in for them. On a pull request
  into `main`, CI runs the web and tooling tests every time, and the native
  tests when the pull request changes anything but Markdown or `LICENSE`

**Drift checks** - CI fails a pull request on any of them
- [ ] The `make check-*` drift targets `.github/workflows/verification.yml` runs
  (`make check-action-drift` after any registry or RC token change) and
  `tools/check_build_budgets.py` pass

**Verification status**
- [ ] PR notes classify verification using the project labels:
  `software-verified`, `controller-upload-verified`, `full-hardware-verified`,
  `partial`, or `full-hardware-required`
- [ ] If hardware validation is deferred, blockers and remaining checks are stated
- [ ] Public-facing docs use evidence phrases such as "Automated checks are passing"
  or "Tested on an ESP32 controller" rather than internal verification labels

These labels describe evidence, not readiness to merge. A PR is not held open for
droid-hardware confirmation: state what is unproven with `partial` or
`full-hardware-required` and land it. Anything real droid operation turns up is
ordinary follow-up work. Safety invariants are still proven to the maximum the
available hardware allows, and any gap is named.

Do not use "bench verified" or "bench-tested" as a status. It is ambiguous: a
green build is `software-verified`; an ESP32 upload plus runtime smoke check is
`controller-upload-verified`; integrated subsystem testing is
`full-hardware-verified`.

Regression troubleshooting policy (parser/protocol iterate-fix loops):
- Precedence: this policy overrides any implied expectation to author/update tests on every micro-change.
- Each iteration must still run a fast relevant verification step (targeted existing test, focused build, or runtime probe).
- Add/update tests at confirmed-fix commit boundaries, for safety-critical behavior changes, and when a larger feature/task slice is completed.
- For larger feature implementations, tests must be kept up to date before marking work complete.

SBUS/RMT spec compliance gate:
- For any change touching SBUS parsing, SBUS framing/flags/timing acceptance, or ESP-IDF5 RMT behavior, review these docs before coding:
  - `docs/spec-sheets/rmt-esp32-idf5.md`
  - `docs/spec-sheets/sbus-protocol.md`
  - `docs/spec-sheets/hotrc-ds650-radio.md` (when HOTRC profile behavior is in scope)
- Resolution order: RMT driver-level -> SBUS protocol-level -> HOTRC profile-level.
- If a required value is unresolved, mark it `UNKNOWN` and stop dependent implementation changes instead of guessing.
- Do not reopen previously rejected parser mechanisms unless new contradictory telemetry is captured.

**Static analysis** — required for firmware source changes
- [ ] `pio check` — no high or medium severity findings
- [ ] Any `pio check` suppression or analysis-only build flag in `platformio.ini` has an inline comment explaining rationale and scope (no broad/global suppressions unless unavoidable)

**Code style** — required for firmware source changes
- [ ] `clang-format -i` (the repo's `.clang-format`) applied to the changed `.cpp` and `.h`
  files under `src/` and `include/`; CI does not run it
- [ ] All new functions have a header comment (see "Code standards summary" below)
- [ ] No inline `//TODO` items that disable or bypass safety logic

**Safety**
- [ ] If the change affects any failsafe layer, the body of the commit explains
  which layer and how the behaviour changes
- [ ] No `portMAX_DELAY` in real-time tasks (use timeout 0 for queue sends)
- [ ] No `new` / `malloc` inside task loops
- [ ] New `constrain()` calls on any new external inputs (SBUS, web API, serial)

**Git hygiene**
- [ ] Commit messages follow Conventional Commits format
- [ ] No credentials in any file
- [ ] No `config.h` TBD placeholder values replaced with guesses
- [ ] If the branch or the pull request's title carries any `feat` (or a
  breaking change): `CHANGELOG.md` updated in the `[Unreleased]` section. This
  is load-bearing, not tidiness — merging it releases a minor or major version,
  and an empty `[Unreleased]` fails that release (see "Versioning and
  releases"). Verification's `changelog` job fails the pull request on it
  first. A `fix`-only branch needs
  no entry: its release notes are generated from the commit subjects

**Breaking changes**
- [ ] If this is a breaking change: `BREAKING CHANGE:` footer in commit body
- [ ] If NVS keys are added/renamed: documented in commit body and CHANGELOG

---

## Code standards summary

The rules below are the standard — apply them to all new and changed code:

**Comments** — every non-trivial function has a header comment explaining what
it does, why it exists, which task calls it, and a reference link if applicable.
Inline block comments use the three-level indent pattern (what / why / detail).

**FreeRTOS** — always measure stack high-water mark in development. All reads
and writes to shared `RobotState` fields use `portMUX`. Queue sends from
real-time tasks use timeout 0 (non-blocking). Core assignment is documented
in each `xTaskCreatePinnedToCore()` call.

**Memory** — no dynamic allocation (`new` / `malloc`) inside task loops. All
buffers are statically sized. Free heap is monitored by the `SafetyMonitor` task
(`src/tasks/safety.cpp`).

**Defensive** — bounds-check every buffer write. `static_assert` for
compile-time invariants. `constrain()` on all external inputs before use.

**Logging** - through the `PA_LOG_ERROR` / `WARN` / `INFO` / `DEBUG` macros
(`include/logging.h`), which print `[<millis>][<E|W|I|D>][<tag>] <message>`.
Per-frame verbose logging gated by a `#ifdef PA_VERBOSE_<TASK>` build flag
(for example `PA_VERBOSE_DRIVE`).

---

## What never goes in a commit

| What | Why |
|---|---|
| WiFi credentials | Use `src/secrets.h` (listed in `.gitignore`) |
| Real GPIO values replacing TBD in `config.h` as guesses | Must be confirmed by Phase 0 PCB trace — wrong values destroy hardware |
| Code that doesn't compile | Breaks every other contributor's build |
| `//TODO` that disables or bypasses safety logic | Safety is not optional |
| Commit messages like `"fix stuff"`, `"wip"`, `"."` | History is permanent — treat it accordingly |
| Binaries, `.elf`, `.bin`, `.map` | Generated by build; ignored via `.gitignore` |
| `.pio/` build cache | Large, generated, ignored via `.gitignore` |

---

## Versioning and releases

protoR2 uses [Semantic Versioning 2.0.0](https://semver.org/).

**A merge to `main` releases itself.** Nobody tags by hand.
`.github/workflows/auto-release.yml` runs on every push to `main`, reads the
Conventional Commits since the last release tag, and applies the "Version
effect" column of the type table above. A patch is tagged on the push. A minor
or major waits for a green Verification of the commit it tags, and is tagged
when that run completes; while Verification on `main` is red, none is cut:

| What landed | What happens |
|---|---|
| Any `feat!`/`fix!`, or a `BREAKING CHANGE:` footer | MAJOR release |
| Any `feat` | MINOR release |
| Any `fix` | PATCH release |
| Only `docs`, `chore`, `refactor`, `test`, `style`, `perf` | No release — and no failed run |

A merge that is not a release is a normal outcome, not an error. The strongest
effect in the range wins, and the range runs from the last release tag rather
than from the last push, so a `docs`-only merge followed by a `fix` releases
both together.

This exists because the practice had drifted from the policy: every tag in the
repository was `x.y.0` and three releases in 17 days were all epic-sized, while
193 `fix:` commits since `v1.0.0` — defects that were live on shipped images —
reached `main` and stopped there (#285).

### The two tiers

| Tier | Tag shape | Release notes | Artifacts |
|---|---|---|---|
| **Patch** | `vX.Y.Z` with `Z > 0` | Generated from the commit subjects in the range. Terse and clearly machine-written. | None. The source tag only. |
| **Minor / major** | `vX.Y.0` | The curated `CHANGELOG.md` section, in maker voice. | Per board: the firmware and filesystem images an update uses, the blank-board parts (bootloader, partition table, `boot_app0`) and a manifest of every file's flash address, size and SHA-256. `SHA256SUMS.txt` over all of them. |

A minor or major also retakes the README's page pictures from the commit it
tagged and commits them to `main` (#480). A patch leaves them alone.

A fix should reach people quickly, and rebuilding every board's image for a
one-line change should not gate that. A patch release therefore carries no
binaries, and its notes say so in as many words — an empty release otherwise
reads as a broken one. The tier is decided by the tag alone: semver says a
patch release is the only kind with a non-zero `Z`.

### Writing the release notes

For a **patch**, write a good commit subject. That is the release note; there is
no `CHANGELOG.md` entry, and `version-sync.yml`'s bot commits are filtered out.

For a **minor or major**, write the operator-facing prose under
`## [Unreleased]` in `CHANGELOG.md` as you work, in the maker voice of
`docs/ui-copy-voice.md`. At release time CI renames that heading to
`## [X.Y.Z] - <date>`, commits it, and tags that commit — so you never have to
predict the version number. **An empty `[Unreleased]` fails the release** rather
than publishing a bare heading: a feature reached `main` with nothing written
about it, and stopping is the better outcome.

Before a **minor or major** reaches `main`, run `make outdated`: it lists every
PlatformIO platform and library pin, and PlatformIO itself, beside its newest
release.

A hyphenated tag (for example `v1.1.0-rc.1`) is published as a prerelease and
never becomes the repository's "Latest" release. Prereleases are still cut by
hand, with operator approval, as is any other tag pushed by a person:

```bash
git tag -a v1.3.0-rc.1 -m "v1.3.0-rc.1 — short summary"
git push origin v1.3.0-rc.1
```

### Release noise

One release per merge means several a day during an epic. That is the intended
trade. If it gets too loud, the lever is batching commits into one pull request
— not a manual gate, which is what created the problem in the first place.

---

## References

- [Conventional Commits 1.0.0](https://www.conventionalcommits.org/en/v1.0.0/)
- [Semantic Versioning 2.0.0](https://semver.org/)
- [Keep a Changelog 1.1.0](https://keepachangelog.com/en/1.1.0/)
- [PlatformIO Unit Testing](https://docs.platformio.org/en/latest/advanced/unit-testing/)
- [PlatformIO Static Analysis](https://docs.platformio.org/en/latest/advanced/static-code-analysis/)
- [ESP32 FreeRTOS SMP Guide](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-guides/freertos-smp.html)
