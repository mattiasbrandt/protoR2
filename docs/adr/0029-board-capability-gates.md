# Board capability gates are compile-time; component toggles stay runtime

Dual-target support (ADR 0028) means features will exist that the artoo-esp32
board can never run — subsystems needing the ESP32-P4 chip's extra UARTs or
PSRAM, and Board Variant capabilities such as the FireBeetle 2's fitted C6 and
Hosted WiFi topology. Hosted WiFi is not an ESP32-P4 chip property. The
artoo-esp32 build (4 MB flash, tight heap floor) must not pay for unavailable
features, and "off via a runtime toggle" is not enough: ADR 0027 made disabled
components inert, but their code is still linked and their flash is still spent.

We decided on a **Board Capability Gate** tier: compile-time `PA_CAP_*`
flags, set by the chip-target and board-variant layers, declaring what a
board's hardware **can** do.

- A feature gated on an absent capability is **not linked** into that board's
  image at all — no code, no tasks, no buffers, no flash.
- The web UI shows three states per gated feature: **not-on-this-board**
  (capability absent), **off**, and **on** (capability present, governed by
  its runtime Component Toggle per ADR 0027).
- The action registry gains a capability field; `make check-action-drift`
  verifies registry entries against the gates.
- Per-env flash/RAM **build-size budgets** are asserted in the verification
  gate and in CI, so capability spill into the artoo-esp32 image fails a PR
  loudly instead of eroding the heap floor silently.

This does not reopen ADR 0027's rejection of compile-time toggle mirrors.
The two tiers answer different questions and neither substitutes for the
other:

- A **Component Toggle** declares what fitted hardware the operator uses. It
  is runtime by requirement — a Public Release Operator configures it from
  the browser — and per-droid.
- A **Board Capability Gate** declares what the board's silicon and pin map
  can support. It is invariant for a given PCB: no browser setting can add a
  fourth UART to an artoo-esp32. Making it compile-time costs operators
  nothing.

Where a capability is present, the Component Toggle contract (off = inert,
staged at reboot) applies unchanged.

## Considered options

- **Runtime-everything** (ship all features on all boards, rely on ADR 0027
  toggles) — spends artoo-esp32 flash and link-time RAM on code that can
  never run there; contradicts the no-spill requirement. Rejected.
- **Ad hoc `#ifdef` per feature** — no single audit surface, no registry
  linkage, and capability drift between code, UI, and docs goes undetected.
  Rejected in favor of named `PA_CAP_*` gates checked by the drift checker.
- **Folding capabilities into the Component Toggle tier** — would force
  toggles to become build flags, which ADR 0027 explicitly rejected for
  operator-configurability reasons. The tiers stay separate. Rejected.

## Consequences

- The three-state UI and registry capability field are new operator-facing
  and contributor-facing surfaces; `check-action-drift` guards them.
- Per-env budgets become part of the standard verification sequence and CI.
- Baseline flash/RAM numbers are recorded per env when the budgets are
  introduced.

## Amended 2026-08-24

The decision stands; its scope broadens, recorded after a grilling session on
#186:

- **Two compile-time tiers, one mechanism.** The registry annotation, the
  image-reported manifest, the drift check, and the UI state also cover the
  developer build-stripping tier that ADR 0027 mentioned without naming — now
  the **Build Feature Flag** (a per-env `PA_*` 0/1 flag such as
  `PA_HEAP_PROFILE`). The tiers stay distinct: a capability is invariant per
  PCB, a build flag is a developer choice per image, and neither is a
  Component Toggle. ADR 0027 is unchanged.
- **Four UI states, not three:** not on this board / not in this build / off
  / on. Unavailable rows stay visible with the reason; nothing is discovered
  by probing endpoints.
- **Registry entries declare their requirements explicitly** — at most one
  board capability and one build flag each; absent means universal. Component
  toggles become registry entries so the registry is the single grain.
- **Flags are always defined as 0 or 1 and tested with `#if`**, enumerated
  from X-macro manifests every board block must satisfy; the same manifests
  feed the drift checker and the manifest the identity resource reports.

The budgets consequence landed with #187. The first consumers are the
existing profiler and admission-trace gates on artoo-esp32, migrated as the
reference; Hosted WiFi's capability is declared by the board layer under #186
and consumed by the network-seam tickets.

Rejected in the session: one `PA_FEATURE_*` namespace for both tiers (erases
the invariant-per-PCB versus per-image distinction and muddies the UI
message); hiding unavailable rows (an operator cannot tell "not fitted" from
"does not exist here"); defined-or-absent `#ifdef` flags (a typo silently
gates a feature out, which the budget gate cannot catch on the P4 side).

## Amended 2026-08-24 (display vocabulary)

Operator decision after the #186 design review. The four-state domain is
unchanged; what an operator *reads* is contextual:

- A present feature **with** a Component Toggle shows **On / Off**.
- A present feature **without** a Component Toggle shows **Included** — it has
  no off, so "On" would announce a state that cannot vary.
- "Not in this build" is shown as **Not included** (a builder reads "build" as
  the droid), with a one-line reason; "Not on this board" is unchanged.
- Compile-time availability renders as a **status lamp**, never a disabled
  switch: a switch is reserved for a Component Toggle the operator can move.
- Not every feature visibly inhabits all four states.

Rejected: keeping "On" for compile-only features (the profiler happened to be
defensible because its instrumentation is genuinely active, which set the
general rule from the special case); a disabled `role="switch"` for an
immutable fact (a generic disabled widget, and a promise the UI cannot keep).

## Amended 2026-08-26

