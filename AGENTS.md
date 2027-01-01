# AGENTS.md

Agent-focused instructions for the `protoR2` firmware repository.

This file is the model-agnostic canonical instruction source for mixed-agent
workflows. It outranks the Claude adapter (`.claude/CLAUDE.md`), the agent
definitions under `.claude/agents/`, and any orchestration text pasted into an
epic issue. Material an agent needs only on some paths lives under
`docs/agents/` and is reached from "Agent skills" and "Disclosed references" at the end.

## Project Context

- Project: `protoR2` (ESP32 droid control system for MK4 astromech droids, two
  firmwares: protoR2 on the Body Controller, which leads the droid, and
  protoR2astropixels on the Dome Controller, which runs the dome's own parts; ADR 0072)
- Build system: PlatformIO (`artoo_esp32` and `firebeetle2` firmware targets +
  `native` tests)
- Dome firmware: protoR2astropixels, built in this repository and in development. It
  replaces the companion `mattiasbrandt/AstroPixelsPlus`, which the Dome Controller runs
  until it ships

The shell on this bench is zsh. Quote a glob (`--include='*.cpp'`). An unquoted `$var` does not word-split. `=word` is equals-expansion, so write `echo '======'`. `git rev-parse --short` takes one revision.

## Source of Truth Files

- Public planning baseline (commit/push allowed): `docs/status.md`, `docs/goal.md`.
  These two carry no agent/tool/model wording ("agent", "LLM", "model",
  "Copilot", "Claude").
- Project language decisions: `GLOSSARY.md`; architecture decisions: `docs/adr/`.
  An operator's rejection of a word is recorded the day it is made, in
  `GLOSSARY.md` Flagged Ambiguities or in an ADR.
- Operator intent and design source (local only, never commit/push):
  `tasks/research-r2d2-*` — the operator's own curated statement of what
  protoR2 should become, carrying dated operator decisions, a source-verified
  findings pass, a ranked recommendation list and 23 reference screenshots.
  **For what protoR2 should do it outranks the code; for what protoR2 does
  today the code outranks it.** See "Planning Mode".
- Other internal planning/agent working docs (local only, never commit/push):
  `tasks/**`
- RC diagnostics/mapping contract: `docs/api.md` ("GET /api/rc", "GET /api/rc/map",
  "POST /api/rc/map")
- Hardware truth: `docs/pin_map.md`, `include/config.h`
- Shared state truth: `include/robot_state.h`
- Action registry: `docs/action-registry.yaml`
- Droid parts catalog: `docs/droid-parts.yaml`
- Component Registry and each product's project facts (its spec sheet, wiring
  card, notes): `docs/products.yaml`. It generates
  `include/component_registry.inc` and Wiring's product cards; edit the YAML,
  never the generated files. The spec sheets under `docs/spec-sheets/` below
  hold vendor and community facts only; what the project does with a product
  goes in its `notes:` there
- Operator-facing copy voice: `docs/ui-copy-voice.md`
- REST API contracts: `docs/api.md`
- Core error-signalling conventions: `docs/core-error-signalling.md`
- Crash/coredump + heap troubleshooting procedures: `docs/troubleshooting.md`
- Soak harness operation, its Soak Drivers and its verdict/exit-code contract:
  `docs/soak.md` (the contract itself is ADR 0035)
- SBUS protocol truth: `docs/spec-sheets/sbus-protocol.md`
- ESP-IDF5 RMT driver truth: `docs/spec-sheets/rmt-esp32-idf5.md`
- HotRC DS-650 product truth: `docs/spec-sheets/hotrc-ds650-radio.md`
  (supersedes `docs/spec-sheets/hotrc-sbus-spec.md`, kept as the older summary)
- Teeces / JawaLite truth: `docs/spec-sheets/teeces-dome-lighting.md`
- PCA9685 / I2C PWM expander truth: `docs/spec-sheets/pca9685-servo-expander.md`
- Sabertooth / SyRen packet serial truth: `docs/spec-sheets/sabertooth-syren-packet-serial.md`
- Flipsky VESC / VESC UART truth: `docs/spec-sheets/flipsky-vesc-foot-drive.md`
- Hoverboard hacked-firmware truth (EFeru FOC and RoboDurden Gen2.x): `docs/spec-sheets/hoverboard-hacked-firmware-foot-drive.md`
- Xbox controller / XInput, GIP and Bluetooth HID truth: `docs/spec-sheets/xbox-controller-input.md`
- ExpressLRS / CRSF truth: `docs/spec-sheets/elrs-crsf-radio.md`
- Pololu Maestro / Maestro serial truth: `docs/spec-sheets/pololu-maestro-servo-controller.md`
- DFPlayer Mini / DFPlayer serial truth: `docs/spec-sheets/dfplayer-mini-sound.md`
- DY-SV5W / DY UART truth: `docs/spec-sheets/dy-sv5w-sound.md`
- ISDT ESC70 / dome ESC RC PWM truth: `docs/spec-sheets/isdt-esc70-dome-esc.md`
- SparkFun MP3 Trigger / MP3 Trigger serial truth: `docs/spec-sheets/mp3-trigger-sound.md`
- CHIRP Audio Trigger / CHIRP serial truth: `docs/spec-sheets/chirp-audio-trigger-sound.md`
- AstroPixels product and AstroPixelsPlus firmware truth:
  `docs/spec-sheets/astropixels-dome-controller.md`; protoR2astropixels's design:
  `docs/adr/0072-the-dome-runs-protor2astropixels-from-this-repository-and-the-body-web-is-its-main-web.md`
- Long-term project memory: MemPalace — see "Memory" below
- Espressif MCP servers (repo-level): `espressif-documentation`, `esp-component-registry`
- Project custom subagent definitions: `.claude/agents/*.md`
- Project reusable skills: `.claude/skills/*/SKILL.md`

## Effort Policy (Non-Negotiable)

Binding on every agent in this repo — implementers, reviewers, coordinators and
subagents alike. Operator decision, 2026-08-22, after two worker slices were
rejected for defects that all traced to self-rationed effort.

**You have no token budget to manage, no efficiency target, and no deadline.**
Nobody measures your speed, your tool-call count, or your brevity. Finishing
fast with shallow work is a failure; taking four times as long and getting it
right is a success. Never ration your own effort.

Concrete forms this rationing takes. Each has caused a real defect here:

- **Read the source of truth, every time.** Open the header, the vendor `.cpp`,
  the library source, the live API response. Never hand-write a prototype, wire
  format, API contract or framing convention you could have read. Reading a file
  is never the expensive option, and a guess that happens to be right is luck,
  not engineering. This is the enforcement arm of the "no guessing" rule: if a
  value is unknown, read it or mark it `UNKNOWN` — never fill it with something
  plausible to keep moving.
- **Never swallow an error to keep moving.** `except Exception: pass`, an empty
  `catch`, an ignored return code. On this project those hide exactly the
  failures under test.
- **Never ship a thinner version of what was asked and report it done.** If a
  stated requirement is genuinely blocked, STOP and surface it. Delivering the
  remainder while reporting completion is an automatic reject.
- **Never trim a deliverable because the ticket is long.** The ticket is long
  because the work is real.
- **Never skip verification because it takes time.** The build, the real run,
  the re-read of the diff — the slow check is the one that catches the defect.
- **Work a regression from the last good build, and read what changed upstream.**
  When something that worked now fails, name the last known-good commit or
  binary first, then split the difference on hardware: flash the last-good
  release binary (`gh release download`) and the last-good source built today,
  before forming any theory about code paths. When a dependency moved (a
  component, framework, platform or a pool rebuild that re-resolved one), read
  its changelog **and the full source diff between the two versions** (registry
  archives, `diff -ru`), then check which upstream release that version was
  written against. A one-line changelog entry is a prompt to read the diff,
  never a summary of it. Measured cost, #437 (2026-09-29): hours of hypotheses
  about `esp_wifi_remote` 1.6.5 that one `diff -ru` of the two releases and one
  last-good binary flash answered.

If you are about to write or think *"given token limits"*, *"to be efficient"*,
*"for brevity"*, *"for now"*, or *"a simplified version"*, treat that phrase as
a defect alarm: it means you are about to cut something that was asked for. Do
the full thing instead.

This does not license scope creep. Do the whole of what the ticket asks, and
nothing beyond it — depth within scope, never width past it. For what that
sentence does **not** bound, see "Planning Mode" directly below.

## Planning Mode (Non-Negotiable)

Binding on any session working a `wayfinder:*` ticket, an epic body, or a design
decision about something not built yet. Operator decision, 2026-09-08, after an
audit of #175 found eight of eleven open tickets framed by the current
implementation, and traced it to a stale vendored grilling skill that routed
every design question into a code lookup.

The rest of this file assumes the thing exists. These rules cover the case where
it does not, and they **overrule** any general-purpose planning skill that says
otherwise.

**The code prices a decision. It never bounds one.** Read the implementation to
learn what a choice costs, what it breaks and where it would land. Never read it
to decide what protoR2 *should* do. "It does not work that way today" is a
price tag, never an argument: a question about what the product should do is not
a question of fact, and the codebase can only report what somebody already built.

**Order of authority for what protoR2 should become:**

1. A dated operator decision — an issue comment, an ADR, this file.
2. `tasks/research-r2d2-*`, the operator's design source. Read it before the
   code, in full, screenshots included.
3. `GLOSSARY.md` and `docs/adr/` — the model as it stands. These record decisions
   already taken; they do not fence off decisions not yet taken.
4. The implementation.

Reverse that order for what protoR2 **does today**: the code wins, and the
research is a snapshot of another project taken in August 2026. Where the
research and a later operator decision disagree, the operator decision wins.

**Naming what does not exist is the work, not a guess.** The Effort Policy's
no-guessing rule governs facts about what exists: never invent a pin number, a
wire format or a field name in shipped code. It does not reach proposals. In a
planning ticket, naming a component, a term or a capability protoR2 does not
have yet is the deliverable. Mark it a proposal; never mark it `UNKNOWN`, and
never suppress it because you could not cite a file for it.

**Capability first.** Every planning question opens with what a builder cannot do
today and should be able to, and closes with the current implementation as a note
on cost. A ticket whose first section inventories existing code is written wrong.
A ticket whose specifics are all "A or B" about a surface that already exists is
a polish ticket wearing a planning ticket's clothes.

**Scope.** "Depth within scope, never width past it" bounds a *build* ticket
against its own acceptance criteria. It does not bound a wayfinder map: a map's
scope is its stated **Destination**, and widening that Destination is the
operator's call, made explicitly on the map. Never cite the Effort Policy to
refuse a widening the operator has asked for.

**Use `grill-with-research`** — this repo's planning grill — for every
`wayfinder:grilling` ticket. It composes the maintained `grilling` and
`domain-modeling` skills and carries the rules above. The general-purpose
`grill-with-docs` is not used here: its entire challenge surface is the existing
model, which is the failure this section exists to stop.

## Small Finds Ride Along

Work turns up small defects next to the thing you were sent for: a comment that
lies, a stale name, a missing guard, an off-by-one in a log line, misleading
operator copy. **Fix those in the ticket you already have open** — own commit,
`fix(scope): ...`, named in your status comment. You are holding the context; a
new ticket throws it away and buys it back as a cold start in some later
session, if anyone ever picks it up.

A find earns its own ticket only when it genuinely cannot ride along — at least
one of:

- **It needs a decision that is not yours** — behaviour or API change,
  architecture, a safety invariant, a new dependency, an action-registry rename.
- **It needs its own verification story** — a droid or controller run, a new
  harness, a measurement the bench cannot take here.
- **It touches files this ticket must not touch** — fenced files, another
  worker's concurrent slice, an unrelated subsystem.