Recorded after a grilling session with the operator on decoupling drive
integration from the artoo.uk PCB (epic #182, ticket #204). The trigger:
`docs/goal.md` and firebeetle2's own pin map (`include/config.h:202`) stated
hoverboard-UART drive as a project-wide fact, when it is actually true of one
Board Variant's fixed wiring.

- **A Board Capability Gate may declare a set of mutually-exclusive supported
  options with one default, not only a single yes/no fact.** Drive backend is
  the first consumer. artoo-esp32's set is forced to `{hoverboard}` — its PCB
  traces exactly one UART to hoverboard (S1), with no spare UART to wire
  anything else. *(Amended 2026-12-06 below: the set is now
  `{hoverboard, sabertooth_2x32}`, one at a time on S1.)* firebeetle2 has the
  UART headroom ADR 0028 named as the reason the ESP32-P4 was chosen, so its
  set is not forced to one option the same way; a named candidate alternative is a Sabertooth/Cytron-class serial
  motor driver, matching the family Padawan360/ShadowMD/ShadowRC/DroidLink
  already use.
- **"Headroom" means the option to be wired differently per build (replace),
  never two backends driving output concurrently in one running image
  (append).** A board declaring a wider set is declaring what a given droid
  could be wired for, not that one firmware image drives two motor-controller
  protocols at once.
- **The actual set/default mechanism is deferred.** This amendment records the
  shape only. Building the `PA_CAP_*`-style plumbing and any second backend
  waits for a real second backend to design it against — the same precedent
  ADR 0033 already set when it declined Board Capability Gates for the 15
  component toggles "now": no consumer forces the generalization yet.

Rejected in the session: committing to a specific second backend now (no real
consumer to design the plumbing against yet, matches ADR 0033's precedent);
leaving `docs/goal.md`/`config.h` as-is until the plumbing exists (the
overclaim was actively misleading in the meantime — firebeetle2's pin map had
already inherited "Hoverboard motor controller" as flat fact by copy-paste
from artoo-esp32, before any decision was made).

## Consequences (2026-08-26 amendment)

- `docs/goal.md`: the "Hardware support baseline" bullet and the Capability
  Alignment Matrix's drive-focus row no longer state hoverboard-UART as a
  project-wide fact.
- `include/config.h:202`: firebeetle2's UART1 comment states hoverboard as
  this board's *default*, not its identity, and notes the wiring headroom.
- GLOSSARY.md's **Board Capability Gate** entry gains the set-with-a-default
  form.

## Amended 2026-12-06 — artoo-esp32's drive set is `{hoverboard, sabertooth_2x32}`

Recorded from the operator's decision on #567 (map #558, epic
`sabertooth-syren-drive`), 2026-12-06.

- **artoo-esp32's Foot Drive set becomes `{hoverboard, sabertooth_2x32}`**,
  with the hoverboard as the default. Either one is wired to S1 (UART1 TX,
  GPIO16) and picked at runtime, like the sound module (ADR 0042).
- **The 2026-08-26 reason never forced a set of one.** *"No spare UART"* rules
  out **adding** a second controller beside the hoverboard; it says nothing
  against **replacing** the hoverboard on S1. That is this ADR's own rule
  ("Headroom" means replace, not append, above). The sound family is the precedent: its
  `{dy-sv5w, chirp, mp3trigger}` set shares one pin and has a selector.
- **No technical reason was found against it.** Packet serial needs TX only, and
  S1 carries TX (#560). The 3.3 V logic level has worked in the hobby (Penumbra
  Shadow MD drives a Sabertooth and a SyRen from an ESP32's TX); it has not been
  tried on this project's hardware, so it stays *expected, unverified*.
- **A SyRen on the same wire is not a second Foot Drive.** With the Sabertooth
  fitted, a SyRen 10 may share S1 at address 129 as the Dome Rotation part (#565);
  without it, the SyRen runs in R/C mode on the dome pin. Either way one Foot
  Drive backend drives the feet.
- **No hardware stop line on artoo-esp32.** Its only free pins (GPIO27, GPIO4)
  are free in SBUS modes only (#560). The 50 Hz zero frames and the controller's
  serial timeout carry the stop (#563).
- **Accepted 2026-12-07 (operator, #574): the dome holds through a frozen
  DriveTask.** On artoo-esp32 with a packet-serial SyRen on the Sabertooth's
  wire, a frozen DriveTask leaves the dome at its last command until the
  watchdog restarts the controller: there is no stop line (#567), and the SyRen
  arms no timeout. The feet stop on the Sabertooth's armed timeout. A hard dome
  stop is the SyRen in R/C mode on the DOME pin. 2026-12-08 (#598): a restart
  now sends the dome stops from DriveTask's first tick, so the hold ends at boot;
  the frozen-DriveTask hold itself is unchanged. 2026-12-08 (operator, #601):
  the same accepted risk holds on FireBeetle 2: a frozen DriveTask sends the
  SyRen no stop, and the Foot Drive kill line holds its last level, which only
  a latch or a radio loss drops before the watchdog restart.
- **Flash is the open risk.** If the measured artoo-esp32 image with the
  Sabertooth driver does not fit its flash budget, the build stops and returns to
  the operator; the budget is not raised to make room.

Rejected: keeping `{hoverboard}` (it read "no spare UART" as forbidding a
replacement, which the reason does not say).

## Consequences (2026-12-06 amendment)

- ADR 0042's Context table row for artoo-esp32 drive changes to the new set,
  with a selector.
- `include/config.h`'s artoo-esp32 UART1 comment stops calling the lane locked
  to the hoverboard.