None of those hold, fix it now. One holds, write it on the ticket you are
already working (or in the file that owns that truth — see "Where a risk is real
but unmeasurable" below) and carry on. Filing is a decision, not a reflex: a
backlog of one-line tickets costs more to read than the fixes cost to make.

**Who may file:** the operator and the coordinator create tickets. Workers and
sub-agents fix or report — never `gh issue create` on their own initiative.
Filing on the operator's explicit request is always fine. When you think a find
deserves a number, say so in your report and let the operator or coordinator
make the call.

## Verification Scale (Non-Negotiable)

protoR2 is a small hobby project with one known user, the operator. Verification
is sized to that, not to a production product with a support obligation. Operator
decision, 2026-09-04, after epic #206 ended with seven open sub-issues that were all
bench rows, audit bookkeeping and closure steps for one bench day (folded into #274).

The Effort Policy above governs depth *inside* a scope. This section bounds how much
verification scope exists. Where the two seem to pull apart: this section decides
what gets verified, that one decides how honestly each piece is done.

- **An epic's verification tail is one ticket.** Bench rows, soak, audit, budget
  table and closure PR live in one Closing Ticket (GLOSSARY.md). Never a runbook
  ticket per board, never a separate audit ticket, never a separate
  integration-readiness ticket, never a gathering ticket that stays open by design.
- **A device check is tracked in one place.** The executable form of a bench row is
  `tools/bench_rows/<board>.txt`; a ticket points at the sheet and does not restate
  it. The same transcript is never a criterion on one ticket, a row on another and
  a matrix line on the epic.
- **A criterion is written only after checking the bench can measure it today.**
  Before naming an instrument, a counter, a signal or a number in a criterion,
  confirm it exists on this bench and in this firmware. If it does not, the
  criterion is not written; a real but unmeasurable risk goes into the file that
  owns that hardware truth as a note, the way `docs/pin_map.md` carries the
  GPIO 48-52 LDO item.
- **"The criterion says measure X" is not a reason to build a path to X.** Ask first
  whether X is worth measuring on a hobby droid. A bench row earns its place by one
  of three things: a safety invariant the change could violate, a defect this repo
  has actually shipped, or a behaviour that only exists on hardware (a transport, a
  timing, a boot). A cell a native seam test already proves, a second adapter for a
  guard that lives in the shared core, a both-boards duplicate of a board-independent
  behaviour: cut it, and say so.
- **A web test earns its place the same way.** `node:test` coverage under
  `test/test_web/` is sized by the same three: a safety invariant, a shipped
  defect, or a behaviour only the harness can see (abort ownership, a session,
  "this surface does not write"). Copy, order, timing constants and layout are
  not a criterion and do not get a `test()`; the operator is looking at the screen.
- **All boxes ticked closes the ticket.** A ticket whose every criterion is ticked
  closes in the same pass. It does not stay open for one unobtainable number, a row
  nobody can run, or "in case something turns up". The remainder is a one-line note
  where the truth lives, never an open ticket.
- **Bookkeeping is not a criterion.** "Every row executed at least once", "notify
  #n", "every closed ticket appears in the log", "close the runbooks": delete them.
  A checkbox with no product or safety content is not acceptance.
- **What the gate already enforces is not re-listed.** The slice gate runs the
  suites, the build, the budgets and the drift check on every merge. An audit that
  lists them again as criteria is ceremony.
- **Cuts are visible.** When a verification tail is trimmed, the ticket carries a
  short "Cut on purpose" table so the operator can veto a cut. Trimmed is fine;
  hidden is not.

What this does not relax: the safety invariants (Architecture Guardrails above, and
the Safety-Critical Rules in `.claude/CLAUDE.md`) are still proven to the maximum
the bench allows, the slice gate's one-test floor stands, and the critic still reads
the production diff first. It bounds how many tickets, rows and cells exist, not how
truthfully each one is run.

## Memory (MemPalace)

Long-term project memory lives in MemPalace (MCP server plus a user-level
daemon). The protocol — session-start status call, when to search, what to
persist — is `docs/agents/mempalace.md`; follow it. The issue tracker, commits,
`GLOSSARY.md` and `docs/adr/` remain the durable record for anything a reader
must be able to find without the MCP server.

**The wing for this repository is `wing_protoartoo`** - searches, diary entries
and KG writes name that wing, from the primary checkout and from every `../wt-*`
worktree alike, never a wing derived from the directory you happen to be in. The
convention on this machine is `wing_<project>` (`wing_mattias`, `wing_dotfiles`,
`wing_work`); the bare form `protoartoo` is not a wing and neither is
`protoArtoo`, which case-sensitively matches nothing and returns "No results
found" rather than an error. The wing keeps the project's old name until it is
renamed outside this repository. The older `protoartoo` and `wing_wt_*` wings were
merged into `wing_protoartoo` on 2026-09-17; nothing needs re-mining.

**Writes are refused, and that is expected.** The MemPalace daemon holds the
palace's single writer lease for its whole lifetime, and the lease is
palace-wide, so it binds every worktree: `mempalace_add_drawer`,
`update_drawer`, `diary_write` and `kg_add` return JSON-RPC `-32001` *"Peer MCP
writer active; this server is read-only for mutating tools"*. Reads and the
logstream tools are unaffected, and the hook auto-save still works because it
routes through the daemon's own queue. Do not retry, do not shell out to the
CLI, do not work around it: note once in the report that a write was refused,
and put what must survive on the sub-issue, in `GLOSSARY.md` or in `docs/adr/` -
where it outlives a palace entry anyway.

If `mempalace_status` errors, skip every MemPalace step for that session and say
so once in the report. Probing the CLI, retrying, or working around it is out of
scope.

## Action Registry

All robot actions, API endpoints, SSE events, and RC-bindable targets are defined in
`docs/action-registry.yaml`. That file is the source of truth for naming and the
authoritative reference when adding, renaming, or cross-referencing any action.

## Architecture Guardrails

- FreeRTOS split: Core 1 real-time, Core 0 network/web/OTA
- Cross-core `RobotState` access must use `portMUX` critical sections
- Queue sends in real-time paths should be non-blocking (`timeout 0`)
- No dynamic allocation in task loops after `setup()`
- Web handlers never touch hardware directly; they validate + route through
  queues/state update paths
- Extend existing setup/config/status/dashboard surfaces; do not create parallel
  configuration/debug pages for same domain
- Network is optional and never load-bearing (ADR 0032): a network fault never
  restarts the controller or degrades a droid function; `requestSystemRestart`
  keeps operator-initiated callers only
- Board Capability Gates and Build Feature Flags (ADR 0029) are always defined
  as 0 or 1 and tested with `#if`, declared in the `include/*.inc` manifests and
  annotated in the action registry

## Execution Model (Non-Blocking)

For non-trivial tasks:

1. Build a task packet:
  - objective
  - scope boundaries (in/out)
  - acceptance criteria
  - reference files/sections
2. Implement thin slices and verify before expanding scope
3. Trust-but-verify:
  - do not rely only on implementation claims
  - inspect changed files
  - run relevant checks
4. Iterate until acceptance + verification both pass

Wrap-up: when the user says "wrap up" or a close-out variant, follow
`docs/agents/wrap-up.md`.

### Subagent Orchestration Policy

Role-specific behavior belongs in project subagent files under `.claude/agents/`.
Keep AGENTS.md as the canonical policy/invariant source and avoid duplicating
full policy blocks across individual agent definitions.

- Delegate when the payoff clears the overhead: each subagent re-establishes context,
  re-explores and reports back, and you then re-read its report. That pays for
  genuinely independent, sizeable tracks - a wide multi-file sweep, parallel research,
  an epic's worker slices. A few reads, searches or edits, and checking your own work,
  stay in the main loop.
- Once work is delegated, do not collapse it back to main-model solo execution unless the
  user explicitly asks.
- Subagent tasks must be narrowly scoped and deliverable-driven:
  - one objective per subagent,
  - concrete inputs and expected outputs,
  - explicit boundaries (files/contracts the subagent may touch),
  - required verification artifact (test/build/output summary).
- Use bounded batches to reduce usage-cap risk: prefer a small number of focused subagents per wave.
- If a subagent times out, is cancelled, or hits usage cap:
  - do not reinterpret this as task invalidation,
  - preserve completed results and checkpoint remaining TODOs,
  - resume delegation in a new wave instead of shifting all remaining work to the main model,
  - ask the user before changing strategy from delegated to solo execution.
- Each subagent MUST commit its completed slice (per-file `git add`, commit scope format) before
  the next subagent runs in the same tree - see Change Hygiene > Incremental slice workflow.
  Never start a second subagent over another subagent's uncommitted work; it has been silently
  wiped in the past. Verify the tree (git status/log + grep the new symbol), not the summary.

Routing cues for the Claude subagents live in `.claude/CLAUDE.md`.

## Flashing and Monitoring

Bare `make` launches the interactive deploy wizard (`tools/deploy.py`); `make help`
lists every named target. `make flash` and `make ota` run `pio test -e native`
first; `make uploadfs` does not, and goes over USB (`UPLOAD_PORT`) for P4 envs,
which have no `_ota` env, OTA (`OTA_IP`) otherwise. Overrides go on the command
line or in `user.mk`: `OTA_IP`, `UPLOAD_PORT`, `BUILD_ENV`.

Six rules the Makefile cannot enforce for you:

- **Dual-target builds go through `make`, never bare `pio`.** The artoo-esp32 and
  ESP32-P4 targets each rebuild the one framework libs package under their core
  dir for their own chip, and a switch of chip reinstalls that whole package, so
  each gets its own `PLATFORMIO_CORE_DIR`, selected from `BUILD_ENV`. A bare `pio
  run -e firebeetle2` deletes and rebuilds the artoo-esp32 libs in place.
- **Seated controller: OTA + HTTP only.** USB flash/read fails in-PCB
  (GPIO15/SBUS strapping); unseat the ESP32 for USB. Crash/heap evidence comes
  over HTTP (`/api/coredump`, `/api/profiler`, `/api/logs`); procedures incl.
  coredump decode are in `docs/troubleshooting.md`.
- ArduinoOTA starts on Core 0 when WiFi comes up (port 3232). `192.168.4.1` (the
  AP IP) is never the default `OTA_IP`.
- **The P4 `_bench` environments are not the firmware.** `firebeetle2` is the
  product image and the root every P4 env extends (`_ota` and `_profiler` build
  the same `src/`). `firebeetle2_hosted_bench` sets `build_src_filter = -<*>` and
  compiles a single `bench/` translation unit, so it contains **none** of `src/`;
  `firebeetle2_p4_rt_bench` is `+<*>` plus a harness TU, so it is the firmware
  *and extra code*, not the shipping image. Flashing either while expecting the
  product yields a board that boots and serves almost nothing — which **presents
  as broken firmware rather than as the wrong target**, and that misreading is
  the expensive part. Corollary: a **new** P4 env must be added to
  `tools/build_budgets.json` -> `platforms.esp32p4.envs`, because `Makefile:79`
  reads it to choose `PLATFORMIO_CORE_DIR`;
  an unregistered P4 env silently builds against the artoo-esp32 toolchain pool
  and fails looking like a code problem.
- **`src/secrets.h` does not follow worktrees.** It is gitignored, so a build in a
  fresh worktree **silently falls back to placeholder credentials** instead of
  failing. The resolution order is `-DBENCH_SSID`/`-DBENCH_PASS` -> `src/secrets.h`
  -> placeholder; the middle term simply vanishes in a new tree. This produced an
  uninformative `wifi=DISCONNECTED everConnected=false` on a bench characterisation
  that had been built against the placeholder SSID. `tools/epic_worktree.py` copies
  it (and `user.mk`) from the primary checkout into each worktree it creates; copy
  it in yourself for a worktree made any other way, and never commit it.
- **Device and build work runs where the operator can watch it**, wherever a pane
  multiplexer is available. This bench uses Herdr, which is two products: you are
  inside the Herdr TUI (`herdr`) when `HERDR_ENV=1`, and inside the Herdr app
  (`herdr-app` and `hc`) when `HC_TERMINAL_ID` is set. Check both before saying
  neither is there. Flashing, bench-sheet replays, long builds and anything that
  touches a board go in a visible pane, not a backgrounded call whose output you
  summarise afterwards. Two reasons, and the second is not a preference: the
  operator is the second pair of eyes on a board that can be mis-flashed - a
  mis-aimed `make flash` has already left the artoo-esp32 in the ROM download stub
  and off the network - and a bench sheet's `pause` rows block on stdin and fail
  outside a tty ("no controlling terminal to wait on"), as does the sudo YubiKey
  cue. Where no multiplexer is available, **say so before starting a device
  session** rather than running it headless.

### The Console Client

`tools/console_client.py` is the first-party host client for the Controller
Console, and it does three things rather than one. It **captures** a boot log
(`make monitor`; `--until <string> --timeout <s>` for a bounded wait instead of
a fixed window). It opens an **interactive** session you can type at
(`make console`). And it runs a **scripted** list of commands against either
Console Adapter — serial via `--port`, the dashboard's `POST /api/console` via
`--http` — printing the records that came back in one grammar, so a transcript
from one adapter diffs line for line against the other.

That third mode is what makes bench evidence replayable. `tools/bench_rows/`
holds one sheet per board, split into named `@row` blocks; `--rows <names>` runs
a selection in the order given and `--skip-manual` runs every row that needs
nobody standing at the bench — the agent-runnable set. `make bench-rows
BENCH_ROWS=tools/bench_rows/<board>.txt [ROWS=a,b] [SKIP_MANUAL=1]` replays one
with the port resolved the same way `make flash` resolves it.

Two things before you quote a transcript as evidence. Scripted mode prints a
provenance header whose `IMAGE:` line reads `UNKNOWN (not evidence)` unless you
pass `--status <base-url>` (read from the board) or `--image <label>`; the
`REPO:` sha above it is your checkout's, not the firmware's, and reading it as
the image identity is a real misreading this line exists to stop. And a
`status=err` record is the Console answering correctly, not a failure: it never
changes the exit code, which reports only whether the transport delivered the
conversation (0 clean, 2 nothing closed, 3 the firmware dropped records, 4 the
adapter capped the answer).

Directive grammar, key names, every flag and the full exit-code table:
`docs/console-client.md`. Attach safety and the supported-client list stay in
`docs/troubleshooting.md`.

### The build lock

**One PlatformIO build at a time, machine-wide.** Two runs in one worktree
corrupt SCons state and return a plausible wrong answer; a single core dir is
not safe against concurrent package installs either. Several agents build here
at once, in separate worktrees, and that is fine — the lock is what makes it
fine. Do not wait for a window or schedule around anyone.

This rule is enforced, not remembered: every `pio` invocation in the Makefile,
and every pio phase of `tools/slice_verify.py`, goes through
`tools/pio_lock.py`, which takes `/tmp/protor2-pio.lock` and waits there
until it is free.

So run `make build`, `make test` and the slice gate **plainly. Do not put
`flock` in front of them.** Two locks on one file is the nested case: flock(2)
locks belong to an open file description, so the inner acquire waits on the
outer one and never returns. The lock recognises that shape — from the
descriptor `flock(1)` leaves open across exec — and refuses it with the fix
instead of hanging, but the form to type is now the bare one.

For a contiguous window across several commands, which a both-chip-target
ticket wants so the alternation is not interleaved:

```
PROTOR2_PIO_LOCK_HELD=1 flock /tmp/protor2-pio.lock <commands>
```

`PROTOR2_PIO_LOCK_HELD=1` tells everything underneath that the lock is
already held, so nothing inside tries to take it again. A bare `pio` you type
yourself is still outside the lock — one more reason the dual-target rule above
routes through `make`; run `make build BUILD_ENV=<env>`, or
`python3 tools/pio_lock.py pio run -e <env>` when you must call pio directly
(it sets the env's `PLATFORMIO_CORE_DIR` when you have not). It reads `-e` for
`pio run`, `pio test` and `pio check` only. There it refuses an `-e` it cannot
read as pio does, such as `-se <env>` or `-ve<env>`: spell it `-e <env>` on
its own. It also refuses any other pio subcommand with an `-e`-looking token:
spell it as `pio run`/`test`/`check`, or export `PLATFORMIO_CORE_DIR` for that
env's chip and run it outside the lock; with an option before the subcommand,
drop the option. The two forms build in the same core only by default: the CLI
form takes its core dirs from `tools/build_budgets.json` and does not read a
`user.mk` override of `PIO_CORE_DIR_ARTOO` or `PIO_CORE_DIR_P4`, so with one
set, export `PLATFORMIO_CORE_DIR` yourself.

The lock file says who holds it. Every field is derived, never passed in — pid,
worktree, branch, target, command, timestamp, plus optional
`PROTOR2_LOCK_OWNER` free text — written the moment the lock is taken and
deliberately **left behind on release**: the stale record is what tells the next
agent which chip target last touched the shared framework packages, which is
where a suspect image size is explained. `cat /tmp/protor2-pio.lock` reads it
without taking the lock, and a build that gives up waiting prints it. The pid
names the last holder, not necessarily a live process — check with `kill -0`.

**Exit 5 is the toolchain, not your code.** Before it takes the lock,
`tools/pio_lock.py` reads the PlatformIO Core version and the SCons pin in the
build's own `<core>/penv` (the core dir comes from the build's env, not your
shell), when the command names one core: an exported `PLATFORMIO_CORE_DIR`, or
`-e` envs on one chip. Otherwise `pio run|test|check` prints `penv not
checked` and goes on. Another pio subcommand or wrapped command prints
nothing: `make check-build-budgets` checks the penv on each pio call it makes.
The platform installs whatever `pioarduino` release is newest when it creates
the penv, and a Core and SCons pair this tree was not verified with once broke
every build with SCons errors. So the lock refuses a penv on any Core but the
one it pins (`PINNED_PIO_VERSION`: pioarduino 6.2.2, with SCons 4.11.1) with
exit 5 and prints the one fix line:
`<core>/penv/bin/uv pip install --python <core>/penv/bin/python --reinstall-package pioarduino pioarduino==6.2.2`
(the penv is a `uv venv` with no pip, and the platform reads the `pioarduino`
dist, #473). Run that line and nothing else, then re-run the build. Never `pacman -S scons`.
The pin moves only with the platform, in the same change as
`.github/actions/setup/action.yml`, which pins the `platformio` dist on PATH and
the penv (#696).

## Per-slice suites are off (#464)

Operator decision, 2026-11-03, after an experiment from 2026-10-02 through 2026-10-31 in which the suites found no product defect and the reviews found the defects. The native suite, the web suite, and mutation checks do not run per slice, and a missing run is not a reason to reject a slice. `make test` and `make test-web` print that and return. `tools/slice_verify.py` skips those stages, including the base-suite run. `tools/mutation_verify.py` returns without applying patches. The test files stay. CI still runs the native suite and the web suite on a pull request into `main` when its files reach them: Verification classifies the pull request's whole range, so the epic's closure pull request reaches both.

This overrides the "never skip verification" bullet above, the one-test floor, the worker-slice-gate suite rows, and "add `make test`" in Default completion evidence below. It does not override the build, a second agent's read of the production diff, or the safety-critical rules. Two checks still run on every slice: the gate, once, as the slice's last step (its self-tests row is `make test-tools`, docs and CI-only slices included), and the one suite of a test file the slice edits, with its summary line in the report. Do not add tests or mutation patches to stand in for the skipped runs. `PROTOR2_SUITES=1` runs the suites anyway; a worker does not set it. The switch is `tools/suite_pause.py`; it has no end date.

## Verification and Reporting

Use risk-based verification. Automated tests are evidence, not the goal. Prefer
high-signal checks for behavior that can create unsafe motion, hard-to-debug field
failures, API contract drift, or repeated regressions. Maintenance cost matters:
do not add or demand brittle tests that mostly encode implementation details.

**Verification depth follows project stage.** During the PoC/MVP stage of an epic —
the platform is unproven, the go/no-go gate has not returned a verdict, the
hardware has not run the real firmware — test effort is near-zero priority. The
bar is: it builds, it runs on the board, here is the log. Test depth is bought
back deliberately at **epic closing** and during **robustness work**, when there
is something proven enough to be worth protecting - and within the bound in
"Verification Scale": one Closing Ticket, rows that earn their place, no
bookkeeping criteria.

Two consequences, both binding:

- **Acceptance criteria must not be test-shaped at PoC stage.** "Fourteen isolated
  compiler probes, each asserting its own diagnostic" is epic-closing work written
  into an implementation ticket. Write the outcome ("the guards exist and the build
  is red for every unassigned pin"), not the harness that proves the outcome.
- **Know which driver is which.** `tools/slice_verify.py` fails a `delta +0` when
  `src/`/`include/` changed (`zero_delta_ok`), so any production edit must add at
  least one native test. That floor is small and cheap — one test — and it exists
  because `delta == 0` is the state in which no mutation can be killed. It is *not*
  what produces large harnesses: `test/test_tools/` is not counted by it at all.
  Oversized test work comes from **acceptance criteria**, not from the gate. At PoC
  stage the coordinator may still grant `--expect-no-new-tests` epic-wide to remove
  even that floor, and revoke it per-ticket for robustness and closing work — but
  fixing the ticket wording is the change that actually matters.

Distinguish the guard from the harness that tests the guard. A `static_assert` that
makes a build fail is product and ships at any stage; a probe matrix proving that
`static_assert` fires is scaffolding and waits.

**Project-wide renames are classified, never blanket-substituted.** A term that
names two different things (`protoArtoo` was both the project's old name and,
historically, a PlatformIO env) cannot be renamed with one substitution. Classify every hit as
*identifier* (rename), *project or product name* (keep), *history* (keep), or
*intentional fixture* (keep); then sweep the whole tree — `tools/`, `.claude/`,
`.github/`, `.gitignore` carry identifiers and operator-facing strings just as
`docs/` does. An audit whose path list omits them reports clean over the damage.

Default completion evidence:
- Firmware behavior changes: `make build`, then `make test` when safety,
  protocol parsing, shared state, config persistence, JSON/API contracts, or prior
  regression paths are touched.
- UI/web asset changes: relevant local server + Playwright/manual interaction
  evidence is usually higher value than native tests unless API builders changed.
- Docs, comments, copy, agent definitions, and low-risk cleanup: inspection and
  targeted checks are acceptable; do not require PlatformIO tests unless behavior
  changed.

Add `make check-action-drift` when action registry, RC tokens, or
`ACTION_REGISTRY[]` changed. `make test` is still enforced automatically by
`make flash` and `make ota`.

`make check` (cppcheck) is slow — CI runs it on every PR automatically. Only run it
locally when specifically investigating a static analysis issue.

**Worker slice gate:** after committing a slice, run
`python3 tools/slice_verify.py --base <base-ref>` with the `--fenced` pathspecs,
`--mutations` patches and any waiver flag the coordinator's brief names, and paste
its full block verbatim — provenance lines included, which carry the blob
hashes of the three verifier scripts (`tools/slice_verify.py`,
`tools/mutation_verify.py`, `tools/web_load_trace.cjs`) — into the issue status
comment. The coordinator checks that block's provenance against the branch -
cheap, and per slice - and runs the gate itself **once per wave, on the merged
tree**, rather than re-running it behind every slice. Divergence at either point
marks the slice unverified. Waiver flags (`--expect-gate-edit`,
`--expect-no-new-tests`, `--expect-no-mutations`, `--expect-test-shrink`,
`--expect-heap-growth <bytes>`) are coordinator-granted only;
`--expect-test-shrink` is the one that lets a slice delete tests or test files,
and its ACK names the count and every file. Contract,
evidence rules and the mutation stage: `docs/agents/slice-gate.md`.

**CI gate:** `verification` workflow runs on every PR to `main` — do not bypass it.

**Build-size budget rule (operator decision 2026-08-26):** the per-env flash
budget in `tools/build_budgets.json` is a tripwire, not a ceiling. When a change
trips it, the PR that trips it raises the budget with a written reason in the
budget's rationale field — a conscious decision, never a silent bump — and a
separate fixed hard ceiling below the partition size never moves. The artoo-esp32
image sits within ~31 KB of its budget, so an ordinary artoo feature can trip it,
not only spill from another target. The RAM budget moves by the same
explicit-decision rule. So does the **boot heap baseline**
(`boot_heap_baseline_bytes`, #468): static RAM plus the stack and TCB of every
task each boot creates. The gate fails a slice that grows it more than
`boot_heap_threshold_bytes` past the baseline, unless the coordinator granted
`--expect-heap-growth <bytes>`; only an operator-approved edit re-stamps the
baseline. It is not runtime heap - `make bench-auto`'s memory log is.

**The filesystem image is measured by the coordinator, not by a slice**
(operator decision, 2026-09-17). `tools/check_build_budgets.py` images the
filesystem with `-t buildfs` and counts the blocks it allocates for any env
declaring `fs_budget_bytes`; `make check-build-budgets` runs it. That is the
measurement, once per wave, by whoever integrates. It is deliberately NOT in the
slice gate and is never an acceptance criterion on a build ticket: hand-measured
block arithmetic in tickets is how this was done while the image was full and
before the check existed, and it costs every slice an essay to reproduce a number
a script already knows. A ticket that would trip the budget does not raise it
either - `tools/build_budgets.json`'s own rationale makes a raise a decision
about Learned Sequence storage, which is the operator's.

A question about what a staged directory would cost, including the same bytes
written in another order, is `tools/fs_price.py` (`--order` is required; #462).
It images with the LittleFS call of that env's installed platform pin, so each
pin keeps its own `mount`. That number is not the gate. Do not write a private
LittleFS imager for it.

**JSON API test rule:** JSON API response builders that are new or materially
changed should have high-signal native coverage for the typical case and serialized
size budget. Avoid low-value tests that only mirror implementation details.

**Web behavior test rule:** before writing or reviewing tests under
`test/test_web/`, read `test/test_web/README.md`. A suite is vacuous until a
production-code mutation turns it red; bug-fix coverage additionally requires
red against the pre-fix commit. Green alone is a claim, not evidence.
A web test is an invariant that is still true after the ticket is forgotten, not
the acceptance list typed out as `test()` blocks: "Verification Scale" decides
how many there are, and the README names the three things that earn one. One
invariant, in a file named for the surface, and one mutation that kills it - the
mechanical kill stays, a patch per checkbox does not. A `data/` change whose
only content is copy or layout has no invariant to add; the coordinator grants
`--expect-no-new-tests` for it rather than the worker inventing a receipt.

Classify verification status explicitly — use only these labels:

- `software-verified` — build/tests/checks passed; no upload implied
- `controller-upload-verified` — flashed to ESP32 controller; smoke checks passed
- `full-hardware-verified` — verified on integrated droid hardware
- `partial` — some evidence exists; controller or hardware checks still open
- `full-hardware-required` — the remaining exposure is droid-only; recorded, not scheduled

**These labels describe evidence. They are not a gate** (operator decision,
2026-09-01). protoR2 is a small open-source hobby project, and integrated-droid
confirmation is a desirable outcome, not a precondition for closing work.

- A ticket, a PR, or an epic **closes on the strongest evidence the available
  hardware can produce**. `full-hardware-required` names what is still unproven so
  the next person knows where to look; it never blocks closure on its own.
- **Do not write a droid-hardware verification ticket as a gate.** Whatever real
  droid operation turns up is ordinary follow-up work, filed when it appears. A
  fault in drive, dome, servos, sound, SBUS or battery sense shows itself in the
  first minutes of driving; a gate does not find it earlier, it only delays the
  close. #193 was exactly this ticket and was dropped `not planned`.
- **Where a risk is real but unmeasurable, document it, do not schedule it.** Put
  it in the file that owns the hardware truth — the `GPIO48-52` LDO watch item
  lives in `docs/pin_map.md`, "Known Issue: GPIO 48-52 LDO Rails (Unmeasured)" —
  with how the fault would present and how to diagnose it. A durable note beats a
  ticket nobody can action.
- **This does not relax the safety invariants.** The contracts in "Safety-Critical
  Rules" are still proven to the maximum the available hardware allows, and a gap
  is named explicitly rather than assumed away. Not being able to reach the droid
  is a reason to record a limit, never a reason to skip a check the bench can run
  and "Verification Scale" keeps.

Never use "bench verified" or "bench-tested" — too ambiguous. Public docs use plain
evidence phrases ("Automated checks are passing", "Tested on an ESP32 controller").

## Web/UI Copy Rules

- Before writing or editing ANY operator-facing text (UI labels, help text,
  hints, toasts, errors, wizard steps, release notes), apply the maker-voice
  rules in `docs/ui-copy-voice.md`. Gate: a maker with no firmware knowledge
  must get every sentence on first read.
- Avoid internal planning language in operator-facing text
- Keep copy focused on device state, controls, and diagnostics
- Operator surfaces carry no emoji (operator decision 2026-09-13 on #395, ADR 0066).
  A heading, a nav entry or a card is text plus, where a glyph earns its place, an
  icon from the project's own small SVG set that inherits text color and keeps
  its label alongside. State chips stay verb-free text labels; the **Surface
  Anatomy** (`GLOSSARY.md`) is the standard for the look.

## Docs Level

Operator decision 2026-10-06 (#475): docs do not carry detail that goes stale or
wrong with a minor UI change.

- **Leave out:** exact button labels and copy strings, click-by-click paths,
  which section a control sits in, screen layouts, per-page script counts,
  line numbers into source, and counts that move with every slice.
- **Keep:** what a feature does, concepts, safety behaviour, hardware and wiring
  facts, Console commands and their words, and protocol and API contracts. The
  API reference (`docs/api.md`) stays exact: it is a contract, not UI.
- **User-facing docs carry no ticket or PR reference** (operator decision 2026-12-30): the README,
  the guides and the other docs the README links to. A link a builder needs, such as where to
  post a test report, is a footer note at most. Developer docs, ADRs and spec sheets may cite them.
- Name a page by its nav name at most. When a stale UI detail turns up, cut it
  rather than patch it; a thin doc that stays true beats a full one that drifts.
- Public docs name a product's state **Supported**, **Tested** or **Roadmap**
  (operator decision 2026-10-06, #475; `GLOSSARY.md` "Confirmed on a Droid").

## Change Hygiene

- Write proper, quality code — not quick fixes. If the right solution is larger, do it right.
- Recommend the latest stable version of any firmware, tool or library. An older one needs a
  clear, crucial, written reason.
- A pin in the tree follows the same rule: the newest stable release, unless a clear and
  crucial reason is written beside the pin. `make outdated` lists every PlatformIO platform and
  library pin and PlatformIO itself against its newest release, and only reports; run it before
  a release. Dependabot does not read PlatformIO, which is how the pins fell behind (#696).
- Clean up after yourself: remove orphaned imports, variables, and functions your changes leave unused.
  Do not remove pre-existing dead code unless asked.
- Preserve useful code comments. Remove or update them only when factually incorrect,
  stale after a code change, or duplicated by clearer nearby documentation.
- LSP/lint fixes must be resolved by changing the flagged code, not by deleting nearby comments.
- **Orchestration bookkeeping never ships in source.** A comment may cite a durable public
  reference — an issue (`#189`), an ADR, a spec sheet, a `file:line` — and CONTRIBUTING.md's
  "Code standards summary" asks for one where it helps. It may **not** carry the workflow step
  that produced the code: no slice numbers (`#189 slice 3`), no wave, attempt, or worker
  identifiers. A slice decomposition lives in one coordinator's dispatch plan, is not
  recoverable from the repo, and means nothing to whoever holds the file later — the same reason
  the phase-era `T<NN>` token was dropped from commit scopes, and why per-slice tracking belongs
  in the issue checklist comment. Write what the code does and why it is that way, then cite the
  issue. This binds commit subjects too: `Refs #189` yes, "slice 3" no.
- **Borrowed code carries its origin's notice; borrowed ideas carry a README credit.**
  protoR2 credits what it learned from
  [r2d2-astromech-simulator](https://github.com/mikeeddington-lgtm/r2d2-astromech-simulator)
  in `README.md`. Crediting a pattern is our choice — no licence condition attaches to an
  idea. The condition fires on **code**: a file holding Mike Eddington's source, copied or
  closely derived, must carry his copyright **and** permission notice in its header, because
  his MIT licence requires the notice to travel with the code and a README line does not
  discharge it. Reimplementing a documented behaviour from scratch does not trigger it;
  restating his function to dodge the notice does — ADR 0058 took the port and the notice
  deliberately, since writing it out fresh "would produce the same function under a different
  label". The first such file to land also earns an entry in `LICENSE`'s scope section.
  **Verbatim operator-facing strings** — *use these ends*, *Set MIN / Set CENTER / Set MAX*,
  *- not wired -* — are vocabulary and travel under the README credit rather than the
  per-file notice. The 2026-08-22 directive splits ideas from code and is silent on strings,
  so that reading is the project's, not the licence's; a file that takes his strings **and**
  his structure is a port either way. **`tasks/research-r2d2-sim-calibration-spec.md` is the
  trap here**: it is ours, but it transcribes his constants, DOM and CSS class names and exact
  button markup, so a file built straight from it is a port even though no file of his was
  opened. Treat it as one. The notice to carry is `Copyright (c) 2026 Mike Eddington` plus the
  MIT permission paragraph, read from his `LICENSE:1-3` at `175ad1b` (v1.79.0) on 2026-09-10 —
  **re-read his current `LICENSE` before pasting it**, since a copyright line is his to change
  and ours to copy exactly.

### Branch model

Post-`v1.0.0`: short-lived branches off `main`, PR back into `main`, delete after
merge; independent branches coexist.

| Branch | Purpose |
|---|---|
| `main` | Stable, released state. Tagged at every version. Substantive changes land only via a Mattias-approved PR merge; docs, chore, and agent-facing maintenance commits may land directly (GLOSSARY.md "Post-Release Main Workflow"). |
| `feature/<what>` | New user-facing functionality. |
| `fix/<what>` | Bug fixes. |
| `refactor/<what>` | Code restructuring, no behavior change. |
| `chore/<what>` | Build config, deps, CI, tooling. |
| `docs/<what>` | Documentation only. |
| `epic/<name>` | Rare multi-ticket effort tracked by one epic/wayfinder issue (e.g. `epic/esp32-p4` for #182). See "Epic branches" below. |
| `exp/<topic>` | Disposable experiments. Never merged directly to `main`. |

**Epic branches** (`epic/<name>`): the documented exception for an effort too
large for one short-lived branch — a multi-ticket epic tracked by a single
epic/wayfinder issue. Sub-issue work is committed directly to the epic branch
as verified slices under the normal commit discipline; sub-issues do **not**
get per-ticket PRs. The branch reaches `main` through one normal
Mattias-approved PR at epic closure (`Closes #<epic>`); the PM may
additionally call an intermediate milestone merge PR (for example after a
go/no-go gate). This is not a phase revival: an epic branch is scoped to one
epic issue, coexists with ordinary feature branches, and carries no
release-versioning role of its own.

**Release cadence:** small and frequent — and automatic since #285. A merge to
`main` releases itself: `.github/workflows/auto-release.yml` reads the
Conventional Commits since the last release tag, applies CONTRIBUTING.md's type
table (`feat` -> MINOR, `fix` -> PATCH, `feat!`/`fix!` or a `BREAKING CHANGE:`
footer -> MAJOR, everything else -> no release) and tags `main` itself: a patch
on the push, a minor or major only after a green Verification of the commit it
tags. Nobody tags by hand, and a merge that releases nothing is a normal outcome
rather than a failed run.

Two tiers: a **patch** ships generated notes and the source tag only; a **minor
or major** ships the curated `CHANGELOG.md` section and, for each board, the
update images, the blank-board parts and their manifest. An epic merge therefore still lands as a minor release — what changed is
that the fixes between epics no longer wait for one.

The obligation this puts on an agent: **write the `[Unreleased]` section of
`CHANGELOG.md` in the same change as any `feat`.** Merging it cuts a minor
release once Verification of that commit is green, CI renames that heading to the version, and an empty
`[Unreleased]` fails the release rather than publishing a bare heading. A `fix`
needs no entry — its release note is its commit subject, so write the subject
accordingly. Full detail in CONTRIBUTING.md "Versioning and releases".

**Merge strategy:** "Rebase and merge" for feature-branch PRs.

**Approval:** Mattias approves every PR merge to `main`, unconditionally — no
agent self-merge under any circumstance.

The retired phase-branch model and the one-time `phase/v1.0.0` merge-commit
exception are history, recorded in `CONTRIBUTING.md` "Branch strategy".

### Push and remote policy

The gate binds on **what receives the push**, not on the act of pushing.

| Action | Gate |
|---|---|
| Push a `feature/`, `fix/`, `refactor/`, `chore/`, `docs/`, `test/`, or `exp/` branch you own | Free — no approval |
| `--force-with-lease` onto that same branch after a rebase | Free — no approval |
| `gh issue develop` branch creation | Free — no approval |
| Push a docs, chore, or agent-facing maintenance commit straight to `main` | Free — no approval |
| Push to any shared integration branch (`phase/*` is retired history) | Explicit operator approval |
| Open **or** merge a PR | Explicit operator approval |
| Push a tag yourself | Explicit operator approval |
| A software factory run pushing to a PR branch (rework) or opening its one retro PR | Approved standing (ADR 0071, amended 2026-12-01): rework follows a review's `[fix]` findings, retro its weekly schedule; see "Software factory" |
| Push substantive firmware work to `main` outside a PR | Never — it goes through a Mattias-approved PR |
| Self-merge any PR | Never, unconditionally |

The tag row binds on **you** pushing a tag, which is now the exception rather
than the route: since #285 the release tag is pushed by
`.github/workflows/auto-release.yml` after an approved merge, and that is not a
person pushing a tag. Cutting a prerelease or a tag out of band still needs
approval, and so does deleting one.

**Docs and chore do not require a PR to `main`.** That is the post-release
workflow (GLOSSARY.md "Post-Release Main Workflow"), live since `v1.0.0` was
tagged, and the Branch model table above says the same. What still needs a
Mattias-approved PR is substantive firmware work — including an epic branch,
which reaches `main` through one PR at closure. The last row is a separate rule
and is not relaxed by any of this: no agent merges a PR, ever, whoever opened it
and however small it is.

Pushing worker branches is **encouraged**: commits that exist only in one local
worktree have no backup, and origin is the backup. The repo is public, so branch
work is world-visible before review — an accepted trade against losing it.
Rationale for the free tier: `CONTRIBUTING.md` "Pushing branches".

### Commit scope format (required)

Plain [Conventional Commits](https://www.conventionalcommits.org):

```
type(scope): summary
```

- `type`: `feat`, `fix`, `docs`, `refactor`, `chore`, `test`, `style`, `perf`
- `scope`: from CONTRIBUTING.md's domain-scope table

The phase-era `type(phase:vX.Y.Z/T<NN>)` token is history (`CONTRIBUTING.md`
"Commit scope"). Per-slice tracking lives in the issue checklist comment
(below), never in the scope. The commit hook accepts `-m`, `--message`, and a
short cluster whose last letter is `m` (`-qam`). `git commit --no-edit` is
accepted when `MERGE_HEAD` exists.

### Incremental slice workflow (required)

Work non-trivial tasks as thin slices, and treat each slice as durable before moving on.
Prior work was lost when a later agent run executed over an uncommitted slice in the same tree
(it git-restored "stray" files). Every slice MUST complete this loop, in order:

1. Implement the slice.
2. Verify it (targeted test/build/Playwright; live-device smoke for device-visible UI).
   Do not proceed on a red slice.
3. Commit immediately - explicit per-file `git add` of the changed files, using the commit
   scope format above. Never leave a completed slice uncommitted.
4. Confirm the tree, not the summary: `git status` clean for the slice, `git log -1` shows the
   commit, and the new symbol is grepped on disk.
5. Record the commit ref on the tracking issue (a checklist comment:
   `Slice N - <short SHA> <subject> - verified <how>`). The issue is the running ledger of
   completed slices.
6. Only then start the next slice.

Hard rules: one slice = one (or few) atomic commit(s); never run a second implementation pass
over uncommitted work; never `git checkout`/`restore`/`stash`/`clean` another slice's files.
If a slice must be split, commit the safe part first.

### Version JSON workflow

`data/fw-version.json` and `data/fs-version.json` are generated, never
hand-edited, on any branch — a PreToolUse hook
(`.claude/hooks/version_json_edit_guard.py`) blocks Edit/Write against them.
Local builds regenerate both on every `pio run` (git-describe based; non-`main`
branches carry a `+<branch>` suffix) — build normally, stage nothing. `main` is
the single source of truth: CI regenerates and bot-commits both files on every
push to `main`. Mechanism and fallbacks: the docstring in
`tools/extract_version.py`.

### Invariants

- Never land substantive firmware work directly on `main` — it goes through a
  Mattias-approved PR. Docs, chore, and agent-facing maintenance commits may land
  directly (GLOSSARY.md "Post-Release Main Workflow")
- Ad-hoc incidental improvements are permitted commits without plan amendment; formal scope additions require PM approval
- Mattias approves every PR merge to `main`, unconditionally — no agent self-merge regardless of change size or risk
- Merge method for ongoing feature-branch PRs is "Rebase and merge" (the one-time `phase/v1.0.0` exception is history in CONTRIBUTING.md)
- Pushing your own work branch is free; pushing to a shared branch, opening or merging a PR, and pushing tags each need explicit operator approval (see "Push and remote policy")

## Agent skills

### Issue tracker

GitHub Issues on `mattiasbrandt/protoR2` via `gh`; relationships through the `github-issues` skill. See `docs/agents/issue-tracker.md`.

### Triage labels

The five canonical labels under their default names (`needs-triage`, `needs-info`, `ready-for-agent`, `ready-for-human`, `wontfix`). See `docs/agents/triage-labels.md`.

### Software factory

Agents also run on GitHub Actions without a session: review, rework, retro,
triage and failure filing, plus the coordinator's label-driven dispatch. Read
`docs/factory.md` before you apply a factory label, act on a Claude review,
or change anything under `.github/` or `tools/factory*.py`.

| Label | Applied by | Means |
|---|---|---|
| `claude-review` | operator, any agent | Run a fresh review; so does a comment `@claude review` |
| `claude-rework` | automatically after a review with `[fix]` findings; operator (or a writer's `@claude rework` comment) to start one by hand | Fix the latest review's `[fix]` findings, minus those struck with `skip 2, 3`; capped at two runs |
| `ready-for-agent` | triage (filed with write access, acceptance criteria, no firmware or hardware), the operator, or the coordinator on an approved epic | Build it: the cloud implementer for a standalone ticket, the coordinator for an epic's sub-issue |
| `built-locally` | the coordinator, at creation, on a ticket it builds with no epic parent | The same as a sub-issue: triage skips it when opened and the cloud implementer refuses it. To hand it to the factory, remove it, then add `triage` |
| `in-progress` | the cloud implementer or the coordinator, at the start | A run or worker holds this ticket |
| `ready-to-merge` | the review, when it found nothing | The operator can merge; the next push removes it |
| `triage` | operator | Run triage on this issue |
| `ready-for-human` | triage; the review when every finding is `[decide]`; rework when it left a finding or hit its cap | Waits for the operator's decision |
| `factory-failure` | the failure-filing workflow | A factory run failed; fixes are PRs the operator reviews |

A Claude review comment is advisory: weigh its findings like any reviewer's.

Which Verification jobs a change runs is `tools/ci_changes.py`; the first
line of the run's PR comment names the files and the rule that sized it. To
wait on a run and read that line, `python3 tools/run_wait.py --pr <n>`.

A change to `.github/` is checked locally, then lands as one PR: `make
lint-workflows` clean, and `tools/factory_dryrun.py` run on a real PR or issue
for any Claude step you touched. A workflow cannot run its Claude action until
it is on main, so CI cannot check it for you.

### Domain docs

Single-context: `GLOSSARY.md` and `docs/adr/` at the repo root. See `docs/agents/domain.md`.

## Disclosed references

- MemPalace protocol: `docs/agents/mempalace.md`
- Wrap-up procedure: `docs/agents/wrap-up.md`
- Worker slice gate contract and evidence rules: `docs/agents/slice-gate.md`
- Surface-owned polling (`PASurface.poll`, `holdUnmount`): `docs/agents/surface-polling.md`
