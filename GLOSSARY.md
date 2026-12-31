# protoR2 Context

This context defines the project language for protoR2 release planning and validation so public status, internal task notes, and implementation work use the same terms.

## How an `_Avoid_` line is read

Every term carries an `_Avoid_` line, and it is the vocabulary checker's input as
well as a reader's guidance (ADR 0059). The entries are a mix of two kinds, and
**backticks mark which is which**:

- `` `main controller` `` — a literal string a checker greps for in operator-facing
  text. Write it in backticks.
- a concept no grep can test, such as *BPM as a measured property of a track* — a
  rule for a person. Write it plain.

An entry that is a rule with a scope clause — *"controller (unqualified, anywhere in
operator copy)"* — stays plain, because the parenthetical is the part that matters
and the bare word has legitimate uses. Adding a backticked entry is how a checkable
vocabulary rule gets added, so a glossary edit can change what the build accepts.

## Language

**Phase 5**:
The v1.0.0 release-hardening umbrella that may include validation work, defect fixes, documentation, release packaging, architecture-risk reduction, and useful operator-facing features while hardware validation remains incomplete.
_Avoid_: feature freeze, release candidate

**Full Hardware Validation**:
Integrated confirmation on a complete droid build with the relevant physical peripherals connected.
_Avoid_: bench verification

**Software Verified**:
The relevant firmware build, native tests, and static checks passed without implying upload to an ESP32.
_Avoid_: bench verified, bench tested

**Controller Upload Verified**:
The firmware was uploaded to an ESP32 controller on the bench and basic web, API, or runtime smoke checks passed.
_Avoid_: software verified, bench verified

**Full Hardware Verified**:
The behavior was tested on the integrated droid hardware for the affected subsystem.
_Avoid_: bench verified, controller upload verified

**Verification Label**:
A description of the evidence a piece of work actually has - never a gate on closing
it. Work closes on the strongest evidence the available hardware can produce, and
`full-hardware-required` records the remaining droid-only exposure rather than
blocking. Droid confirmation is a desirable outcome for a hobby-scale project, not a
precondition (operator decision, 2026-09-01; see AGENTS.md "Verification and
Reporting").
_Avoid_: hardware gate, droid gate, blocked pending hardware verification

**Public Verification Wording**:
Short evidence phrasing in public docs that describes what was actually tested without exposing internal process labels.
_Avoid_: software-verified, controller-upload-verified, full-hardware-verified

**v1.0.0 Release Boundary**:
The community release can ship with documented hardware-validation gaps if automated checks pass, no known blocking safety or operational defects remain, and deferred hardware areas have explicit closure checklists.
_Avoid_: fully validated droid release, complete integrated drive validation

**Phase 5 Closure**:
Phase 5 ends when `v1.0.0` is tagged. After that, new work follows the normal `main` branch plus pull-request workflow instead of remaining on the release-hardening branch.
_Avoid_: permanent phase branch, open-ended Phase 5

**Post-Release Main Workflow**:
After `v1.0.0`, docs, chore, and agent-facing maintenance commits may go directly to `main`; substantive firmware work should still use pull requests.
_Avoid_: blanket PR requirement for all changes, phase-branch habits after release

**Post-Release Main Workflow Status**:
This branch policy is defined now as the future `main` workflow, but it remains inactive until `v1.0.0` is tagged and Phase 5 closes.
_Avoid_: applying post-release rules before release cutover

**Issue Labels**:
Use separate domain labels and work-type labels. Domain labels describe the subsystem (`drive`, `rc`, `audio`, `dome`, `config`, `ui`, `safety`). Work-type labels describe the kind of work (`bug`, `verification`, `cleanup`, `release`, `feature request`).
_Avoid_: one mixed label set, developer-only labels

**Issue Triage**:
Keep triage light and honest. New issues should be reviewed normally, labelled clearly, and moved forward without extra intake gates or waiting queues.
_Avoid_: heavy process, strict gating, separate feature-request intake pile

**Issue Rejection**:
If an issue or feature request is rejected, leave an honest written reason in the discussion. Do not close it silently just because it is inconvenient or not personally preferred.
_Avoid_: tag-only closure, silent dismissal, preference-based rejection without explanation

**Issue Submission**:
Keep submissions lightweight. Do not require rigid forms or heavy templates for feature requests or issues unless a specific case truly needs more detail.
_Avoid_: strict intake forms, heavy templates, gatekeeping

**Issue Templates**:
Use a few minimal Markdown templates with a friendly intro and light emoji. Keep them human-readable and informal rather than rigid or form-like.
_Avoid_: strict issue forms, bureaucratic wording, overly long templates

**Release Validation Matrix**:
A public release-note table that states each subsystem's tested evidence and remaining checks in plain language.
_Avoid_: internal verification labels, task checklist dump

**Public Deferred-Check Wording**:
Use plain release-note language such as "drive hardware checks are still to be completed" rather than internal process labels like "deferred" or "bench verified".
_Avoid_: deferred, bench verified, bench-tested

**Public Release Operator**:
A non-developer who installs and runs protoR2 from downloadable release artifacts and a browser-accessible control surface, without editing firmware source, providing private build-time credentials, or building locally.
_Avoid_: developer user, self-build operator, contributor

**WiFi Provisioning**:
The operator-facing onboarding flow that lets a Public Release Operator reach a newly flashed controller without private build-time credentials and choose the controller's ongoing WiFi mode.
_Avoid_: editing `secrets.h`, CI-provided WiFi credentials, source-build setup

**WiFi Client Mode**:
The recommended ongoing WiFi mode where the controller joins the operator's own WiFi network and is reached as a client on that network.
_Avoid_: compile-time-only STA, developer-only client mode

**Standalone AP Mode**:
An operator-selected WiFi mode where the controller hosts its own WiFi network, either as its normal ongoing posture or as a temporary field posture away from the home network.
_Avoid_: provisioning-only AP, failed setup state, developer-only production build

**Default AP Credential**:
The shared, documented bootstrap password used by public release firmware until the operator changes the controller's AP password.
_Avoid_: secret default, per-build credential, permanent security boundary

**Device WiFi Settings**:
The operator-selected WiFi posture and network credentials retained by the controller after provisioning.
_Avoid_: release-binary credentials, source-code credentials, CI credentials

**Developer WiFi Shortcut**:
A source-build convenience that lets a developer compile preferred WiFi defaults into a local firmware image without defining the public release networking contract.
_Avoid_: public release provisioning, operator setup path, required release credential

**Staged Network Switch**:
An operator-requested WiFi mode change that is saved first and takes effect through an explicit apply/reboot handoff rather than an in-place live toggle.
_Avoid_: live WiFi toggle, automatic fallback, hidden reconnect

**Network Recovery Mode**:
An explicit local recovery posture that temporarily starts WiFi Provisioning so an operator can repair Device WiFi Settings when the normal network path is unreachable.
_Avoid_: automatic STA fallback, guessed credential failure, source-build recovery

**Page Load Recovery**:
The web UI expectation that opening or refreshing a page does not make the controller progressively harder to reach. Normal use includes one or two browser tabs; development and browser testing may briefly use three. If loading takes longer or memory protection rejects work, the page must visibly show that it is loading or retrying, then recover or offer a working retry path without requiring a controller power cycle. A longer wait is acceptable when the UI clearly remains active. While the tab is visible, automatic retries may continue as long as each attempt is shown clearly and a Retry now action remains available; hidden tabs pause that work.
_Avoid_: endless Loading state, activity indicator with no meaningful status, refresh makes it worse, power-cycle recovery, telling the operator to limit normal tab use

**Page Recovery View**:
The minimum operator-visible state available as soon as the first page response arrives. It remains useful while the rest of the page is loading: it identifies the current loading or retry step, retries failed work with increasing pauses, and provides a Retry now action without depending on the remaining page resources having loaded successfully. Under the **Operator Shell** it renders inside the content region rather than over the whole screen, so a surface that cannot load never costs the operator the status chips or the **Latching Estop** control behind it (#325).
_Avoid_: blank page, spinner-only state, recovery controls that require the failed resource, retrying by refreshing the whole page

**Bounded Page Attempt**:
One finite try to load a page and its resources. A visible tab has at most one active attempt. Every request and queued item has a deadline; when the attempt fails, is replaced, or becomes unnecessary, its active and queued work is cancelled and released before a later retry starts. Waiting between retries creates no controller load.
_Avoid_: overlapping retries, abandoned requests, unbounded client queues, holding controller capacity during retry delays, relying on refresh to clean up old work

**Connection Admission**:
The controller-side outcome when a new connection is dropped before any HTTP request has been read. It carries no response, no reason and no retry hint, and it is blind to the URL by construction, so it cannot exempt any path. To a browser it is indistinguishable from an unreachable controller and legitimately surfaces as "No response from controller".
_Avoid_: Immediate Request Refusal, busy response, per-route exemption, Controller busy wording, a promise that safety paths are admitted

**Immediate Request Refusal**:
The controller-side outcome when a page request that has already been read cannot safely start. The controller does not queue or retain the request: it returns the smallest safe busy result and releases the attempt immediately. The Page Recovery View owns the wait and retry, and tells the operator whether the controller reported busy or did not respond.
_Avoid_: Connection Admission, controller-side wait queue, silent failure, indefinite request lifetime, starting expensive work before admission, treating every failed response as proof that the controller is busy

**Page Recovery Status**:
The plain-language reason and next action shown by the Page Recovery View. "Controller busy" is used only after an explicit Immediate Request Refusal; a timeout or connection failure is shown as "No response from controller". Each retrying state shows when the next attempt will start and keeps Retry now available.
_Avoid_: generic spinner, guessing that every failure means busy, raw HTTP or heap details, retry with no visible timing

**Busy Recovery Page**:
The smallest self-contained page returned when the controller can report an Immediate Request Refusal but cannot safely start the requested full page. It provides the Page Recovery View without loading another resource. It is not promised when the controller gives the browser no first response at all. Implemented as one fixed byte buffer (status line, headers, and HTML+inline-script body already concatenated at compile time) written directly to the raw transport, bypassing the normal response-object path; the same buffer is reused for every resource class rather than built per-class (ADR 0016).
_Avoid_: dependency on shared CSS or scripts, full application shell, claiming to handle a missing first response, error page with no retry path, a normal dynamically-assembled response object

**Recovery Capacity**:
A small, fixed, measured controller allowance kept available for one Busy Recovery Page when normal work is refused. Its cost is part of the normal memory baseline and does not grow with failures or retain refused requests. Exactly one reserved slot for the whole controller, shared across every resource class rather than one per class; refusals claim it before falling back to a plain connection abort, and release it on the same disconnect-completion boundary used for ordinary admitted requests (ADR 0016).
_Avoid_: per-failure growth, general request queue, unmeasured reserve, more than one recovery response at a time, one slot per resource class

**Recovery Retry Interval**:
The fixed `Retry-After` value carried on a Busy Recovery Page response, grounded in this board's own measured pressure-recovery time rather than generic web-service overload conventions. Set to 5 seconds against #54's evidence of ~10s observed recovery. The static page's own inline countdown is a literal baked from the same source constant, since browsers do not auto-honor `Retry-After` and the page cannot read its own response headers (ADR 0016).
_Avoid_: copying generic 30-120s rate-limit/maintenance conventions, a countdown value independent of the header value

**Resource Step Recovery**:
The page-loading behavior that keeps completed resource work, pauses dependent work at the first failed required step, and retries only that step. A page is ready only after every required step succeeds.
_Avoid_: whole-page reload for one failed resource, skipping a required resource, continuing dependent work after failure, reporting a partial page as ready

**Section Recovery**:
The page behavior after required resources are ready: each data-backed section reports and retries its own failed request while other successful sections remain usable. Controls that depend on missing or stale data stay unavailable until that section recovers.
_Avoid_: returning the whole page to Loading, erasing successful sections, enabling controls without required data, retrying unrelated requests

**Page Startup Order**:
The common loading order for a controller page: required resources first, then each section's first data attempt, then live updates and other background work. Background work may start once every section is either loaded or visibly waiting to retry; a failed section does not block it forever.
_Avoid_: overlapping resource, data, and live-update bursts, background work before visible page state, waiting forever for every section to succeed

**Browser Request Priority**:
The order in which a page starts controller requests. Latching Estop bypasses queued page work; other user commands go ahead of automatic loading and retries; required page startup goes ahead of background updates. User commands are not automatically retried.
_Avoid_: Estop waiting behind reads, user action waiting behind polling, background retry delaying page startup, automatic replay of a command

**Hidden Tab Pause**:
The quiet state entered when a controller page is no longer visible. The tab starts no new loads, retries, polls, or live-update connections; one active bounded request or already-sent user command may finish within its deadline. When visible again, the page resumes from its unfinished step.
_Avoid_: hidden polling, hidden retry loop, aborting a useful response only because visibility changed, restarting completed work on return

**Background Poll**:
A bootstrap-owned ongoing page work item that repeats on a caller-set cadence after page startup: it pauses while the tab is hidden, runs at most one attempt at a time, applies its caller's retry backoff, and can be stopped by its owner. The footer version display and the setup page's profiler card are Background Polls, not page sections.
_Avoid_: ad hoc interval loops, per-module visibility handling, a second retry mechanism beside the bootstrap

**Section Request Handle**:
The request surface a section loader receives from the Common Page Bootstrap: calls made through it automatically carry the section's cancellation signal and Operation Deadline category, so a loader does not thread the signal into each request by hand. The raw signal remains available for work the handle cannot express.
_Avoid_: manual signal threading in every loader, per-page cancellation ownership, a global abort lane

**Operation Deadline**:
The bounded lifetime assigned to one kind of controller request. Ordinary page work uses a short measured deadline; known longer operations use an appropriate longer deadline and visible progress. A deadline extends only when measurable forward progress occurs.
_Avoid_: one timeout for every operation, indefinite request, extending on meaningless activity, stopping healthy long work while progress is visible

**Response-Phase Watchdog**:
The bounded safety guard for an admitted, ordinary non-SSE HTTP response. It covers the response phase after application admission; it does not promise coverage of connection acceptance, request parsing or upload receipt, or intentionally long-lived live updates. The response phase begins at the first byte the controller writes, not at admission, so time spent building a body or receiving an upload is outside it. Implemented as a session send override, the one point every response byte passes through on this stack, so it covers the controller's own responses, the web library's, and static assets alike; a breach drops the connection and releases the request's in-flight slot (ADR 0024, superseding ADR 0020).
_Avoid_: end-to-end request watchdog, upload watchdog, SSE timeout, a guard that only covers routes the controller writes by hand, a breach that closes the socket but keeps the slot

**Page Load Memory Recovery**:
The controller condition after page-loading activity stops: request and connection counts return to their resting values, usable heap settles within a measured warmed range, failed allocations stop increasing, and the controller remains responsive without a panic, reboot, or power cycle. The concrete pass/fail envelope (heap/largest-block range, cooldown timing, resting-count definitions, failed-allocation rule, stop conditions) is locked in ADR 0017, scoped to production builds only; the rapid-refresh/3-tab-burst and Mobile Safari scenario classes remain explicitly open pending further evidence rather than carrying invented numbers.
_Avoid_: judging only whether a page appeared, comparing only with cold boot, accepting a lower heap level after every cycle, hiding recovery behind a restart, applying the same envelope to the profiler build

**Page Failure**:
An operator page is unusable or fails to finish loading while the controller's diagnostic HTTP endpoint still responds. Diagnostic reachability does not make the page healthy or recovered.
_Avoid_: recovered page, healthy control surface, HTTP blackout

**HTTP Blackout**:
The operator UI and diagnostic HTTP endpoint are both unreachable while the controller still responds at the network layer. It is a stop condition, not successful pressure shedding or Page Load Memory Recovery.
_Avoid_: page failure, network outage, self-recovery

**Survival Path**:
The serial Console: the one operator surface that still answers when HTTP admission refuses everything. It depends on no network, no heap admission decision and no browser, which is what makes it a guarantee rather than a concession. Distinct from the diagnostic HTTP endpoint, which is an HTTP concession under pressure and still subject to a floor.
_Avoid_: survival set, /api/health as a survival surface, "the health endpoint always answers", diagnostic HTTP endpoint

**Diagnostic Floor**:
The lower largest-free-block threshold applied to the small set of read-only diagnostic paths, so they keep answering under pressure that already refuses ordinary requests. The set is an exact-match list, not a pattern; membership is a deliberate decision per path, and an endpoint's payload being small does not put it in the set.
_Avoid_: admission floor, health endpoint exemption, "small responses are exempt"

**Power-Cycle Recovery**:
Restoring controller HTTP service by physically removing and restoring controller power. It is the only recovery demonstrated so far after an HTTP Blackout and is evidence of failed self-recovery, not an acceptable recovery mechanism.
_Avoid_: browser retry, page refresh, self-recovery

**Refresh Resilience**:
The expectation that a normal browser refresh completes or visibly recovers, while rapid repeated refreshes may shed intermediate attempts without harming the controller. After refreshing stops, the final page recovers and the controller returns to Page Load Memory Recovery.
_Avoid_: promising every overload attempt completes, retaining abandoned refreshes, crash or reboot under refresh pressure, requiring a power cycle after the pressure ends

**Common Page Bootstrap**:
The single shared loading and recovery behavior used by every controller page. Each page declares its required resources and sections, while the bootstrap provides the same Page Recovery View, ordering, retry, and visibility rules without requesting a required resource more than once. Validated state model, page rollout order, Operation Deadline categories, generalization gates, and stop/rollback rules are locked in `docs/page-load-recovery-architecture.md` and ADR 0019. Under the **Operator Shell** a page becomes a content module that mounts into the shell: its declaration of resources and sections is unchanged, and leaving it unmounts it and stops any polling it owned while the configuration it already fetched is kept, so returning paints without a refetch and the device pays nothing for a screen nobody is reading (#325).
_Avoid_: page-specific loader copy, external-only recovery dependency, duplicated stylesheet request, different recovery behavior between pages

**Operator Shell**:
The persistent frame every operator surface is shown inside. It owns the nav, the identity, the **Status Plate**, the **Live Page Updates** stream and the **Latching Estop** control, and it survives every navigation; content swaps beneath it as a page mounts and unmounts. So changing what you are looking at never drops the stream and never blanks the droid's state — which mattered enough to decide because the estop lived on two surfaces of twelve, and an operator on the Sequences page had to navigate before they could stop the droid. Addresses are hash routes (`/#sequences`), so a surface stays linkable with no change to how the device serves files. It is a frame, not a view: it carries what the droid is *doing*, never a picture of it (ADR 0048, #325). The estop keeps a generous target at every resolution - a floor on that one control rather than a constraint on any layout (#327).
_Avoid_: workspace (that names a pane composition this project is not building), app shell as a layout claim, a live droid view in the frame, a shell that reloads with its content

**Activity Group**:
How the nav is ordered — by the job a builder is doing rather than by firmware subsystem: **Drive**, **Perform**, **Configure**, **Maintain**. A surface may appear in more than one group, because Sound and Dome are reached for both when driving and when authoring; a group is a way to find something, never a claim to own it. The members: **Drive** carries Foot Drive, Dome, Sound and RC; **Perform** carries Sequences, Sound and Dome; **Configure** carries Configuration, **Parts** and **Wiring**; **Maintain** carries Maintenance, WiFi and Firmware (#288). **Dashboard** sits outside the groups as the landing, since it answers *what is my droid doing* rather than *what am I doing*, and guided **Setup** sits outside as a takeover rather than a destination (#325).
_Avoid_: one home per surface, workspace, a group that owns its members, grouping by subsystem

**Surface Anatomy**:
The shape every operator surface follows inside the **Operator Shell**, so a builder who has learned one screen has learned them all: a title that is the name in the nav and nothing under it, sections whose heading carries a count, a state or a provenance and never appears bare, the work area (a table, a picture or a form), the acts available named beside the thing they act on, and a feedback line. It is drawn under one identity, the inside of the droid - an instrument panel: dark surfaces, the dome's panel lines as structure, the droid's blue as the single accent, mono readouts, icons from one small drawn set and no emoji - so the theme comes from structure and color rather than ornament. It carries what #327 fixed (dark only, amber and red reserved for state, computer resolution) and adds what #327 left to "the frontend work": where things sit. A surface that departs from it is a defect, not a taste (#395, ADR 0066, amended 2026-09-18).
_Avoid_: a question or tagline under the title, a purpose clause as a subtitle, design system (a component library this project does not ship), theme or skin (the identity is part of the anatomy, not a switchable layer), template, workspace, a generic web app look

**Maker Voice**:
The register of every sentence a builder reads: short droid English, one or two dry sentences, a physical consequence, never a narrative or a wellness question. The title is the name; a note sits beside the choice; `.prose` is only for an irreversible or stranding act. Rules in `docs/ui-copy-voice.md` (#175, #407, 2026-09-18).
_Avoid_: a page question, a why-paragraph on an ordinary card, contrast-and-feel essays, wellness questions, philosophy of measurement, firmware vocabulary in operator copy

**Status Plate**:
The one recessed instrument plate the **Operator Shell** carries on every surface, holding the chips that say what the droid is doing. A chip earns its place only if seeing it would change what the operator does next - which is what cuts eight chips out of the 112 keys `/api/events` streams: estop, drive armed, RC link, **Non-RC Control**, **Sleep Mode**, speed preset, **protoR2link** and sound link, ordered by what bites fastest rather than by subsystem. It shows **values, not exceptions**, in fixed positions, so it is read by muscle memory rather than scanned; a plate that is empty when all is well cannot be told from a plate that has stopped updating. Telemetry - uptime, heap, signal strength, loop rate - is **Dashboard**'s and never the plate's. A chip is a **route, not a control**: clicking one goes to the surface where that thing is changed and never changes it, the **Latching Estop** being the single exception, which acts in place (#325). The whole plate carries **one freshness state**, because everything on it arrives on one stream and its age is one fact: the chips keep their last values and the plate says how old they are - *waiting*, and therefore never amber (#324, #327).
_Avoid_: status bar, a pill per page, floating boxes, a plate that blanks when the stream drops, telemetry on the plate, a per-chip freshness marker

**Ignored Input Notice**:
The rate-limited notice the **Operator Shell** shows when input arrives for something that cannot act on it - a stick moved while the feet are disarmed, a command sent into a latched **Estop**, a motion request with no **Non-RC Control** consent. It names what is off, and that thing's **Status Plate** chip is the route to where it is changed, so the notice says *what* and the chip says *where*. It exists because the silence is otherwise total: the reference's own UX review made *"nothing on screen tells you the drive is disarmed when you move a stick"* its first finding, and the operator's eyes are on the droid, not the page. Rate-limited rather than per-event because RC input arrives at 50 Hz (#324).
_Avoid_: a notice per rejected command, an error (nothing failed), a modal, dropping the input silently

**Dashboard**:
The landing page at `/`: live health, the traffic-light grid, and the telemetry the **Status Plate** refuses - uptime, heap, signal strength and the rest of what `/api/events` carries that would not change an operator's next move (#324). Called Dashboard in the nav, the browser title and the docs alike; `data-page="home"` stays an identifier and is not operator vocabulary (#288). The operator surface is designed for computer resolution and is not limited to tablet sizes; Dashboard is the one surface that may be optimised for tablet reach, because it is the one an operator holds while the droid stands on a stand (#327). It is also **where a droid is performed**: the Sequences a builder mapped to their **RC Channel**s are its big targets, with a stop and the **Stand Down Sequence** always in reach, and a full-screen posture clears nav and chrome away for a droid on a stand at an event. That makes controls on Dashboard deliberate rather than drift - it already carries estop, sleep, mood and operation mode - and it does not touch #324's rule, which is about **Status Plate** chips. The posture never detaches from the **Operator Shell**: hiding the nav never hides the **Latching Estop** (#330).
_Avoid_: Home, landing page, status page, a performing surface of its own, a show mode

**Configuration**:
The operator surface for declaring what the droid is made of - fitted Hardware Components and their component types, LED Strip routing, Droid Identity. Split out of the former Setup page so that declaring hardware and inspecting the controller are separate destinations (#288).
_Avoid_: Setup, Settings (as this page's name; a **Setting** is one stored value), Hardware page

**Maintenance**:
The operator surface for inspecting and repairing a controller that is already configured - Serial Status, Diagnostics, Memory Profiler, the crash dump download, Backup & Restore, reboot. The other half of the former Setup page. It also carries the single deliberate way back into guided Setup once that run has ended (#297). Serial Status keeps only the **live** link readout; the lane, bus and baud it used to assert as fact belong to **Wiring** (#293).
_Avoid_: Setup, System, Diagnostics page, Tools

**Backup**:
The file a builder saves to their computer holding what they made on the controller, and the three parts a restore may write on their own: their **Sequence**s, the droid's **Configuration**, and the **RC Map**. Three because they go stale at three different rates - a Sequence changes when the builder writes one, Configuration when a linkage is rebuilt, and the RC Map on the day, since it is the running order and restoring a month-old one before a show changes what the droid will do (#330). A restore **replaces** the part it writes and never merges into it, and a file holding more Sequences than the droid stores restores the first ones in file order up to its cap and names the rest on the receipt (ADR 0056, amended 2026-09-25), so a builder knows what they have without reading a report; a copy of what is about to go is offered first, and a failed save stops the replace. Restoring onto a different **Board Variant** writes only the parts that name no pin, and says on the receipt what it left behind. The file carries all three and records the Board Variant that wrote it (#448). The Configuration is **written in the shape it is read**: a restore sends back what the backup holds, an **Output** as the addressed row the droid reports, and an older backup is translated once, at the restore, and nowhere else (ADR 0068).
_Avoid_: partial restore, merge, a part per endpoint, a name the restore panel does not already use, flattening what was read into what is written

**Wiring**:
The destination that answers *"I am holding a wire: where on this board does it go?"* - one diagram of the running **Body Controller**, every wire that is run from it (each **Output** with a **Part** on it, and each **Board Lane** whose component is fitted; an Output with no Part and a lane Not fitted draw no line, #411), and the printable wiring sheet, which is the same document from one generator so the bench copy and the screen copy cannot disagree; the sheet carries the same **parts wiring table** as text, never its controls (#463). *Which Part is on each Output* is set here: the part-first picker and its announce-before-move question moved from **Parts** to Wiring on the operator's review (2026-09-28, #411: *"the page we have "parts" is where you do the "wiring" ie mapping of parts to the board outputs is weird to have in a page called "parts"*), reversing the 2026-09-19 split, and the *Unused* list went the other way, to **Parts**. The Outputs it draws are whatever the running firmware reports (operator: *"the outputs is supposed to be dynamic, thats the whole point of the wiring and "mapping" we have"*). It is a reference first: the sheet and its generator write nothing. What a builder sets here is **part-first**: a **Part**, the **Output** it is on, and on that same row what is on the wire - its servo, or its **Light Type**. An Output with a Part on it is wired and one with none is free, and both are rows of that **one parts wiring table** - its free Outputs a row, the Parts on no Output pills under *add a part*, the serial links and the fitted products a read-only group, each product's wiring card opening on its own row; there is no second per-Output status view under the drawing or anywhere else (operator, 2026-10-01, #463: *"I have many many times questioned these outputs traffic lights section under the drawings"*); there is no separate wired switch (operator, 2026-09-29, #411: *"it was meant to define and wire a body part/panel to a output (GPIO) and then for each you then define what servo type, same way for light on a part"*). This reverses the Output plates of 2026-09-18 (#369) and the 2026-09-19 rule that each Output's servo is picked on **Servos**. It is rendered from the **Board Lane**s the running firmware reports, and **each wire is named first by what is printed on the board** - the PCB silkscreen, as `docs/pin_map.md` records it (on artoo-esp32 every one of them is printed ARM1-ARM5) - and then by what protoR2 calls it. The board is shown as the builder's chosen **Body Controller** product picture, not as a word. Each wire takes **its own color and line type**, the way a real loom is told apart; that color names a wire and carries no state (**Status Color**). It draws **control signals only**; power wiring is up to the builder, and is described, never drawn (#293). Operator, 2026-09-19 (the Wiring design review): *"the wire lines in the drawing should initally say what pcb silkscreen label and then what we have now"*, and *"Do NOT use the term 'in use' that sounds weird for droid wiring"*. Below the parts wiring table, Wiring lists **what does not line up**: each answer the builder gave set against what the droid reports, every row in one of four states - *declared*, *observed*, *contradicted*, *not probed* - with the answer to change and a link to where it is changed. It is the screen's only: every observed value in it is live, so the printed sheet carries none of it (#454).
_Avoid_: a hand-drawn diagram, a static image anywhere in the pipeline, drawing power distribution, a fallback board that is not in the droid, "in use" for an **Output** (say *wired*), **"lead"** for a wire (operator, 2026-09-20: one word, and it is *wire*), "driven"/"drives", "loom" as a heading (say *the wires*), a wire named only by protoR2's word when the board prints another


**Parts**:
The destination that answers *what parts are on my droid, and which have no output yet*: the droid picture, the parts list, and the *Unused* list of **Part**s no **Output** claims, each one with the same Output bar **Wiring** carries, so a Part is put on an Output here too (operator, 2026-10-04, #463, overturning 2026-09-28 on #411: *"we REALLY need to make things more clear and improve the UX"*). The mapping itself is one table read from three ends - Wiring part-first, **Servos** output-first, and this page's picture and list - picked through one bar and one save, never two copies that can disagree. The output-first projection, its bulk actions (#318) and the calibration dial (#291) live on **Servos**, and **Find by Moving** on **Wiring** (#411) (operator, 2026-09-19, #412: *"move bascially all of the "Outputs" section pieces to the "Servos" page. They all seem related to servo calibration"*). It sits in the **Configure** **Activity Group** beside **Wiring**, which answers the neighbouring question - *where does this wire go, and which Part is on it*. The **Droid Build** is stated at its head, because everything a Droid Build does is decide which Parts are offered and drawn, and #333 already made fitting a Part an act performed on this list (#288). Guided **Setup** could not host it: #297 made that one-shot, and this is a table a builder returns to every time a linkage is rebuilt or a servo moves to a spare output. The name is the model's head term in the plural on purpose - the page is where a builder meets every Part of their droid (#296).
_Avoid_: mapping page, assignment page, Setup, Bench (that word is already spent on **Bench-Mode** and the **Bench Runbook**)

**Servos**:
The destination for the servos a builder actually has: only the **Output**s with a **Part** on them, each named by its Part and by what its board prints. An Output with no Part is not listed, and with none the page says to put Parts on Outputs on **Wiring** (operator, 2026-09-29, #411: *"why is the servos page hardcoded to list out these when I have no parts defined with wiring?!"*). Which servo is on an Output is chosen on **Wiring**, on the Part's row. On each Output here you drive it (Open, Close, Stop, or a typed width sent once), record its ends with the calibration dial; **Find by Moving** is on **Wiring** (#411); *centre all* sits over the section. It is the output-first side of the mapping that **Parts** reads from the part's end. There is no separate test section: testing a servo is driving its Output (operator, 2026-09-19, #412).
_Avoid_: "Test a servo" as a section of its own, "Servo on each output" (say *Servo assignment*), calibration on Parts

**Lights**:
The destination that answers *what lights my droid has, how each one is lit, and what I can tell it to do* - every **Part** whose **Part Kind** is a light, grouped by where it sits. It is not a page about any one lighting product, and an LED strip is a **Light Type** rather than a thing on the droid (operator, 2026-09-20: *"LED strip is simply one of the differed light types we can assign to a droid part"*). A light protoR2 drives names its **Light Type** and its settings, and reads *on*, *off* and *flash* with brightness for *how far* - the words ADR 0049 gives every Part, so one word means one thing across the droid. A **dome light** names no Light Type, because the dome controller owns its hardware; it offers that controller's own modes and colors instead, under the labels a **Sequence** already shows, and what it shows is commanded intent and never device truth (ADR 0045) - unless the dome reports: a dome that runs **protoR2astropixels** is shown as its **Dome Report**, labelled as the dome's (ADR 0045, amended 2026-12-31). Which wire carries a light is **Wiring**'s answer, not this one. A row added to the **Droid Parts Catalog** appears here with no code change once it is on the droid: **a body light appears only when a Part-first row on **Wiring** puts it on an Output**, and **dome lights appear when the **Dome Controller** is fitted**, because they never go through Wiring (operator, 2026-09-29, #411: *"we have hardcoded listing of these two lights even when there is no such things defined in the wiring config"*). This reverses *choreograph first, wire later* for this page: a **Sequence** may still name a light that is not wired, but Lights does not list it.
_Avoid_: LED page, "LED Strip" as a section, "not driven" for a **dome light** (the dome controller drives it and this surface commands it), naming an **Output** or a **Board Component Label** here, a control for hardware nothing drives

**Find by Moving**:
How a builder discovers which **Output** drives a **Part** when nothing on the droid is labelled: from a **Part**'s row on **Wiring** (it moved from an unwired Parts row to **Servos** on 2026-09-19, #412, and to Wiring on 2026-09-30, #411: under part-first, a Part with no Output is listed there), protoR2 steps through the free servo Outputs - no Part, no **Light Type** on the wire - nudges each one briefly, and records the assignment when the builder says *that one moved*. The nudge is **bounded and symmetric about where the Output already is** - never to an endpoint, and never to a recorded end that may not exist - because an unassigned Output is almost always an uncalibrated one, where the first move is a jump rather than a ramp. A free Output has no pulse, so the firmware drives it for the length of the run only, bounded like the calibration dial's hold (ADR 0064: a short expiry when the nudges stop arriving, a ceiling, and any **Estop** or **Sleep Mode** lets it go); the run never writes its wired tick, and it holds one Output at a time: taking the next lets the one before go, and a **Part** or **Light Type** put on the Output it holds lets it go at once. Taking an Output puts its recorded centre on the pin first, moved inside the part of the cautious band a nudge can be symmetric about (1100-1900 us), which is a jump on an uncalibrated servo. It is motion, but like every browser-initiated servo move it asks for no **Non-RC Control** consent - that flag has never reached `POST /api/servo` (ADR 0064). Any **Estop** ends the run, and a run nothing responds to ends with the Part still *- not wired -*. It is the calibration dial's own philosophy turned on the mapping problem: you do not know which output it is in advance, you find it by driving (#296).
_Avoid_: auto-map, auto-map by name (an **Output** carries no name to match against), wiggle-to-pick (the reference's term, and for choosing an RC device)

**Setup**:
The guided first-run wizard, and nothing else. It continues the flow WiFi Provisioning already starts - a fresh controller is unprovisioned and every component toggle is off, so the operator is walked from a connected controller to a declared droid in one numbered pass, every step skippable. Reaching the last step ends the run for good and Setup leaves the nav; Configuration is the surface an operator returns to for every later change. Maintenance carries the single deliberate way back in, for a builder who skipped it or rebuilt the droid wholesale (#297). *A declared droid* is literal: one of the steps asks the **Droid Build**, so the run ends with the droid's own parts known rather than only the components fitted to it. The run **ends by saying what it changed** - the answers given and the concrete effect of each, with the destinations now reachable - rather than with a farewell or a next instruction. Its rail carries the answered questions and nothing else: the second tier the reference puts there holds what it calls jobs, and ours became destinations with permanent addresses, so a second door to them inside a surface that leaves the nav would be the drift #288 closed (operator, 2026-09-08). WiFi Provisioning remains the separate first-boot networking term for the networking step itself.
_Avoid_: naming a configuration or maintenance page Setup, using Setup for ongoing configuration, a Setup entry that persists in the nav, treating Skip as unfinished

**Foot Drive**:
The wheeled drive subsystem - the feet, their controller and their speed presets - named in full on every operator surface rather than a bare "Drive". Adopted before the collision arrives: once a body servo controller and the Dome ESC are both drive controllers, an unqualified "Drive" names three things (#288). The `drive` domain label, the Drive State Zone and `drive`-prefixed identifiers are unchanged.
_Avoid_: Drive alone in operator copy, feet drive, foot motors, wheel drive

**Foot Mixer**:
What turns the droid's one speed-and-steer command into one command per foot, for a **Foot Drive** whose two foot controllers cannot do it themselves - a pair of **Flipsky Mini V6 MK5** ESCs, one per foot. The left foot gets speed plus steer and the right speed minus steer, each held to the speed limit on its own, so the cap is the ceiling on either foot, turning or not. It sits below the drive seam, inside the backend that needs it: a hoverboard mixes for itself and never uses it. Its three Settings are **reverse left foot**, **reverse right foot** and **swap feet**; swap comes first, so reversing the left foot always acts on the foot that ends up on the left (#541). A foot's reverse is a fact about how its motor is wired, not a **Servo Output**'s, so the **Endpoint Pair**'s no-invert-flag rule does not reach it.
_Avoid_: steering mixer, differential, tank mix, invert flag for a foot

**Smooth Drive**:
The droid pulling away, turning and stopping gently: the **Foot Drive**'s speed and steering ramp to what the radio or the browser asks for instead of jumping there, on every Foot Drive and from both. It is set by five Settings on the Drive page. Three are times, not rates, as ADR 0052 does for body parts: **time to speed** (from a stop to the speed limit), **time to stop** (from the speed limit to a stop, the stick or the direction button let go) and **time to full turn** (from straight ahead to full steering). Two soften the stick: the **steering limit** lowers full steering to a percentage of the speed limit without touching speed, and the **response curve** softens both around the stick's center and still reaches full output at full stick (#627). Speed's times sweep the live speed limit, and the time to full turn sweeps full steering; one set of values serves all three speed presets. A time of 0 makes that move immediate; all three 0, the steering limit at 100 % and the curve at 0 is Smooth Drive off, which is how a droid comes after an update. A safety stop is never ramped - the **Estop**, every Failsafe Layer, no valid drive source and every commanded stop give zero at once - and driving afterwards starts from zero. Over VESC UART, a hold of both feet while the droid looks for or waits for an ESC restarts the ramps from zero too. A reversal slows to zero, then speeds up the other way. A ramp the foot controller keeps of its own (a hoverboard's fixed one, a Sabertooth's stored one, a **Flipsky Mini V6 MK5**'s own on R/C PWM) adds to it (#626).
_Avoid_: soft start, acceleration limit, ramp rate (it is a time), easing (a body part's word)

**Drive Shaper**:
What makes **Smooth Drive**: one fixed step per drive frame in DriveTask, after the drive arbiter and before the Foot Drive backend, on speed and steer before any **Foot Mixer** (`include/drive_shaper.h`). On every frame it clamps the resolved command to the live speed limit, scales steer into the steering limit's range, applies the response curve to both, then moves its own speed and steer towards the result by the Settings' times, speed held to the live speed limit and steer to the steering range. It is reset to zero by `failsafeActive || stopNow`, and by a Foot Drive that held the feet at zero on its last frame (`DriveBackend::feetHeld()`). What it outputs is what is sent and what the status reports (#626).
_Avoid_: ramp filter, slew limiter, a second arbiter

**Flipsky Mini V6 MK5**:
The Flipsky **Foot Drive** product protoR2 supports, a VESC 6 ESC listed with VESC 6.02 firmware, with 7.00 the recommended release, one per foot, on firebeetle2 only. It is connected by R/C servo pulse, or by VESC UART with the second ESC reached over CAN. A builder picks it in the **Component Picker**; the hoverboard stays the default (#531). Other Flipsky V6 models, the Mini FSESC6.7 PRO and the Dual FSESC6.7 Plus among them, are not it. Prose names it in full; code identifiers name its backend `flipsky_vesc` (`PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC`) (operator, 2026-12-05).
_Avoid_: bare "MK5" (too generic to name anything), Mini V6 (names two products), "Flipsky VESC" or VESC alone for the product

**Component Picker**:
The per-category chooser listing the components supported today as selectable and the components on the roadmap as visible but unselectable. One builder with two homes - the Configuration page and guided Setup - so the two cannot show different lineups, and so a card behaves identically in both. Its cards carry **three** kinds of entry (#297; the operator, 2026-09-17: three, and no fourth):

| Card | Selectable | Says |
|---|---|---|
| supported product | yes | fitted, and driven today |
| roadmap product | **no** | planned, not built |
| *not fitted* | yes | nothing in this category |

*not fitted* is a **card** rather than a checkbox, because declining a category is an answer like any other, and it clears that category's Component Toggle. There is no *something else* card: nothing in the Component Registry can represent an unlisted part, so such a card would behave exactly as *not fitted*, which already says what still works (#369). A family whose one product is always present - the **Built-in servo outputs**, the Body Controller's own pins - carries no *not fitted* card, and the Body Controller family is shown, not chosen: the board this image runs on is what the builder has (operator, 2026-09-18). A roadmap card is **not a control at all** - static content, not a disabled button - which is what keeps it out of the availability state machine #288 excluded it from and makes "greyed but still clickable" impossible. There is no "stands in" card: saying an unlisted part will probably work through a protocol we support is a *might*, and #303 gave "might" no home. The product image is the card's main selection highlight, the thing an operator matches against the hardware in their hand; a card still missing its photo is a cosmetic gap and must never read as a part the board cannot take. **A line drawing is not that gap**: on the **legacy** asset set every card carries a drawing in place of a photograph, which is the normal and finished state there rather than something missing, and the card lays out the same either way (ADR 0065).
_Avoid_: a wizard-only lineup, a config-only lineup, two pickers, a separate checkbox for declining a category, a missing photo styled like an unavailable part, a *something else* card, a roadmap card rendered as a disabled control, a stands-in or probably-works badge

**Browser Load Profile**:
The expected controller web workload: primarily one visible Firefox tab, with a second ordinary tab supported; development may add a parallel Playwright Chromium session and briefly reach three tabs. Mobile Safari is a focused WiFi recovery check while the controller is serving its own AP, not the general browser-test baseline.
_Avoid_: treating mobile Safari as the common client, testing only Chromium, requiring operators to keep exactly one tab, unbounded browser concurrency

**Supported ESP32 Board**:
The dual-header ESP32 board clone required by the current Artoo Controller PCB — canonically the **artoo-esp32** build target. Firmware and web reliability must work within this board's memory limits; ESP32-P4 Target support does not relax that. **What the filesystem carries is a separate question**, reopened on 2026-09-11: only what is *shown* may differ between boards, so a board with room carries the **default** asset set where this one carries the **legacy** set, and nothing a builder can do differs either way (ADR 0065).
_Avoid_: official Wemos board, **"D1 Mini" or any other product name** (the board carries no branding and no model name; it is a generic clone with a custom GPIO header layout - operator, 2026-09-17), temporary development board, waiting for newer hardware, treating a filesystem difference as a difference in what a droid can do

**Web Server Library**:
A replaceable implementation choice, not a compatibility promise. It may be patched or replaced when needed to provide Page Load Recovery and protect memory on the Supported ESP32 Board.
_Avoid_: preserving ESPAsyncWebServer at the expense of reliability, treating the current library as part of the public API

**Live Page Updates**:
The status, RC, and log updates delivered through `/api/events`, over a stream this project owns rather than one a web stack supplies. A client that cannot keep up within the send deadline is dropped so the others keep receiving; the stream never queues or blocks on a slow reader, because the reader stalling it is usually the single operator who needs it (ADR 0030). Serving the endpoint is not the same as providing Live Page Updates: a vendor EventSource class delivers the same URL while blocking every viewer behind one stalled socket. Keep this interface working while server and transport alternatives are measured. It may change only when tests on the Supported ESP32 Board show that a replacement improves memory behavior and Page Load Recovery without losing equivalent page behavior or silently breaking integrations.
_Avoid_: removing SSE on suspicion, replacing one long-lived connection with rapid polling, breaking the endpoint without measured benefit, a vendor EventSource class, a stream that queues or blocks on a slow client, treating endpoint reachability as proof the stream is this one

**Live Reading**:
What a surface is handed about the droid's live state: the last status frame that carried all six core fields, with each field answering heard, **Waiting** (no good frame yet) or **Unknown** (frames arrive but never carry it). Waiting is a word inside a sentence, an option or a fact, and three moving dots in a slot that holds nothing but the answer; it replaced *Finding out* and *Still asking*, which read awkwardly on every surface (operator, 2026-09-27). One module owns it, loaded and started by the **Operator Shell**: the stream-or-poll choice (one 5 s poll for the whole shell when there is no stream), the frame check and both words. The **Status Plate** reads it the way every surface does. A frame missing a core field is ignored and the last reading stands. The estop is three-valued in it, and a move act is live only on a heard, clear estop: Waiting or Unknown keeps it off, and losing contact with the droid turns the estop back to Waiting while the other fields keep their last value. It covers the status frame only: an Output row's `reported` belongs to the Output rows, and what a page has told the dome is that page's own record (#419).
_Avoid_: a surface reading `payload.estop` itself, a per-surface stream-or-poll block, a per-surface unknown word, a missing field read as the other value

**Unprovisioned Controller**:
A controller that has no valid Device WiFi Settings and therefore cannot yet choose its ongoing WiFi posture.
_Avoid_: fresh public release, first-time binary, factory firmware

**protoR2link**:
The dome-body link subsystem. The canonical operator-facing name for the connection between the body controller and the dome controller. Used in the web UI component label, the **Status Plate** chip and task/issue language (operator, 2026-09-25, #422).
_Avoid_: dome link, dome serial, dome wifi, dome connection

**protoR2link Primary Transport**:
The UART slip ring connection (physical serial over GPIO33/34) is the intended primary channel for dome-body communication. When the slip ring is connected and the dome is reachable, the system uses this path.
_Operator label_: "UART (slip ring)"
_Avoid_: UART2, serial transport, preferred transport

**protoR2link Fallback Transport**:
WiFi UDP is the fallback channel used when the UART slip ring is unavailable or the dome is unreachable over serial. The firmware probes periodically for the slip ring and promotes it back to primary when recovered.
_Operator label_: "WiFi (fallback)"
_Avoid_: WiFi transport, primary WiFi, preferred WiFi

**protoR2link Transport Visibility**:
The active transport (UART slip ring or WiFi fallback) must be surfaced to the operator in the main dashboard dome status badge and the protoR2link component panel. While linked, the transport **is** the protoR2link **health signal**'s value - its operator label, and `UART` / `WIFI` on the **Status Plate** - rather than a separate word beside it (#422). The transport field is available in the `/api/status` `dome_link.transport` response field.
_Avoid_: logging-only transport indication, setup-page-only visibility

**protoR2link Arbiter**:
The body-side decision module that owns protoR2link transport selection: it promotes the UART slip ring, falls back to WiFi, schedules slip-ring probes, gates the heartbeat cadence, and decides sleep-sync sends. Pure logic — it consumes time and link-liveness inputs and emits transport actions; the concrete transports execute those actions. Named after the drive arbiter convention (a module that picks one winner among competing sources).
_Avoid_: transport manager, link state machine, connection manager

**DM:* Sequence**:
A named, time-ordered choreography (for example DM:VADER, DM:CANTINA) that combines sound, dome rotation, body and dome panel motion, and dome light/logic effects under one timeline. A sequence may contain another sequence as one step and stays linked to it, so a builder's own phrases become the vocabulary they compose with and improving a phrase improves everything that uses it (#331).
_Avoid_: macro, script, dome animation (a dome animation is one effect inside a sequence, not the whole sequence)

**Sequence Coordinator**:
The body-side owner of DM:* choreography. It applies lookup precedence, advances the timing cursor, and dispatches each step; dome panel steps use calibrated panel-intent commands rather than raw servo-slot pulses. It is also the only thing that expands a body **Gesture** or a body flutter into individual **Output** moves, and the only thing that holds the **Cadence Floor** between them - which is what keeps a safe pace out of the browser, where a hand-edited or imported sequence could walk around it (#331, #319).
_Avoid_: dome sequencer, raw-pulse panel choreography

**Run Takeover**:
The rule for what each event ends among the things the **Sequence Coordinator** is doing: a sequence, a back to centre sweep or boot pass, a pose, the Gestures, flutters and takes a sequence fired, and a staged ring close. A later run, a pose press, back to centre, Stop, an estop, Sleep Mode, a dome reconnect, an estop clear and waking after Sleep Mode ended a run each have one row, and every row is written in one place (`include/sequence_run_takeover.h`, #502). No dome panel moves on the Coordinator's word during a halt: a staged ring close waits for the halt to end and then starts again from the first panel, the closes an ended run still owed are dropped, because the estop clear or the waking closes every ring panel itself, and the dome link drops a Coordinator panel command it would send under a halt (`include/dome_tx_halt.h`).
_Avoid_: preempt (for anything but one run replacing another), abort rules, teardown

**Command Ownership**:
What decides whether the body answers a community Marcduino command itself or forwards it to the dome: **it owns a command when the command names a **Part** the **Droid Parts Catalog** does not mark `control: dome-link`**. Prefix does not decide it - the body used to consume every `:` and `#` and report success whether it acted or not, which is why 23 commands the dome fork implements were unreachable. Ownership is derived, never declared twice: the catalog is already the one generated declaration (#301), so a routing table or a per-command field would be a second home for a fact that has one. A command naming a Part the body models but no **Output** drives stays the body's and reports `part-not-assigned` at run rather than being forwarded into silence. What protoR2 answers is published; what it forwards it says only that it forwards, because the dialect has no reply channel and what the dome does with it is the dome's to report (#321, ADR 0055).
_Avoid_: prefix routing, a hand-kept token list, claiming to know what a forwarded command did, accepting a command and reporting success without acting

**Catalog Authority**:
The principle that the body owns the operator-facing DM:* namespace, sequence definitions, trigger routing, timing, and Learned Sequence override precedence, while the dome owns its own `:SE` sequences and the calibrated execution of panel intent. A dome that runs **protoR2astropixels** carries no `DM:` sequences of its own (ADR 0072).
_Avoid_: raw servo pulse authority, dome owns all routing

**Panel Intent Command**:
A high-level dome panel command (`:OP`, `:CL`, or `:OF`) that addresses a logical panel or group and lets the dome apply its calibrated movement behavior.
_Avoid_: raw servo pulse command, `:SM` sequence authoring

**Suppression Window**:
The interval during an active sequence in which the body holds its own **Resting Behaviour** (random dome movement and idle chatter) without changing those subsystems' configured modes. Replaces the dome's former seqon/seqoff signalling.
_Avoid_: random disable, seqon/seqoff

**Resting Behaviour**:
What the droid does when nobody is touching it - today its random dome movement and its idle chatter. It is governed by the **Mood** and by nothing else: **it never changes on its own**, so what the droid will do next is always answerable, which is what a builder standing beside a half-fitted linkage needs and what an operator predicting their own droid at an event needs. It is held during a sequence by the **Suppression Window** and **while the droid is driving** - a droid rolling through a crowd does not start turning its dome on its own (#332) - stopped outright by **Estop** and **Sleep Mode**, and yields on the tick a manual command arrives rather than fighting it - the failure the reference documented upstream, where a dome automation write was silently overwritten every loop. Its dome half is **off by default**, so a fresh controller stands still and silent: a starting posture, not a defect (#329).
_Avoid_: idle mode, autonomous behaviour, ambient as a separate subsystem, a behaviour that winds itself up or gets sleepy on its own

**Reaction**:
Something the droid does because it noticed something, rather than because anyone fired it. It is a **trigger binding whose source is a droid condition** instead of a radio channel - the action half, the action registry and every **Sequence** are unchanged, so a builder authors a Reaction where they already bind switches, in a vocabulary they already know. What is new is what may be a source: what the droid is *doing* (drive speed and steer at 50 Hz, a hard stop, going stationary, a track starting) and what its drive *feels* (per-wheel speed and current, so a droid being shoved or held knows it). A source that needs drive feedback reports its own **Availability Family** on a drive that cannot provide it, rather than silently never firing. **What the droid cannot perceive is the room**: there is no proximity sensor and no IMU on any protoR2 droid, and the audio path reports `playState` and `currentTrack` but never a level - so a light can change when a sound starts and can never follow one. Each Reaction carries how long it stays quiet after firing, and one droid-wide floor keeps a burst of triggers from stacking into a chorus. **While the droid is driving a Reaction may light, sound and turn the dome, and may not drive a body Part open** (#332).
_Avoid_: reflex, autonomous behaviour, a reaction as a second kind of sequence, audio-reactive lighting, a reaction that fires silently on a droid that cannot sense its trigger

**Mood**:
How alive the droid is when nobody is touching it, and the one thing that governs its **Resting Behaviour**. There are four, and they are the words a builder arriving from Marcduino already types: `:SE10` **Quiet**, `:SE11` **Full-Awake**, `:SE13` **Mid-Awake**, `:SE14` **Awake+**. One act reaches both halves of the droid - the body sets its own resting cadence, and the same `:SE1x` goes to the dome, which runs its own visual under **Catalog Authority**. The three awake Moods differ on the body **by cadence**: how often something happens, scaled from settings already stored, rather than three names for one behaviour - which is what they were, all three mapping to `$R` (`include/mood.h:82-94`). It is a **Commanded Mode**, persisted and re-applied at boot. **Authoring a Mood is deliberately out of this map's scope** (operator, 2026-09-08): the four stand, and what a builder adjusts is what is already supported.
_Avoid_: mood as a label on sound, a fifth mood, three names for one body behaviour, mood as a sequence

**Sequence Preemption**:
The rule that a new DM:* request cancels the active sequence (with minimal safety cleanup) and starts the new one immediately. Estop always aborts.
_Avoid_: queueing sequences, ignore-while-busy

**Track Stop**:
Stopping the current audio playback only, preserving the configured random/idle mood and bumping the idle cadence so chatter resumes after the normal anti-spam beat. The stop semantics for every non-mood surface: sequence terminal/abort cleanup, the web stop action, and the dome BD:RESET cue (ADR 0010).
_Avoid_: stop everything, bare "stop"

**Quiet (mood stop)**:
Stopping playback and disabling random/idle mood, owned exclusively by the mood system (`$s`, SE10). The only surface allowed to change the configured idle mood; never used for sequence cleanup.
_Avoid_: sequence terminal `$s` authoring, hard stop

**Bounded Audio**:
A sequence audio step whose track is Track-Stopped at any sequence termination, normal or abnormal (`FX_AUDIO_BOUNDED`). Distinguishes long named tracks (bounded to the show) from short category vocalizations, whose ring-out past sequence end is preserved. Factory catalog opts in per step; Learned Sequence audio steps default to bounded with a JSON opt-out (`boundAudio: false`).
_Avoid_: global stop-on-end audio semantics, clipping category ring-out

**Background Track**:
A track that plays **under** what else the droid is saying - music beneath a performance - carrying its own volume, which a vocal fires over without stopping. It is a **Sequence** step like any other sound: a sequence starts a Background Track, fires over it and stops it, so a show is one authored thing a builder can re-tune rather than a live juggling act, and a **Sequence Tempo** finally has music on the droid to line up against. It exists **where the fitted module mixes** - the CHIRP Audio Trigger is a multi-stream board carrying three or more independent streams, while the DY-SV5W and the SparkFun MP3 Trigger are the single-track modules it contrasts itself with (`docs/sound_playback.md`). So it is a **Component Family** capability like every other: a Background Track authored for a module that cannot mix is a **Rehearsal Warning** and a run-time report, and the sequence still saves and still runs without it (#326).
_Avoid_: Sound Bed (its name until 2026-10-03, renamed by the operator; ADR 0054 keeps it), background music as a separate subsystem, a Background Track as a droid-level mode, assuming every sound module can mix, a Background Track that a vocal has to stop

**Named Track (authoring)**:
A canonical, config-backed sound role (the AudioNamedTracks namespace, for example scream, leia, cantina) used as the authoring surface for a sequence's sound steps, so a sequence references a sound by role and follows the operator's configured track number. The Marcduino $NNN and $-letter dialect stays valid at command boundaries for interoperability. **Two layers, doing different jobs.** The fitted module's own address is shown the way the builder arranged it - bank, page and index on CHIRP, `NNN` inside its community category range on a flat module - because that structure is a thing they physically built and can see on their own card. A Named Track sits over it as the portable half, so a sequence survives a module swap or an SD reshuffle. A name read from the module *describes what is on the card*; a Named Track *names a role*. Neither overrules the other because they are not the same claim, and the one real collision - a Named Track pointing at an index whose file changed underneath it - is a **reconciliation the builder resolves**, never a silent re-point (#326; the rule #333 gave a dome reporting a layout that disagrees).
_Avoid_: raw track-number authoring, dollar-command-only authoring

**Factory Sequence**:
A built-in DM:* sequence compiled into the firmware (the C++ catalog). The trusted, PR-reviewed expert surface; exempt from Protocol Check's meta rules.
_Avoid_: default sequence, stock sequence

**Learned Sequence**:
A DM:* sequence defined as a JSON file on the controller filesystem (/seq/), created or edited without reflashing, accepted only after passing Protocol Check, and executed by the same coordinator engine as a Factory Sequence. How many a droid stores is a board fact the droid reports: **five on the artoo-esp32, ten elsewhere**, because there the web image and the sequences share one small partition (ADR 0065, amended 2026-09-25).
_Avoid_: custom sequence, user macro, script

**Take**:
A performance captured live off the sticks and kept - the word a builder already uses, and performance language on purpose. It records **commanded targets rather than raw stick**, so it replays through the same firmware ramp it was performed through, and it names the **Part** rather than an output address, so it survives a re-address. A take is **one object, edited whole** - placed, trimmed and replaced, never stepped through - because a capture is the purest expansion there is and a **Sequence** stores what the builder meant (ADR 0046, ADR 0057). Its captured motion lives in **its own file** that a Sequence references, since a performance does not fit beside one. A take covers whatever the builder mapped to a control before recording, and takes **layer**: a later take over other Parts builds a performance up in passes rather than demanding one perfect pass. Where two takes cover the same Part the later one wins and the overlap is a **Rehearsal Warning**, so nothing is destroyed and two takes can be compared. A **cue** fired during a take is not motion and does not go in it - it lands as an ordinary step beside it, movable and retimable without performing again (ADR 0061).
_Avoid_: recording (the verb, and it collides with audio), a take as a second kind of Sequence, capturing raw stick, editing a take step by step, a take that names an output address

**Timeline**:
The horizontal drawing of a **Sequence** as time — a lane per **Part**, blocks placed by when each step runs, and a marker the builder moves to any moment. It draws the routine the builder wrote, never the commands it becomes; the expansion sits beside it as a second reading of the same steps (ADR 0057). A block is a **span derived from the steps**, an open paired with its close, so a part opened and never closed draws for as long as its own travel takes and then reads as still open when the routine ends — which is how a builder sees what they are walking away from. Its beat grid comes only from a tempo stored on the Sequence and is never inferred. Parts the routine names that no **Output** claims are said once above it rather than marked lane by lane, because on a droid mid-build most parts are undriven and *author before you build* must not read as a screen full of faults. The first one ships **read-only**: it moves the droid only when asked, one pose at a time, and never follows a dragging marker (ADR 0062).
_Avoid_: `scrubber`, a timeline drawn from the expanded commands, a beat grid inferred from the spacing of steps, the droid following a dragging marker, a lane that is not a Part

**Retrained Sequence**:
A Learned Sequence bearing a Factory Sequence's name. It shadows the factory one on every trigger path (RC, web, dome RX) via runtime-first lookup precedence (runtime -> catalog -> alias -> fallback).
_Avoid_: override sequence, patched sequence

**Memory Wipe**:
Deleting a Retrained Sequence, after which the Factory Sequence programming returns instantly (its catalog entry resurfaces in lookup).
_Avoid_: reset, restore, revert

**Stand Down Sequence**:
The one **Sequence** a builder nominates as *put the droid back the way it stands* - what they reach for when something opened at the wrong moment in front of people. It defaults to `DM:RESET` and the surface says plainly what that default does not do: **it leaves the pies open**, deliberately, because an uncalibrated pie driven closed blind can bind. A builder who knows their own linkages points it at a Sequence that closes them; only they can make that call, which is why the choice is theirs rather than ours. It is not the **Estop**, which is for danger and already aborts a run into its own bounded cleanup, and it is not a stop - stopping ends the run, standing down puts the droid back (#330). On a surface its act is an **icon alone, whose tooltip and accessible name say Rest** (operator, 2026-10-04, #451): "Stand Down" read wrong on the button, and **Hold** was not taken because it already names a **Servo Output**'s power-up choice. The term stays Stand Down Sequence in docs and code.
_Avoid_: reset (see Memory Wipe), home all, close everything (nothing closes everything), safe pose, park, Hold (a Servo Output's power-up choice)

**Migrated Sequence**:
A Factory Sequence translated from another community project (a nod to the R2 Builders Guild) and committed into the C++ catalog via the GitHub issue -> PR migration workflow. Not an operator runtime import (see ADR 0007).
_Avoid_: Guild Sequence (the retired runtime-import tier), imported macro, ported sequence

**Lineage**:
The provenance of a Migrated Sequence -- source project, origin URL/commit, and license -- recorded in a catalog code comment and docs/sequence-credits.md. Not a runtime meta block.
_Avoid_: runtime meta block, metadata, credits

**Protocol Check**:
The pure safety validator every Learned Sequence passes on save: name/command/structure bounds, retrain coherence, and conservative effect-class inference. Estop, suppression, and auto-reset remain engine-level invariants the format cannot express a bypass for. It rules on **form** and never on intent -- what the droid will actually do is the **Rehearsal**'s subject, and only Protocol Check can refuse a save (#287).
_Avoid_: linter, schema check, sanitizer, rehearsal (that one advises and cannot refuse)

**Rehearsal**:
The advisory pass over a Learned Sequence at the moment it is committed, which reads the sequence and says what will not happen as its author wrote it. It can never refuse a save, which is what keeps "which one said no" from ever being a question: **Protocol Check** is the only gate. Named for what a sequence is -- a performance -- rather than for the mechanism, and deliberately not a second "Check" (#287, ADR 0044). Its rules are admitted by one standard: **a rule is paid for by a failure this project has had**, because a rule nobody has been bitten by trains an operator to scroll past the list. Another project's bench does not pay for ours, so a rule derived from a reference catalogue and never matched to an incident here does not ship - which is what cuts the near-the-caps and nothing-fires-it rules an earlier pass had called settled, neither having bitten anyone in the years they had the chance. It reads a **Learned Sequence** at save, and a **Factory Sequence** at the moment it is cloned - the point where a factory routine's defects pass into a builder's own work. A Factory Sequence nobody clones is never read, and there is deliberately no build-time checker over the catalog (operator, 2026-09-08).
_Avoid_: linter, pre-flight check, sequence lint, validation pass, dry run (nothing is driven), a rule ported from another project's catalogue

**Rehearsal Warning**:
A **Rehearsal** finding that says the sequence will not do what its author wrote. It still does not block, because certainty is not authority: the author can know what the droid cannot -- a linkage rebuilt since calibration, an output deliberately driven past its recorded ends.
_Avoid_: error, lint error, validation failure, blocker

**Rehearsal Note**:
A **Rehearsal** finding worth knowing that does not change what the sequence will do. The lower of the two levels a finding carries, and there is no third one however certain a finding is -- "error" belongs to **Protocol Check** alone. The test between the levels is what the author *wrote*, not what they probably meant: a sequence that lights a part and never turns it off performs exactly as written, so it is a Note. Promoting a rule because authors usually mean otherwise turns the level from a definition into a judgement per rule (#287).
_Avoid_: info, hint, suggestion, nitpick

**Rehearsal Gap**:
A statement about the **Rehearsal**'s own reach rather than about the sequence: a rule that could have applied to a step and could not be evaluated. Distinct from a finding, and governed by a different rule -- a finding says something is wrong and owes the author a fix, a gap owes them the truth, so "a finding with no fix is a complaint" does not reach it. A gap still says what *would* close it. Something simply inapplicable is not a gap and stays silent: a light has no travel time, so not timing one is not a gap (#287).
_Avoid_: unchecked warning, skipped rule (a rule that did not apply was not skipped), coverage

**Dome Layout View Model**:
The canonical element IDs and generic capabilities the body editor and Sequence Coordinator use to reason about what exists on the connected dome and what an operator may select. Sourced from the dome's `/api/dome/layout` when connected, with the stated **Dome Design**'s complement as offline fallback (#333; a hardcoded vendored MK4 until a builder could say what dome they built). It is a reasoning and rendering surface, not a saved-sequence storage format.
_Avoid_: panel model storage, structured step format, persisted canonical IDs

**Body View**:
The drawing of the droid a builder reads state from — a recognisable R2-D2, the Star Wars astromech, front and rear, with each part drawn where it sits. **The features drawn follow the builder's design origin**, the **Body Design** and its **Design Variant** (MrBaddeley MK4 Complex or Basic), so it never shows a part that design does not have (ADR 0063, amended 2026-09-18). Its job is showing **many parts at once**, which a named list cannot do; finding a part is not its job, because a body part's name already carries its location in a way a dome part's number never does. It shows **one kind of state at a time and says which** — what the droid was last told, or what a **Sequence** says at a chosen moment — because both are commanded intent and would otherwise be indistinguishable. For a reporting dome's parts the live kind is the **Dome Report** instead, a third kind of state, labelled as the dome's; the body's own parts stay commanded intent, because nothing reads a body servo back (ADR 0063, amended 2026-12-31). On **Parts** a **click only ever selects**: the acts available on the picked Part are named beside the drawing, which is also where its explanation lives, visible rather than on hover (ADR 0059). On the **Dashboard**, the **Moving parts** card carries only the body and dome drawings, and there a click on a drawn door, panel or arm **opens or closes it**, under the same guards and from the same decision as Parts' press; a refused click sends nothing and says why (operator, 2026-09-28, #372). A part can be **moved from it on a deliberate press** - run through its travel and back as one command - and like every other browser-initiated servo move it asks for **no Non-RC Control consent** (ADR 0063, corrected 2026-09-09; ADR 0064). That flag has never reached `POST /api/servo`. It is one card with three faces - **Front**, **Rear** and **Dome (Top)** - the dome kept top-down because an elevation cannot fit every panel. An open Part fills with the accent, as the dome picker always has, and closed spends no color. The legend is a fixed list of seven one-word states (Closed, Open, Unmeasured, Limp, Unassigned, Unfitted, Picked), always shown. The "Other part" slots are not drawn and not listed beside it: they stay names for off-model hardware on the Parts table (ADR 0063, amended 2026-09-19, #408).
_Avoid_: an abstract layout of boxes standing in for the droid, drawing parts this droid's Body Design and Design Variant do not have, color standing for what a Part is, live state and a Sequence's moment drawn together, a click that adds or assigns, placing your own parts on the drawing

**Saved-Sequence Storage**:
A single dome panel step in a Learned Sequence persists as a Panel Intent Command string (`{ "type": "dome", "cmd": ":OP01" }`) per ADR 0008, and the Dome Layout View Model does not change that: canonical element IDs and capabilities are resolved to command strings before save. A panel step that says how far keeps that string and adds `howFar`; the run sends it as the fork's `:MV`. ADR 0046 supersedes ADR 0008 in exactly its two places, and #438 built both. A **Gesture** persists as what the builder meant (a set token such as `"set": "ring"`, or `"parts"` as Part ids, with its shape and spread) and is resolved only when it runs. A sequence inside a sequence persists as `{ "type": "sequence", "ref": ... }`, naming the phrase by its stable `id` (or a Factory Sequence's fixed name) and never by a name a rename can orphan; it is spliced in when the run loads, so editing the phrase changes every caller. A sequence may carry the optional top-level `tempo` block, and a step its `beat` beside `t`, at `format: 1` (ADR 0058).
_Avoid_: persist a single panel step by canonical element ID, persisting a Gesture as the panels or Outputs it meant on the day, linking a nested sequence by name, dual-write storage

**Coordinator Resolution**:
The body-owned translation between the Dome Layout View Model (canonical element ID + capability, for example `P1 + open`) and the persisted and executed Panel Intent Command string (for example `:OP01`). The dome layout contract never exposes command strings, servo slots, or channels; the command mapping lives only in the protoR2 coordinator.
_Avoid_: dome owns command mapping, raw command strings in the layout contract

**Panel Command Target**:
The body-owned value (ring numeric such as `01`, or pie alias such as `P1`) held in the static `PANEL_COMMAND_TARGETS` map keyed by canonical panel ID and panel kind. Combined with a capability prefix (`:OP`/`:CL`/`:OF`) it forms a Panel Intent Command. The map is bounded to the **Droid Parts Catalog**'s commandable set across every design, so a **Dome Design** can never change what saves (#333; it was bounded to MK4 alone until a design could be stated); a layout element marked commandable but absent from the map is shown as unmapped, non-actionable, with a diagnostic, and never authored.
_Avoid_: deriving command targets from aliases, guessing unmapped commands

**Element Alias**:
An alternate name for a dome element (for example `FHP` for `HP1`) used only for vocabulary, display, and search. Aliases never carry command semantics; deriving any behavior from an alias re-introduces the hidden coupling removed from the dome layout contract.
_Avoid_: alias as command source, alias-driven behavior

**Layout Read-Model Boundary**:
The Dome Layout is an editor-time read-model artifact: it is parsed, validated, and cached only in the browser. The body firmware relays its bytes without parsing, and runtime sequence execution (RC, web, dome RX triggers) never depends on the layout or the browser cache. Saved sequences stay command-string based and run unchanged whether or not a layout was ever fetched. Runtime availability awareness, if ever needed, is a future compact non-geometry status summary, not firmware layout parsing.
_Avoid_: firmware parses layout geometry, runtime gated on layout cache, layout as a control protocol

**Editor Availability Gate**:
The browser-editor rule that the connected dome layout gates new authoring but never invalidates existing saved content. New picker authoring requires `in_layout && commandable && mapped && active && !disabled`; otherwise the element is visible-but-not-actionable, or hidden when `in_layout:false`. Existing saved steps always load, edit, and save, carrying non-blocking advisory warnings by severity tier: `inactive` (advisory, not currently commandable), `disabled` (maintenance, operator-suppressed), `in_layout:false` (layout mismatch), `unmapped` (coordinator cannot author new steps). Protocol Check never gains an availability dependency.
_Avoid_: hard-block save on unavailable target, availability inside Protocol Check, disabled invalidates saved step

**Part Kind**:
What a **Part** usually is — servo-driven, a light or display, an indicator. Successor to the catalog's `lit:` annotation, and it has replaced it: the notes on six lit dome panels are six light Parts declaring `kind: light`, each linked by `sits_on:` to the panel that carries it (#357). It is **advisory in principle, never a constraint**: it gives a Part its own treatment on a surface and lets one query a surprising mapping, and it never refuses one, because plenty of builds move something the reference drawing shows as a display (#320). A Part with no declared Kind is one the catalog does not classify — the escape-hatch slots are whatever the builder wired to them — which is not the same statement as classifying it as something that moves. The treatment **removes** what the Kind cannot promise: a light has no travel, throw, position or **Output Release**, so a surface omits them rather than showing them as zero, since a zero still reads as a promise about movement. A light Part does not carry how it is lit - that is its wire's **Light Type**, and a light on no wire of ours has none.
_Avoid_: part type, part class, component type (that one names what is fitted to an **Output**, not what the Part is)

**Light Type**:
What protoR2 puts on the end of one of its own leads to light a **Part** - *LED strip* today, and a list that grows. It is the light half of the same answer a servo gives as its model, because both say what is physically on that wire; it is therefore a property of the **Output**, and a **Part** inherits the type of the wire it is on. **A dome light has no Light Type**: the dome controller owns its hardware, and protoR2 reaches it by forwarding documented commands (ADR 0045). A droid may have **several lit body Parts, each on its own wire** with its own type and settings (operator, 2026-09-20).
_Avoid_: light kind (that is **Part Kind**), LED type, a lighting product as a type (*AstroPixels* and *Teeces* name a product a builder fits, not what is on our wire), "AUX LED", a Light Type on a **dome light**

**Output**:
An addressed row that drives one or more **Part**s: an **Output Address**, the Parts it drives, and a **kind** saying what is on the end of the wire. Usually one - but a wire ganged to two parts that always move together names both, so nothing physically driven is invisible to the software; two Parts on one Output cannot move independently, which is a **Rehearsal Warning** rather than a refusal (#296). Rows are mixed by design — a servo, an RGB strip and an indicator chain sit in one table — because an Output Address is where a wire plugs in, whatever it plugs into. What is on the wire is one answer in two vocabularies: a servo's model where it drives a servo, a **Light Type** where it lights something. Kind decides which columns a row carries at all, so a light row is not a servo row with five meaningless fields (#320).
_Avoid_: channel, slot, Servo Output (that names one kind of Output), an Output that shares a Part with another Output

**Servo Output**:
An **Output** whose kind is servo: one physical servo the body drives, carrying - beyond every Output's address, Part and kind - its calibration (open/centre/close), its **Motion Profile**, its **Output Release**, its boot behaviour (limp, go home and hold, or go home and release - limp by default, and calibrating an Output never ticks it), component type, and a `calibrated` bit. The boot pass is generated, so the **Cadence Floor** paces it and twenty-three Outputs never start together (#286). Outputs are addressed rather than named so a body servo controller can add rows instead of forcing a rewrite; the model is deliberately not bounded by the current boards' pin budget (#286).
_Avoid_: channel (says which bus, not which servo), servo slot, arm, Servo Output for a row that drives something other than a servo
_Note_: narrowed 2026-09-08 from naming every row in the table, when a row gained the ability to drive a light (#320). The wider term is **Output**.

**Motion Profile**:
The three things a builder sets about how a **Servo Output** moves, and the answer to *what does this part feel like*. **Speed is a time**: how long a full throw takes, end to end. **Acceleration is a time too**: how long the move spends getting up to that speed. Both in milliseconds, because a time is the physical consequence a builder can check with a stopwatch, where a rate is something they have to convert into one - and mis-reading a rate as a time is the error the reference paid for on its own bench, where speed 80 with acceleration 10 reads as ~344 ms and is really ~940 ms. **Easing is the shape of the move, not its rate**: `none` stops dead on the number, `soft` eases the acceleration itself in so a long linkage or a heavy panel breathes into motion, and `overshoot` aims a little past the target and settles back, which is what makes a pie read as snapping open rather than arriving. **Overshoot never passes the recorded ends**, so on an Output whose `calibrated` bit is unset it has none to work within, degrades to `none`, and the surface says so. It lives on the Output, so a builder sets a heavy door's character once; only a **Gesture** overrides it (#286, #319). **It is the body's alone**: the dome firmware moves its own panels and holos, and the body reaches them only through the dome's existing commands (**Catalog Authority**), so a dome Part's feel is not a Motion Profile (#414). **A new target mid-move keeps the speed the Output already has**: it carries on into the new move, never faster than the profile's full-throw speed and never braking harder than its acceleration, or brakes to a stop and sets off again when the new target is behind it or too close to stop for. A move from rest is unchanged. A Gesture's override shapes the whole of such a move, the restart included (#442, 2026-10-03).
_Avoid_: speed as a rate, a stored travel time beside a rate (one number, the other derived), easing as a kind of acceleration, overshoot bounded by the absolute pulse clamp

**Output Release**:
The bounded hold after a **Servo Output** reaches its target, after which its drive is cut so the servo stops holding position. It exists so a jammed, mis-wired or fought part cannot grind indefinitely under held drive. In normal operation the release is scheduled from **arrival**, not from when the command was issued, because the motion model runs in firmware and knows arrival exactly; any new command to that output cancels a release pending on it. **The calibration dial suppresses it** for the one Output it holds, because release fires exactly when the builder has stopped moving a Part in order to look at it - and a struggling servo is only audible while it is being driven. Two firmware bounds replace it there and the page can extend neither: a short expiry when commands for that Output stop arriving, and a ten-minute ceiling from when the dial took it. Either one leaves the Output limp and says so, and one press resumes (ADR 0064). Why an Output is limp is said in **one set of words wherever it is shown** - Servos, Parts and every other surface read it from the one reader of an Output's live state, never from a table of their own (#421). **Estop and Sleep Mode release every output at once and command no position**: driving many outputs together is the documented brownout path (the 2026-06-17/-18 fix; `src/tasks/sequence_catalog.cpp:205-212`), and a browned-out board drops the parts anyway and clears the toggle latches as it goes. A released output is limp, not moved — release says nothing about where the part ends up. **It is a Servo Output's field and a light row does not carry it**: release exists so a jammed, mis-wired or fought part cannot grind, a light can fight nothing, and stretching a hazard control over a device with no hazard would put a word on a row where it means nothing - **kind decides which columns a row carries at all** (#320, #318). What **Estop** does to a *light* is therefore a separate question and an open one: the engine resets dome lights at sequence end but not on estop-clear, so a latched estop leaves the holos running today (#320).
_Avoid_: sleep-when-idle, sleep (that names a droid-wide mode), detach, park, torque off, a per-surface word for why an Output is limp

**Output Address**:
Where an **Output**'s wire physically plugs in: `(driver, channel)` — for example LEDC channel 3, or board 1 pin 4 on an expander. It is wiring, not identity; moving a servo to a different address must never change what a sequence means. **An Output is called by what the running board prints beside its pin** - its **Board Component Label** - on every screen, in the Console's list and completion, and as the word typed in the Console and sent to the API: `ARM1`..`ARM5` on artoo-esp32, `GPIO 49` / `GPIO 50` / `GPIO 4` / `GPIO 5` / `GPIO 51` on firebeetle2, where the IO shield prints only the number. There are no protoR2-wide output names and no split into "arm" and "AUX" kinds: all of them are **Output**s, and whether one can carry the LED strip is a fact about that Output on that board. `arm1`..`aux3` survive only as hidden ids in saved settings and config keys. Sequences store **Part**s, so no sequence names an Output. Operator, 2026-09-19: *"the AUX and ARM labeling are pure Artoo PCB specifics and not at all relevant to firebeetle and future boards, hence that should not be hardcoded"*.
_Avoid_: pin, slot, channel number on its own, "AUX line" / "arm output" as a kind, an Output name shared across boards (ARM1..AUX3 hard-coded), "Utility Arm 1" / "AUX 1" as an Output's name

**Endpoint Pair**:
A **Servo Output**'s `open` and `close` pulse widths, which are **directional**: a reversed linkage is simply `open > close`. A Servo Output has no invert flag and no consumer may add one; every consumer takes the min and max of the pair. `centre` is the third position and is not derived from the other two.
_Avoid_: invert flag, reverse flag, min/max endpoints

**Droid Parts Catalog**:
`docs/droid-parts.yaml` - the one declaration of every **Part** on the droid design and its **Part Kind**, and the source both the firmware and the browser are generated from rather than a document either reads at runtime. Every entry it declares reaches both generated outputs, so the compiled id the **Protocol Check** vocabulary gate accepts is the whole catalog: a builder who wires a spare output to a breadpan door records that door's own id rather than an escape-hatch slot (operator decision 2026-09-11, #358). Its `control` column says what is DRIVABLE and never what is NAMEABLE - the dome still owns execution of panel intent under **Catalog Authority**, which decides who drives a Part, not who may name one. Entries are build-time; `other1`..`other10` are the escape hatch so an off-model part wired to a spare output is never unnameable (#301). Its `control` column also decides **Command Ownership** - a community command naming a Part not marked `dome-link` is the body's to answer, and everything else is forwarded (#321).
_Avoid_: a runtime-editable parts file, a firmware table hand-maintained beside the YAML, two catalogs for one droid

**Part**:
What the droid is made of, part by part — a utility arm, a charge bay door, a dome pie, a PSI, the Magic Panel — identified by its key in the **Droid Parts Catalog** and carrying a **Part Kind**. A light is a Part exactly as a panel is, and a device that both moves and lights is several Parts, one per thing an **Output** drives — a holoprojector is a pan Part, a tilt Part and a light Part (#320). Sequences and RC bindings reference the Part; an **Output** records which Part it drives. Part names are identity; the **Output Address** is where the wire plugs in. A Part being *known* and a Part being *driveable here* are separate facts: naming one no output records is legal to author and reports `part-not-assigned` when run, so the droid's own wiring - not the catalog - decides what moves (#301). A Part is driven by **at most one Output**: assigning it to another Output *moves* it rather than sharing it, which makes the conflict unrepresentable instead of merely reported. **A move is announced before it happens, on every surface that can make one** - the part-first table, the output-first table, guided **Setup** and any import alike - naming the Part, the Output it leaves, what that Output keeps and what the Part will move with, and asking with the verb. The firmware refuses a move that does not name the Output the Part is leaving, so no surface can take a Part off an Output without having read it there first, which is the moment it has what it needs to ask. Choosing *- not wired -* on a Part's own row, and putting an unwired Part on an Output, take nothing from anywhere and are not asked (#347). Operator surfaces label a Part with its plain-English alias - *Left body door*, *Dome pie 1* - with the Printed Droid shorthand alongside on dome parts, and the `cad_name` reaching the bench through **Wiring**, the declared bridge between the two naming systems. A builder does not rename a Part, so a screenshot, a support request and a shared sequence read the same on every droid (#296).
_Avoid_: channel, actuator, output (an output drives a Part, it is not one), treating an unclaimed Part as an authoring error, a per-droid rename, a CAD name as the operator label

**Droid Build**:
Everything protoR2 knows about which droid it is bolted into: a **Dome Design** and a **Body Design**, each with a **Design Variant**, together with the **Fitted Parts** they seeded and any **Common Addition** the builder added. It is what a builder means by "my build". A Droid Build **seeds and never fences** — it decides what a builder is offered and what the mapping views draw, and it never decides what they may author, assign or run. Stored on the device like any other operator answer, so a second browser or a cleared cache meets the same droid; no firmware logic branches on it (ADR 0047, #333). Stated at the head of **Parts**, the surface its answer changes (#288), and asked once during guided **Setup** - one step carrying both designs and both variants, rendering the same builder that Parts renders, so the two homes cannot drift; it is the same one-builder-two-homes rule the **Component Picker** already follows (#297).
_Avoid_: model, droid model, treating a Droid Build as a constraint

**Dome Design**:
The published droid design the builder's dome was built from — MrBaddeley MK4, MK3, or none at all — chosen from cards where a design we carry is selectable, one we intend to carry is an inert roadmap card (#298), and **my own build** is always selectable and seeds nothing. It seeds the dome half of the **Fitted Parts**, decides which complement the dome map draws, and replaces the hardcoded vendored MK4 at tier 3 of the **Layout Fallback Hierarchy**. It is the builder's statement, not the dome's: when a connected dome reports a layout that disagrees, the difference is surfaced for the builder to resolve and is never silently overwritten (#333).
_Avoid_: dome model, treating a reported layout as authority over the stated design

**Body Design**:
The published droid design the builder's body was built from, answered separately from the **Dome Design** because a real droid is a mixture — an MK4 complex dome on an MK4 basic body is the ordinary case, not an edge case. It seeds the body half of the **Fitted Parts** and decides what the body views draw. Unlike the dome half it has no second authority: nothing reports a body complement back, so the builder's answer stands alone (#333).
_Avoid_: droid design as a single value, body model

**Design Variant**:
The second field beside a **Dome Design** or **Body Design** — *basic* or *complex* on the designs that publish both, in MrBaddeley's own words (MK4's sparse variant was misnamed *simple* here until 2026-09-18, and a build stored under that spelling still reads as *basic*, #409). Each design declares its own variant set, which may be empty, so the control appears, repopulates and disappears with the design chosen rather than offering one fixed axis everywhere. A variant is not cosmetic: it decides which complement is drawn, and a basic dome cannot grow the complex pies without being replaced, so drawing the maximal complement at a simple-dome builder would promise parts they can never fit (#333).
_Avoid_: complexity as a droid-wide switch, a variant set assumed common to every design

**Fitted Parts**:
The **Part**s actually on this builder's droid — the truth a **Droid Build** holds, as against the **Dome Design** and **Body Design** that merely seeded them. A builder adds a Part their design does not carry and drops one they never fitted, and nothing downstream is gated on the result: a Part outside the set is still authorable, still saveable, and still reports `part-not-assigned` at run if no **Output** claims it (#301). Surfaces draw the chosen design's whole complement and mark what is not fitted in its own treatment, distinct from the dimming that means nothing drives it yet. Adding an unfitted Part is a named act the surface offers once the Part is picked, never a meaning attached to the click itself (ADR 0063). "Fitted" is deliberately the same verb as the Component Picker's *not fitted* card (#297) — both mean physically on this droid. There is no third *planned* state: a builder choreographing for the arm they print this weekend fits it early (#333).
_Avoid_: part set as a whitelist, a planned or on-order state, treating an unfitted Part as an authoring error

**Common Addition**:
A **Part** in the **Droid Parts Catalog** that belongs to no design and is offered to every droid — the two utility arms, the gripper arm and its claw, the interface arm and its tool, the things builders bolt on. Never seeded by a **Dome Design** or **Body Design**; once fitted it draws and behaves exactly as a design part does, carrying its own bearing, position word, name and lane. It is not the `other1`..`other10` escape hatch: that exists for a part we have no word for, while a Common Addition is one we do. All six body arms are Common Additions, never fitted by default: `utilUp` and `utilLo` (which carry MrBaddeley CAD names but are optional on every MK4 build, operator's verified mapping 2026-09-18, #409), and `gripArm`, `gripClaw`, `interArm`, `interTool`, which carry `cad_name: null` (#333).
_Avoid_: off-model part, other slot, unmodelled part, seeding a Common Addition with a design

**Panel Group**:
A body-owned coarse authoring concept (All, Pie, Ring) that resolves to group Panel Intent Commands (`:OP00`/`:OP14`/`:OP15` and their `:CL`/`:OF` forms) and drives the `piesOpen`/`ringOpen` latches from ADR 0008. Groups are not Dome Layout elements; the picker derives visible group membership from each element's `panel_kind`. Group availability stays coarse: controls are offered whenever the panel picker is available, are never blocked by inactive or disabled members, and show an advisory only when zero members are currently available. A Panel Group is not the set a **Gesture** spreads across, and the difference is a safety one rather than a shade of meaning: a Panel Group resolves to the one command that drives every member at once, which is the group close the 2026-06-17/-18 brownout fix forbade the body to auto-emit, while a Gesture over the same members is paced.
_Avoid_: group as a layout element, per-group safety gating, dome-owned groups, treating a Gesture's set as a Panel Group

**Sequence Tempo**:
The beat a sequence is written against, so a step or a **Gesture** can be placed on a beat rather than at a millisecond - a wave one Part per beat, pies alternating every two - and so a whole routine can be retimed by changing one number. A tempo read off a track is **advisory and always editable**, never a fact: the analysis folds metric levels, and the specimen that proves it is Cantina, whose ~200 BPM reads as 127.8. So an analysed tempo is offered with its **levels** - the tempo heard, its half, two thirds, three halves and double, each with how strongly the track repeats there - and the builder picks one (#14). Beats resolve to absolute milliseconds before the **Sequence Coordinator** schedules anything, so nothing about run-time timing becomes less deterministic than it is today (#331). It comes from one of three routes and **says which**: the builder types it, drops their own copy of the track in to be analysed, or **taps along to the track playing on the droid** - the route that always works, because it needs no file and is the only one that uses the audio protoR2 actually has. Every route carries a **confidence** - the analyser's own figure, or the spread between taps - and a weak one is a **Rehearsal Warning** rather than a refusal, since an analyser that can say no is the authority this term refuses to make it. The sequence keeps the tempo, its source, its confidence and a hash of what was analysed; a step placed on a beat keeps **the beat beside the millisecond**, so retiming re-resolves rather than rewrites and nothing needs undoing. A hash that stops matching is a Rehearsal Warning too - the audio behind a sequence can change with the sequence untouched, because a sound is named as a role and the operator's config supplies the number (ADR 0058). A builder puts a step on a beat by **picking the beat**, not by dragging until something lands near one - the sequence already stores the beat, so picking is exact and needs no pointer, which is what a bench needs. **A move's duration may be a span of beats as well as its start**, so a move can fill a bar; what is stored is still a time (ADR 0052), and a tempo raised until the part cannot keep up is a **Rehearsal Warning** on the slowest throw, never a refusal. **Where bar 1 starts is set by the builder** - a tapped tempo's first tap is it - because a downbeat guessed from onsets is the part of this that measurably does not work (ADR 0060).
_Avoid_: BPM as a measured property of a track, tempo as authority, beats surviving into the engine's schedule, a detected tempo that cannot say how sure it was, a beat-placed step stored only as a millisecond, a snap mode that restricts which beats may be picked, a snap tolerance measured in screen pixels

**Gesture**:
One authored move spread across several **Part**s - a wave round the ring, both breadpan doors alternating, six pies shaking - carrying a shape, the Parts it spreads across, and how it spreads across them. It is authored as one thing so it can be re-tuned as one thing: a builder never writes the per-part offsets, which is what a **Learned Sequence** costs today, `DM:CANTINA` spending 26 steps on a two-beat alternation and `DM:RESET` seven on one safe close. Its order comes from where the Parts physically are, not from the order they were listed, and it keeps meaning what the builder said rather than the parts that existed the day they said it: "the ring, clockwise" is worked out against the droid as it is when it runs, so fitting the eighth panel puts it in every Gesture that names the ring with nothing re-authored. A Gesture is two independent choices - what each Part does, and how the move travels across the set - with speed, easing and how far each Part travels as parameters of the Gesture rather than baked into the name of an effect. **Coordinator Resolution** decides who performs it: a dome Gesture resolves to what the connected dome can execute under **Catalog Authority**, and a body Gesture is expanded by the **Sequence Coordinator**, which is the only thing that can hold a safe cadence there. What a Gesture can express is set by what a builder needs to say, never by the command set a particular dome firmware happens to ship today (#331). A Gesture may also carry **how often it repeats and how far**, which is how a builder turns a track into a routine: point the shape at a group, say every how many beats, and it runs the length of the track. That is deliberately not a generator - it produces **one editable object** rather than a routine to take apart, because editing the expansion is what ADR 0057 refused and what ADR 0046 exists to prevent (ADR 0060). A repeating Gesture never runs past the end of the sequence that fired it. With no extent stated it runs to the track's end or the sequence's end step, whichever comes first, and a pass still under way at the end step is cut there, so terminal cleanup is the last thing the run moves. The Rehearsal warns when that cut will happen (#438). A dome Gesture is one of the dome's `$` commands. The dome runs it in its own servo order, at its own speed, and all the way, so direction, start, speed, easing and how far shape only a body Gesture, and the Rehearsal says so for the dome.
_Avoid_: macro, group command, brick, a fixed list of panels, defining the vocabulary from the dome's current commands

**Body Step**:
The step that moves one body **Part**: the Part, a **Move Shape**, how far it goes as a fraction of that Part's own throw, and - for a flutter - how long it goes on. It is its own step type rather than a body target smuggled into a dome command's payload, on the precedent `STEP_DOME_ROTATE` set for a body-owned motion step. Speed, acceleration and easing are not on it - those live on the **Output**, and only a **Gesture** overrides them, so a builder's choreography travels and their physics does not (#286). Naming a Part no **Output** claims is legal to author and reports `part-not-assigned` at run (#301). A Part left open when the sequence ends stays open: the engine undoes nothing, and the author writes the close exactly as they already must for pie panels (#319).
_Avoid_: servo step (a body Part may be a light), body command, arm step, raw pulse step

**Move Shape**:
What a step or a **Gesture** says one **Part** does: **open**, **close** or **flutter** - the same three the dome's **Panel Intent Command** already carries, so one word means one thing across the whole droid. The surface names them by **Part Kind**: a servo Part reads open/close/flutter and a light Part reads on/off/flash, while the stored shape is one token either way, which is what lets a Gesture spread one shape across a mixed set. "How far" reads as travel on a servo Part and as brightness on a light. A body flutter is performed by the **Sequence Coordinator** rather than by the dome. A flutter swings for its length and **ends closed**, on the dome and the body alike, and owes no later close (ADR 0049, amended 2026-10-02; #319, #320, #453).
_Avoid_: motion type, block shape, effect, a second vocabulary for lights

**Cadence Floor**:
The minimum spacing the **Sequence Coordinator** holds between body **Output**s it starts, when it expands a **Gesture** or a flutter. It exists because overlapping servo inrush is what browns a controller out. It applies only to moves the body generated: steps an author wrote by hand keep their timing and earn a **Rehearsal Warning** when they overlap, because pacing what you generated is not rewriting what somebody wrote. It also paces a **bulk motion** an operator starts from the output table - *put every output back to centre* is asked for once and **expanded and paced by the body**, never stepped through by the browser, because keeping the safe pace out of the browser is the reason the Floor lives in firmware at all. That is why a bulk motion is not the many-at-once shape ADR 0043 refused for estop and ADR 0049 refused for terminal cleanup: those are emitted automatically with nobody deciding, and this one is chosen by an operator standing at the droid (#318). The number is settable and **unmeasured on the body** - the 2026-06-17 brownout was measured on the *dome* controller, whose seven ring servos share the dome supply, and the body has never browned out - so the default is a stated conservative guess awaiting a bench run, never a dome figure quietly adopted as body truth (#319; the same answer #318 owes bulk actions on the output table).
_Avoid_: the ~450 ms cadence (that figure is the dome's), a fixed firmware constant, pacing hand-authored steps

**Layout Fallback Hierarchy**:
The browser's ordered choice of which Dome Layout to render, separating geometry freshness from runtime-state freshness. (1) Live: body proxy returns `200` with a supported `schema_revision` -> use geometry and runtime availability. (2) Cached live: live fetch fails (`503`, timeout, invalid JSON) but `localStorage` holds a prior live layout with a supported schema -> reuse the cached geometry but mark runtime availability stale/unverified. (3) Stated-design fallback: no usable cache -> render the complement of the stated **Dome Design** with runtime availability unverified (#333). (4) Unsupported schema -> the stated-design fallback plus a visible warning; never partially trust geometry or state from an unsupported schema, including anything cached from one. Geometry may be cached or stale; runtime availability is trusted only when freshly live.
_Avoid_: trusting stale runtime availability, partial trust of unsupported-schema data

**Setting**:
One value the droid stores that a builder can change - the top speed, how long the dome pauses between idle turns, an **Output**'s time to full throw or its LED count. A Setting belongs to the droid or to one Output, and an Output carries its own. Each Setting is declared **once**, and every door that reads or writes it - a page, a restore, the **Controller Console** - goes through that one declaration, so one door cannot take a value another refuses, and a Setting that takes words takes the same words everywhere. What a Setting accepts is ruled on by the droid, once; a page never keeps its own copy of the range. A refused value reaches the page in the builder's words and with its unit, from one table that must have words for every Setting, so a wire name has no path to a screen (ADR 0059). A rule that spans Settings - three speed presets that must differ, an end kept inside its band - sits beside them rather than inside one. An act on an Output (capture an end, swap the ends, move a Part) is not a Setting, and neither is a **Record**; both still declare the fields they can refuse, so the one table words them too. The same table's entry is where every page takes a Setting's label and when it takes effect; the firmware declares the timing and the check holds the two equal (ADR 0068, amended 2026-09-26, twice).
_Avoid_: config key, param, option, a page-side copy of a range, a wire name in a refusal, a page's own label or timing for a Setting

**Record**:
Values the droid stores that the builder, or guided **Setup**, states together and that only mean something together - the **Droid Build** (both designs, their variants, the **Fitted Parts**) and guided Setup's record of where its run stands and which steps the builder was shown. A Record is not a **Setting**: its fields carry rules that span them (a design and its variant arrive together, the Fitted Parts arrive whole), and nothing downstream is gated on it. Each Record is one module that owns its fields end to end - their check, answering field, reason and accepts; their merge onto the **Working Snapshot**; their GET answer; their NVS save and load and when they are saved - behind one interface every Record shares, so the **Apply Core**, the **Commit Step** and GET loop over the Records as they loop over the Settings (ADR 0068, second amendment of 2026-09-26, #432).
_Avoid_: a Record field treated as a Setting, a Record checked or merged by hand at each door, **Console Record** (one line the Console answers with, unrelated)

**Apply Core**:
A pure module behind a write path: it reads parameters through a Param Source (a function-pointer name lookup), validates and applies them onto a working snapshot, and returns field-level errors, an applied-fields record, and plain-data actions. A refusal carries its **field, reason and accepts as data** beside its sentence, and every adapter answers from the data: no adapter, and no page, reads the sentence to find which field failed or what it would take (#425). Its side effects live in one Commit Step shared by every adapter; the HTTP handler and the Controller Console are transport adapters over the pair and own only their own response rendering (ADR 0011, amended by ADR 0036). The write-path counterpart of the pure GET JSON builders; cores: `api_config_apply`, `api_rc_map_apply`, `api_audio_apply`.
_Avoid_: handler helper, inline lambda validation, validation util, handler-owned side effects, an adapter parsing a refusal's sentence

**Dispatch Core**:
The transport-free module behind an action **Operation**: it applies every guard the action has, sends the command, and returns an outcome that each adapter words for itself. One per subject, kept beside what it guards, never a single central action module.
_Avoid_: handler guard, per-adapter gate, reproduced check, global action function

**Commit Step**:
The transport-free side-effect sequence that completes an Apply Core's operation - runtime-state synchronization, Commanded Mode setters, persistence where required, the canonical log and result effects - kept beside its Apply Core (one per core, never a global commit function), run inside that operation's **Write Window** so two adapters cannot interleave a write, and called identically by the HTTP handler and the Controller Console, so that no adapter carries its own copy of the effects or of the lock (ADR 0036; ADR 0011 amended 2026-09-04). It answers with a plain outcome and refreshes the caller's Working Snapshot rather than returning a second one.
_Avoid_: post-apply block, handler tail, per-adapter persistence, global commit function, adapter-held lock, snapshot-returning outcome

**Write Window**:
The one guarded span of a config write: the lock taken, the cache read into the **Working Snapshot**, the **Apply Core** run, the **Commit Step** run, the lock released - all before the answer is rendered. One per write operation, kept beside its Apply Core and called by every adapter, so no adapter holds the lock and a writer that skips the window is caught rather than silently losing another writer's change. The one-field writes Core 1 makes are outside it by design (ADR 0011, amended 2026-09-24).
_Avoid_: lock scope, adapter-held lock, config transaction, global write function

**Working Snapshot**:
The one per-request copy of the configuration that a write acts on: the Apply Core validates and applies onto it, the Commit Step commits it and refreshes it with the committed state, and the adapter renders from it. A write makes exactly one; nothing below the seam makes another. Distinct from a Zone Snapshot, which is a read of live state (ADR 0011).
_Avoid_: by-value snapshot, post-commit copy, "the snapshot" without saying which

**State Zone**:
A commented block of `RobotState` fields with exactly one owning writer (a task or the failsafe gate). The owner writes its fields directly; every multi-field read crosses the seam through the zone's snapshot (ADR 0012). Zones make the shared struct navigable: to change a field, find its zone; to read related fields consistently, capture its snapshot.
_Avoid_: global blackboard access, ad hoc multi-field reads

**Commanded Mode**:
A `RobotState` field legitimately written from multiple surfaces (RC binding, web page, Controller Console, dome cue, boot init): stationary, sleep, active mood, Non-RC Control. Commanded Modes are written only through `commanded_modes` setter helpers, which own the transition rules (for example the stationary-release drive-on cue) and the config-cache sync. Live toggles sync the cache by field, never NVS and never a whole-snapshot round trip.
_Avoid_: inline mode writes, per-surface transition rules, snapshot round trip for one field

**Zone Snapshot**:
The atomic multi-field read for a State Zone: a plain struct plus `copy<Zone>Locked()` (caller holds the mux) and `capture<Zone>()` (takes the mux). Consumer captures compose several zone copies inside one critical section, so a page response reads one generation of state. First instance: `FailsafeDiagnostics` (ADR 0012).
_Avoid_: field-by-field reads across separate critical sections

**Audio Config Map**:
The canonical home of the config-to-audio schema knowledge: the ConfigSnapshot to AudioPlaybackConfig mapping, named-track projection, chirp NVS-key tables, `$`-command table, binding unpackers, and the ConfigReader-seamed binding refresh (ADR 0013). Both the audio task middle and the api_audio Apply Core consume it; adding a sound slot or category starts here. The playback policy stays config-free behind it.
_Avoid_: per-surface mapping copies, mapping tables in task files or handlers

**Step Core**:
A pure `step(state, inputs) -> actions` module that owns a task's per-tick decisions: the task loop gathers inputs, calls the step, and executes the returned plain-data actions. Decisions live in the core; execution outcomes stay in the loop adapter. Instances: the protoR2link Arbiter (ADR 0005) and the Audio Step Core.
_Avoid_: state machine class, task helper, manager

**Audio Step Core**:
The audio task's Step Core (`audio_task_step`): it owns the enable/disable/sleep/init-retry lifecycle transitions, command-to-playback-request translation with sleep gating and relative volume, playback-policy invocation, and the gating of status/catalog work. The task loop is its adapter and owns driver calls, dome-UART arbitration, and RobotState audio-zone writes.
_Avoid_: audio lifecycle manager, audio coordinator, dispatch switch

**Component Toggle**:
A runtime `components.*` setting declaring whether a hardware subsystem is fitted and in use. Off means inert, not merely unconstructed: the disabled subsystem performs no recurring per-tick decision work, no recurring writes to shared safety state, no recurring queue sends or log emission, and spends no ongoing CPU or memory on its behalf. One-time transition work at boot is allowed. A toggle change is a Staged Component Switch: it is saved immediately but takes effect at the next boot, so tasks read their toggles once at startup rather than every iteration.
_Avoid_: unconstructed-only off, construction-gate-only toggle, live per-tick toggle reads, disabled subsystem reporting signal events

**Epic Branch**:
A rare long-lived branch (`epic/<name>`) holding all work of one multi-ticket epic issue. Sub-issue slices are committed directly to it; it reaches `main` only through a PM-approved PR at epic closure or an explicitly PM-called milestone merge. Scoped to one epic issue and coexisting with ordinary short-lived branches — not a development phase.
_Avoid_: phase branch, dev branch, per-ticket PRs inside an epic

**artoo-esp32**:
The canonical name for the build target pairing the classic-generation dual-header ESP32 board clone with the artoo.uk Artoo Controller PCB (env/variant id `artoo_esp32`). A fully supported, first-class target. It carries the **legacy** asset set, which is named for what the set holds and never for the board: **this target is not a legacy board**, and calling it one is still wrong (ADR 0065).
_Avoid_: classic, legacy board, clone build, legacy as a name for the target itself rather than for its asset set

**ESP32-P4 Target**:
The chip-level build target covering any ESP32-P4-based controller board. It owns chip-wide facts, including the lack of a native radio and need for an external network-backend seam, but not a particular companion chip or transport (ADR 0028).
_Avoid_: firebeetle target, Hosted WiFi as a chip property, naming the chip layer after one board

**Board Variant**:
The per-physical-board layer under a chip target: pin map, fitted devices, transport/reset wiring, lifecycle requirements, quirks, and one build environment. Adding a variant costs a pin map, a build environment, and a size-budget entry that also tells the toolchain which chip the environment builds for (ADR 0028).
_Avoid_: board port, per-board fork

**firebeetle2**:
The Board Variant for the DFRobot FireBeetle 2 ESP32-P4 development board, including its fitted ESP32-C6, C6-over-SDIO transport, reset wiring, and co-processor lifecycle. The name and those topology facts refer only to that physical board.
_Avoid_: firebeetle2 for chip-wide concepts, throwaway mule

**Board Component Label**:
A per-Board-Variant display string, declared in `include/component_labels.inc`, naming where a Component Toggle's subsystem is physically connected on that specific board — e.g., artoo_esp32 shows "S1" for Drive. For a subsystem toggle it is shown as supplementary detail (such as a tooltip), never as the toggle's canonical name (ADR 0033). **For an Output it IS the name**, on screen and as the typed word (ADR 0033 *Amendment 2026-09-19*; **Output Address**). Every board declares one for each of its Outputs, and where the board prints only a GPIO number the label is `GPIO <n>`.
_Avoid_: component name, toggle name, PCB silkscreen text as a subsystem toggle's identity, a board with an Output that has no label

**Builder Recommendation**:
The project's purchase advice about a Board Variant: whether the developer docs tell a builder to buy that board. Purely a statement in builder-facing documentation — it changes no code, no Board Capability Gate, and no support level, and a board carries the same support whichever way it reads. It turns on things a Board Capability Gate deliberately cannot attest (ADR 0029): retail unit consistency, whether a defective unit has a realistic recovery path, and what that recovery costs a builder who is not an equipped expert.
_Avoid_: recommended board (collides with the recommended ongoing WiFi mode), pass tier, support tier, certification

**Board Capability Gate**:
A compile-time `PA_CAP_*` declaration of what topology a board's fitted hardware can support — a single yes/no fact, or (per ADR 0029's 2026-08-26 amendment) a set of mutually-exclusive supported options with one default, such as a Board Variant's drive backend. It controls linking and not-on-this-board UI state; it does not attest successful co-processor provisioning, boot, initialization, or runtime reachability (ADR 0029).
_Avoid_: compile-time component toggle, feature flag, capability as a runtime setting, runtime-ready signal, a narrowed set standing in for a flash budget (a Gate states what the board can be wired for; what fits in the image is a different tier's answer, ADR 0042 amended 2026-09-09)

**Board Lane**:
A per-**Board Variant** declared value naming where that board routes a signal — the drive lane is GPIO 16/17 on artoo-esp32 and 20/21 on firebeetle2. Declared at compile time beside the Board Capability Gates and carried to the browser in the same manifest, so no operator surface keeps its own copy of one board's wiring. A Gate answers whether the board *can support* something; a Lane answers *where it is routed*. Where the lane itself fixes what travels on it, it carries that too - protoR2link's baud and **Component Protocol** (9600, Marcduino, `include/board_lane_wire.h`, #369) - so a page states the link's fixed facts from the firmware; a lane whose wire belongs to a **Component Member** (Foot Drive, Sound) carries only its pins.
_Avoid_: board capability (a Gate is a yes/no or an option set, never a value), pin map entry (that names a row of a document), pin numbers written into page markup

**Build Feature Flag**:
A compile-time `PA_*` flag, chosen per build environment and always defined as 0 or 1, declaring whether this firmware image was built with an optional feature such as the heap profiler. It is a developer choice about the image — not a fact about the board, and not an operator setting; a feature built out is absent from the image, not merely off. **It answers "is it in this image" for everything the image carries, files included**: a picture that ships to one build environment and not another is this tier's answer and not a fifth one, which is what the **Board Capability Gate**'s own `_Avoid_` line already pointed at — *what fits in the image is a different tier's answer* (ADR 0065). Each file declares which build environments carry it, so the fact sits beside the file rather than in a list that goes stale.
_Avoid_: build-stripping flag, developer toggle, compile-time component toggle, feature flag (unqualified), a per-board list of files kept apart from the files themselves

**Asset Set**:
Which pictures a build environment's filesystem image carries. Two exist: the **default** set, which carries photographs, and the **legacy** set, which carries a line drawing in place of each photograph. **Only what is shown differs** — the surfaces, the choices and the behaviour are identical on every board, and nothing a builder can do depends on which set their image holds. What is shown includes **reference content**: text and pictures that explain how to wire, power or fit a product and change nothing the droid does, such as the product wiring cards on **Wiring**, which the default set carries and the legacy set does not (ADR 0065 as amended 2026-09-30, #458). Which set an image carries is the **Build Feature Flag**'s answer; the name describes what the set holds and never the board that carries it (ADR 0065).
_Avoid_: legacy board, a reduced feature set, a cut-down image, a drawing described as a missing photo, an asset set deciding what a droid can do, a placeholder where one set carries reference content the other does not

**Component Family**:
A category of interchangeable hardware a droid can be built with — sound modules, drive controllers, servo controllers — whose members are reached through one interface and asked what they support rather than identified by name. Sound is the first and so far only one: three modules behind a common interface with a capability bitmask. A family exists for a category wherever the project supports more than one product in it — a project fact, not a board one. Whether a given board can be wired for all of them, whether a given image carries them, and whether the operator therefore gets a **Component Member** setting are three later questions (ADR 0042 as amended 2026-09-09).
_Avoid_: driver class, backend type, component category (unqualified), plugin

**Component Member**:
The runtime setting naming which member of a Component Family is fitted — **the product the builder actually bought**, which is what the picker shows and what the setting stores. It sits beside the Component Toggle and answers a different question: the toggle says the subsystem is fitted, the member says which product it is. Firmware reaches it through a **Component Protocol**, which is a separate question again. A member setting exists only where identity reports **more than one selectable member** — where one part is the only thing this image can drive there is nothing to choose and no setting. That is deliberately not the **Board Capability Gate**'s set: the Gate answers what the board can be wired for, and what the running image carries is a different question the identity manifest reports separately (ADR 0042 as amended 2026-09-09). Like a toggle, a change is staged at reboot.
_Avoid_: component variant, driver selector, board capability (a member is an operator choice, a capability is a board fact), model, a Gate set standing in for what the image carries

**Component Protocol**:
The wire contract firmware speaks to a **Component Member**, and the level at which drivers are actually written. One protocol commonly serves several products, and it is **not owned by a Component Family**: Dimension Engineering packet serial drives a Sabertooth under Foot Drive and a SyRen under Dome Rotation from one implementation, differing only by address. The test for whether something is a protocol or merely configuration is **whether it changes the driver**: a Sabertooth in R/C mode versus packet serial is a protocol choice, while one SBUS receiver versus two is configuration. This split is what makes a lineup cheap to extend — a product speaking a protocol we already have is a **Component Registry** entry, while one needing a new protocol is a driver's worth of work, and the registry is where that difference is visible before anyone commits.
_Avoid_: driver (that names the code, and implies one per family), backend, transport (that names the wire, not the contract spoken over it), sub-choice (informal for this, and it gets used for configuration too)

**Component Registry**:
The single declaration of every **Component Family** and its members: what the project intends to support, which of those are built today, which **Component Protocol** each member is reached through, what each can be asked, and how a board labels it. Firmware tables, the identity manifest and the operator lineup all derive from this one declaration, and a drift check reports where they have diverged rather than rewriting them — the convention the action registry set. **Every row reaches the image, including a part nothing drives**, carrying its own operator-visible name and its own capabilities; drivers are carried only for the parts built today, so a row present with no driver is the normal way an unbuilt part exists rather than a defect. The browser reads the lineup from the identity manifest and keeps the `data/` copy only as a fallback that says it is one, because firmware and web assets are uploaded separately and a controller can report a part its own web assets have never heard of (ADR 0042 as amended 2026-09-09). Declaring a part here is what makes adding one cheap; the deeper research and implementation for a given part live in that part's own ticket.
_Avoid_: action registry (that one declares Operations), parts catalog (that one declares Parts — what moves on the droid, not what drives it), codegen (the check reports mismatches, it never rewrites a file), a roadmap list the web owns on its own, capabilities declared per family or per protocol rather than per part

**Confirmed on a Droid**:
A **Component Registry** row's record that the product has **run on a real droid**, as opposed to being built and drivable but not yet run on one. It is evidence about a `supported` row, not a third status beside `supported` and `roadmap`: a `roadmap` row cannot carry it, because there is no driver to have run, and a drift check reports one that claims it. The **Component Picker** shows it as a second, quiet mark that composes with the card's own state and never ranks the lineup (#455). A bench over USB is not a droid: a board confirmed only on the bench is not **confirmed on a droid**. Operator, 2026-09-30: the ISDT ESC70, the DY-SV5W, the HOTRC radio, the CHIRP Audio Trigger, the Artoo PCB, the AstroPixels+ dome and servos on the artoo-esp32's ARM headers. Public docs (the README, `docs/goal.md`, `docs/topology.md`, the spec sheets) call it **Tested**, beside **Supported** and **Roadmap**, by operator decision 2026-10-06 (#475).
_Avoid_: tested, verified, certified, recommended (each on operator surfaces and in internal docs; public docs say Tested), a support tier, a confirmed product listed first or preselected

**Body Controller**:
The board that hosts protoR2 and coordinates every other part in the body — drive, servos, sound, and the link to the dome. Always qualified, because a droid carries several controllers and "controller" alone does not say which — **unconditionally, not only where a second kind is on screen**, so the word never depends on what else the page happens to show (#298). This is also the operator noun for the device itself, which is what "reboot", "busy" and "no response" copy is about. "Board" stays available and unqualified for the same hardware, since **Board Variant**, **Board Capability Gate** and **Board Lane** already tie it here; a *different* board on screen is the thing that must be qualified, as the hoverboard's is.
_Avoid_: controller (unqualified, anywhere in operator copy), main controller, brain, board for another controller's hardware

**Radio Controller**:
The RC gear a builder drives the droid with, and the lineup category naming which one reaches the **Body Controller**. "Radio" is the word a droid builder already brings — the same reason the Flagged Ambiguities entry below rejected "radio module" for the **WiFi Module**. It can be **not fitted**: a droid controlled from the web alone, with no radio chosen and no RC Receiver or channel enabled. That is one answer, not two - one Not fitted card clears the radio and turns off the receiver and every RC channel (operator, 2026-09-29 on #369).
_Avoid_: controller (unqualified), RC controller (says radio twice), radio module (that names the WiFi Module), RC transmitter

**RC Receiver**:
The box in the droid that protoR2 reads - PWM, SBUS or ELRS. A member of the **Radio Controller** lineup category rather than a rival to it. Always qualified, because "receiver" alone names any radio and a builder arriving from the hobby says "RC" before they say "receiver" (#330).
_Avoid_: RC transmitter, transmitter, receiver (unqualified), RX in operator copy

**RC Radio**:
The controlling end, with the sticks and switches - a HotRC DS-650, a RadioMaster TX16S. A member of the **Radio Controller** lineup category, alongside the **RC Receiver** it talks to. Always qualified, because "radio" alone names any radio and a builder arriving from the hobby says "RC" before they say "radio".
_Avoid_: RC transmitter, transmitter, radio (unqualified), handset, TX in operator copy

**RC Channel**:
One of the 18 numbers an SBUS frame carries, and what a builder assigns a switch to on their **RC Radio**. protoR2 never sees the switch - it sees a number and decides high, mid or low. The qualifier is mandatory: the Flagged Ambiguities entry settled on 2026-09-07 that "channel" names at least four unrelated things, and this is the RC one (#286, #330).
_Avoid_: channel (unqualified), button slot (ShadowMD's word, and both counts this project quoted for it - 83 and 40 - are ShadowMD's), button, slot

**RC Map**:
Which action each **RC Channel** fires, and therefore **what the droid will do tonight** - protoR2 has no separate running order and needs none, because this already is one and already persists. A builder authors a **Sequence**, maps it to an RC Channel, and it appears among the droid's big targets on **Dashboard**: the same list read from two ends, so the **RC Radio** and the browser can never offer different shows. There are **11** trigger bindings against 18 RC Channels, 2 bound by default and 9 free (operator, 2026-09-09). The ceiling is shown up front as how many are used, and the droid refuses a twelfth, because 11 is what it stores (operator, 2026-10-09 on #389, replacing "never used to refuse"). Always qualified, because **Parts** owns the other mapping - which **Output** moves which **Part** (#330).
_Avoid_: map (unqualified), playlist, loadout, running order as a second object, show (that is what an operator does, not a thing we store)

**RC Map Store**:
The one module that owns where the **RC Map** is kept: its stored places, each place's change stamp, where a save puts a binding, and which axis group a receiver type reads. Every reader of a stored RC Map takes it from here, and the RC Map's rules sit below it (ADR 0070, amended 2026-10-10).
_Avoid_: slot table, a reader keeping its own idea of which binding sits where, a stored place read by its name outside storage

**Dome Controller**:
The separate controller fitted in the dome, which owns the dome's panels and lighting and is reached over **protoR2link**. It is the role: the board is AstroPixels, and the firmware on it is AstroPixelsPlus today or **protoR2astropixels** (ADR 0072). Not the product that turns the dome, which the body commands directly, and not **Dome Rotation**, which is the lineup category for that product.
_Avoid_: dome lighting (that board does panels too), dome (unqualified), controller (unqualified)

**protoR2astropixels**:
The Dome Controller firmware in this repository, for the AstroPixels ESP32 and PCB in the dome. It replaces AstroPixelsPlus and ReelTwo. It speaks protoR2link to the body and MarcDuino commands to other controllers, and the body's web is its main web. In development: until a release carries it, the dome runs AstroPixelsPlus (ADR 0072).
_Avoid_: AstroPixels (the hardware), AstroPixelsPlus (the old firmware), dome firmware (unqualified), protoR2 dome

**Dome Report**:
What protoR2astropixels says it is playing and doing: effects, looks, sequences, and the width each servo was last sent. The body shows it labelled as the dome's report; a dome that does not report is shown as commanded intent. A servo is "sent to" a width, never "at" one (ADR 0072).
_Avoid_: dome state (unqualified), device truth, servo position

**Dome Rotation**:
The lineup category for what turns the dome, and already the operator-facing label for it (`data/dome.html`, `data/setup.html`). Deliberately not "dome drive": #288 adopted **Foot Drive** because bare "drive" was becoming overloaded, and a second "drive" category would put it back. The category has no noun of its own for its products: a product filling it is named by the category and its own name ("Dome Rotation: SyRen 10"), because it is a **Component Member** of Dome Rotation and that term already exists (operator, 2026-11-09, #504). Everything that turns the dome - its settings, its controls, its part of the firmware - is named Dome Rotation, never bare "dome", since the dome's panels, lights and **Dome Controller** are a different thing.
_Avoid_: dome drive, dome motor controller (one word from Dome Controller, a different thing), dome motor, Dome ESC as the name for every product in the category

**Dome ESC**:
One kind of product in **Dome Rotation**: an electronic speed controller commanded by a standard RC pulse, as an RC car ESC is. The ISDT ESC70 is one, and so is a SyRen 10 set to R/C mode. A SyRen 10 on packet serial fills the same category but is not a Dome ESC (operator, 2026-11-09, #504). The SyRen 10 is picked as itself either way, and the builder says how it is wired: "On the dome pin", a Dome ESC that runs the ESC70's R/C pulse and calibration under its own name, with any Foot Drive; or "Shares the Sabertooth's wire", packet serial, offered only with a Sabertooth as the Foot Drive. A Foot Drive moved off the Sabertooth moves a sharing SyRen to the dome pin (operator, 2026-12-09, #607). A stored sharing pair the droid cannot run, beside a Foot Drive that is not the Sabertooth or above 38400 baud, starts the SyRen on the dome pin, and Configuration says why (operator, 2026-12-10, #614).
_Avoid_: Dome ESC for any product that turns the dome, ESC for a packet-serial motor driver

**Dome Bearing**:
Where the dome **believes** it is pointing, as an angle from the droid's own front - never a heading in the room, which protoR2 has no sensor for. It is integrated from commanded turns against a calibrated full-turn time, so it is presented as believed and never as measured: every turn the firmware commands - stick, web, sequence, dome link or idle - is integrated with the coast after it, and only an **Estop**, **Sleep Mode**, a boot, a cleared turn calibration or, on FireBeetle 2 with a SyRen on the Sabertooth's wire, lost radio contact leaves it **unknown** until the builder turns the dome to front and says so. A turn by hand is invisible to the firmware, so it is what **believed** admits, as small coast drift is (ADR 0051 as amended 2026-09-30 and 2026-12-08). Home is front, the orientation `docs/droid-parts.yaml` already anchors (`bearing_deg`, 0 = dead astern, 180 = dead ahead). A sequence may address it, beside the timed speed-and-duration turn that already exists, because the two are different contracts: a duration always completes and a bearing may not. A turn authored while the bearing is unknown is a **Rehearsal Warning** and a run-time report, never a refused save. An index sensor would **correct** this model rather than replace it, so it stays a roadmap item and not a fork (#322). The dome drawing may be **turned by the builder** to match how they are standing, and that angle is **view-only**: it describes the viewer, never the droid, so it never sets or reads the bearing and is held per browser rather than on the controller. One angle serves every dome drawing, so two surfaces can never disagree about which way the dome faces (ADR 0051 as amended 2026-09-09).
_Avoid_: dome position as a measured fact, a heading in the room, a bearing that survives an estop, dome angle, bare "bearing", the drawing's rotation as a claim about where the dome points, a rotation held per surface

**Feature Availability**:
The compile-time answer to whether a feature exists in the running image, derived from the Board Capability Gate and the Build Feature Flag the feature requires: not on this board, not in this build, or present. A present feature that has a Component Toggle is then off or on; a present feature without one is simply included — it has no on or off, and not every feature visibly inhabits all four states. Operators see "not in this build" as *Not included*, because a builder reads "build" as the droid. Availability is declared by the image and reported to the browser once; it is never discovered by probing endpoints, and it says nothing about whether fitted hardware is reachable at runtime.
A settled negative - not on this board, not in this build - and an unresolved one - still checking, identity unavailable - are different claims and must not be presented alike: the first is a fact about this controller, the second an admission that we cannot say yet (#298).
_Avoid_: endpoint probing, feature detection, available (unqualified — that word names runtime reachability), hidden feature, on/off for a feature without a Component Toggle, "build" in operator-facing copy, one visual treatment shared by a settled negative and a transient unknown

**Framework Envelope**:
The set of framework (ESP-IDF / Arduino core) facilities a build environment compiles out at the `platformio.ini` boundary — declared per environment, every switch revert-ready in place. It is invisible to Feature Availability and reported nowhere: not a Board Capability Gate (the silicon may well have the facility), not a Build Feature Flag (no `PA_*` flag, nothing the project built in or out), and not a Component Toggle (the operator cannot change it). What an operator can notice from it belongs in the operator docs in plain language.
_Avoid_: capability envelope, pruning, stripped features, capability (unqualified), feature flag (unqualified)

**Hosted WiFi**:
A network backend in which a separate wireless co-processor serves WiFi through ESP-Hosted. On firebeetle2 it uses the board's fitted ESP32-C6 over SDIO; it is not intrinsic to ESP32-P4, and its capability gate does not prove runtime readiness.
_Avoid_: ESP32-P4's native WiFi, universal P4 C6/SDIO topology, runtime-ready capability

**WiFi Module**:
The operator-facing name for a wireless co-processor fitted to a Board Variant - on firebeetle2, the ESP32-C6 that serves Hosted WiFi over SDIO. "Co-processor" stays the internal term; operators see **WiFi module**, the same translation Feature Availability makes when it renders "not in this build" as *Not included*. Boards without one report it as not on this board, so artoo-esp32 owners meet the name too.
_Avoid_: co-processor (in operator copy), C6, slave, radio module (see Flagged Ambiguities), network module

**WiFi Module Update**:
Replacing the firmware running on the **WiFi Module**, host-to-module over the existing SDIO link. A third update object beside Firmware Update and Filesystem Update, and never a second kind of firmware update: it is a different chip, a different transport, and it cannot be performed by the same flow.
_Avoid_: C6 slave OTA, slave-image update, firmware update (for this object), FireBeetle OTA

**WiFi Module Update Support**:
Whether the firmware currently on a **WiFi Module** answers the update RPCs, in three states: **unknown** (the module is not on the bus, so it was never asked), **not supported** (it answered the link but refused the RPCs - permanent for that image, and the wired path is the only route), and **supported**. Unlike **Feature Availability** it is a fact about an image protoR2 does not build and cannot declare, so it is discovered by attempt rather than declared - the one sanctioned exception to the no-probing rule, which exists to stop us probing our own features. Unknown is never rendered as not supported: one is a module to go and check, the other is a trip to the wires.
_Avoid_: WiFi module capability (the glossary already carries two meanings for "capability"), slave OTA support, feature detection, treating an unreadable version as version 0.0.0

**Network-Optional Operation**:
The droid's defined functions — RC drive, dome, sound, servos, and every safety path — never depend on a network backend being fitted, configured, or reachable. A Board Variant may declare no network backend at all. A network that is absent or down removes only the web UI and web-only operations; it never restarts the controller and never degrades a droid function. Persistent network failure is announced by the droid itself (sound, dome text, serial log), not only through the web UI (ADR 0032).
_Avoid_: network as a safety dependency, automatic controller restart on network failure, counting the web UI as a droid function, mandatory network backend per board

**Bench-Mode**:
The development posture where a controller board is powered by the computer's USB cable with **nothing else connected to it** — no droid hardware and no test gear. It exercises what the board can show over that cable: boot, task startup, the serial log, HTTP, SSE, OTA, configuration persistence, and whatever the firmware can report about itself.

Attaching anything — a jumper, a probe, a meter — is a **special case, not standard practice**: an exceptional measure the operator calls in a dire situation. It is never a routine capability, never something a ticket may plan around, and **never a route an agent proposes to unblock work**. If a ticket cannot proceed without a measurement, the answer is that the work belongs to the droid gate — not that someone should attach a jumper. So a check that needs a signal on a pin (SBUS input, a UART lane, I2C, WS2812B output, PWM levels or edge quality) **is not scoped as Bench-Mode work**: it belongs to the droid gate, and a criterion that assumes gear on the bench is mis-written. A posture, not a verification status: evidence gathered in Bench-Mode is at most Controller Upload Verified.
**"Seated" and "unseated" are not part of this posture and are not used to describe it** (operator, 2026-09-17). They are an **artoo-esp32** fact about where its ESP32 module sits: in the Artoo PCB's header, USB flash and USB read fail because GPIO15 is shared with SBUS strapping (`AGENTS.md` "Seated controller: OTA + HTTP only"). That constraint is real and stays written where it belongs - the artoo-esp32 board notes, `docs/console.md` and `docs/troubleshooting.md`. It says **nothing** about a **firebeetle2**, which is an ESP32-P4 development board that is not seated into anything, and applying the word there implies a limitation that board does not have. **Bench-Mode already carries the whole meaning** - nothing connected - and it carries it on every Board Variant.
_Avoid_: bench verified, bench tested, bench-attachable peripherals, scoping pin-level electrical checks as bench work, treating an exceptional measurement as a routine one, using bench work as integrated-hardware evidence, **seated** or **unseated** as a testing or board-readiness posture, "unseated bench"

**Bench Runbook**:
The replayable sheet for one Board Variant, `tools/bench_rows/<board>.txt`: named `@row` blocks of Console Client directives, `pause` lines where a human must act, commands only. It is a file, not a ticket. The epic's Closing Ticket points at the sheet, states what each row must show, and receives the dated evidence comment a replay leaves. (Redefined 2026-09-04, operator; until then a Bench Runbook was one ticket per board, which is how epic #206 grew two runbook tickets beside its audit ticket.)
_Avoid_: a runbook ticket per board, copying rows from the sheet into a ticket, runbook as the acceptance record, per-ticket bench sessions

**Closing Ticket**:
The one sub-issue that carries an epic's whole verification tail: the bench rows to replay, the handful of measurements not on a sheet, the audit lines that decide closure, and the closure PR. Sized by AGENTS.md "Verification Scale": rows that earn their place, no criterion the bench cannot measure today, no bookkeeping checkboxes, a visible "Cut on purpose" table. Every box ticked closes it.
_Avoid_: runbook ticket, audit ticket, integration-readiness ticket, gathering ticket, a verification tail spread across several sub-issues

**Pin**:
The one comment on a slice's issue that the coordinator writes and the slice's tools read. It starts with the slice's pin marker and carries the `--fenced` line that the slice gate enforces, plus the slice's **Attempt Log**. A slice has exactly one Pin: a second one is refused, never chosen between. The worker reads it after the issue body, because ticket knowledge lives there and not in the brief (#612).
_Avoid_: coordinator note, slice comment (unqualified), fences or attempt history kept in the brief

**Status Comment**:
The one comment on a slice's issue that the worker writes and keeps editing. It starts with the slice's status marker and ends in `WORKER_DONE: ok` or `WORKER_DONE: blocked`, the line the waiter reads as done. A trailing signature is not that line. Exactly one per slice, like the Pin: a second one is refused rather than read. Not the epic's own evolving status comment, which carries the frontier state and is not a slice's (#612).
_Avoid_: a new comment per worker update, the epic's frontier comment called a Status Comment, done signal read from any line but the last

**Attempt Log**:
The `### Attempt log` section of a slice's **Pin**: one line per attempt, review verdict and merge (date, agent, commit, verdict), each written and then read back before the write is reported. A line for an entry that is already there replaces that line in place, so a re-run never stacks a duplicate (#612).
_Avoid_: attempt history in the worker's report only, an unverified write, a second attempt log in another comment

**Soak Driver**:
One named scenario the soak harness runs against a controller — SSE soak, reconnect storm, C6-reset recovery. Each yields its own verdict, and each may be **Unavailable** on a given Image Mode.
_Avoid_: test, scenario, mode, check

**Image Mode**:
Which firmware image's `/api/status` schema the soak harness reads, **declared** on the command line and then checked against the payload — never sniffed from it, because sniffing turns a truncated or half-built response into a confident misreading.
_Avoid_: auto-detect, schema sniffing, board type

**Run Verdict**:
The single verdict for a whole soak run, composed from its Soak Driver verdicts and spoken in the same words they use — `PASS`, `FAIL`, `INVALID`. A driver that could not run collapses to `INVALID`: a coverage gap is never a pass.
_Avoid_: NO IMMEDIATE BLOCKER, NO-GO, INVALID / UNKNOWN, overall result, go/no-go verdict

**Not Assessed**:
The recorded result for something a run could not measure — a driver that could not run on this Image Mode, or a window too short to judge liveness. Distinct from a pass in both the report and the verdict: what was not observed reads as not measured, never as healthy.
_Avoid_: skipped, n/a, passing by default, no news is good news

**Estop**:
The latched safe state in which the droid refuses to drive until an operator explicitly clears it. Set by an operator request or by a failsafe layer; never cleared automatically, and never cleared by the condition that set it going away.
_Avoid_: emergency stop mode, safety pause, drive disable

**Latching Estop**:
The property that estop, once set, stays set across the condition ending and across a reboot until an operator clears it via `POST /api/estop/clear`. The latch is the point: a droid that recovers on its own hides the fault that caused it.
_Avoid_: auto-clearing estop, momentary estop, transient stop

**Failsafe Layer**:
One named cause that can independently hold the droid out of drive. Layers are tracked as a bitmask, not a single state, so several may be active at once and the droid stays out of drive until every one has cleared. Today: receiver hardware failsafe, SBUS timeout, stale web drive command, watchdog-reset boot recovery, and operator estop. The two radio layers - receiver hardware failsafe and SBUS timeout - apply only while a **Radio Controller** is fitted. With none fitted they stand down, and the feet are held by the stale web drive command and the estop, so a web-only droid can drive (operator, 2026-09-29 on #369).
_Avoid_: failsafe mode, failsafe state, safety flag

**Watchdog Reset**:
Any reboot caused by a watchdog expiring - task watchdog, interrupt watchdog, or the RTC and super watchdogs that act as backstops. Treated as one class deliberately: the distinctions are a property of the chip rather than of how dangerous the crash was, and one chip protoR2 targets cannot report them apart at all (ADR 0031).
_Avoid_: TWDT reset, task watchdog reset (when the broader class is meant)

**Controller Console**:
The one command language, Operation Catalog, validation, availability and safety rules, result meanings and help shared by the browser Live Logs console and a physical serial terminal; both are Console Adapters over it and neither owns behaviour of its own (ADR 0036).
_Avoid_: serial console (when the shared thing is meant), CLI, debug shell, recovery console, command subset

**Console Adapter**:
A transport binding of the Controller Console - the browser Live Logs console over one endpoint, or a serial terminal over the embedded line editor - that only translates operator input into an Operation and renders Console Records, never carrying command rules of its own. The serial adapter is also the sole writer of the serial wire once it has bound: every other task's log line reaches serial through the Log Ring, never directly (ADR 0039).
_Avoid_: frontend, shell, REPL, second backend, shared serial writer, log mutex

**Log Ring**:
The in-memory, size-bounded record of every log line the firmware emits, read by the log endpoint and by the serial adapter's drain. It is the authoritative copy of a log line; a line is lost only when newer lines evict it before a reader reaches it, and the serial drain marks such a gap on the wire. A transport never drops a log line on its own.
_Avoid_: serial log, log buffer (when the ring is meant), best-effort serial copy

**Serial Backpressure**:
The state in which a host is present on the serial adapter but its transmit path is not draining, so Console Records and drained log lines are dropped whole after their room-wait; sustained backpressure is reported in the Log Ring, a single drop is not, and it is distinct from a detached host (nothing is written) and from an endpoint wedge (permanent, endpoint-level, fixed in #275).
_Avoid_: blind link (the operator's view, not a firmware state), wedge, slow host, not connected

**Measured Chain**:
A task's worst-case static call depth from its entry function, as obtained by walking the linked image with the recipe that names its roots and stitches its indirect calls. It is a value you measure, always of one image at one commit, and on Xtensa it is a lower bound rather than an exact figure. A high-water mark is not a substitute, because it reports only the paths that happened to run (ADR 0040).
_Avoid_: high-water mark (for sizing), stack usage, "sized with margin" without the chain

**Recorded Chain**:
A task's **Measured Chain** on one chip as last written down, in `tools/task_stack_recipes.json` - the one home, written by the rewrite mode of `tools/check_task_stack_chains.py` and carried into the `*_MEASURED_CHAIN_BYTES` constants by a generated header `include/config.h` includes. A task stack is sized and floored against this number, not against a fresh walk, so the two drift apart whenever nobody re-walks - which is what the gate row and the bench walk exist to catch (ADR 0040, amended 2026-09-27).
_Avoid_: recorded constant, "the constant" unqualified, using **Measured Chain** for the written-down number, editing a chain figure by hand

**Internal Data Heap**:
The heap a byte-addressable allocation can come from on the chip's own RAM: `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`, which leaves out artoo's IRAM-only heap and the ESP32-P4's PSRAM. It is what "is the droid's RAM healthy" is read from - the low-heap warning, fragmentation, and the `heapFree`, `heapMin` and `heapLargestBlock` it publishes on every door.
_Avoid_: free heap unqualified, `ESP.getFreeHeap()` (it counts IRAM on artoo), a capability mask chosen at the call site

**Buffer Reading**:
The largest single buffer a request handler could be given right now: the largest free `MALLOC_CAP_8BIT` block, which on the ESP32-P4 includes PSRAM because `malloc` hands out a buffer over 4,096 B from there. Admission is judged by it, and it is published as `heapLargest8bit`. Distinct from the **Internal Data Heap**: on the P4 the two can differ by megabytes.
_Avoid_: using it for heap health, largest block unqualified

**Console Client**:
A host program that carries an operator's or an agent's lines to one Console Adapter and renders the Console Records it answers - the Live Logs page for the browser adapter, the first-party serial terminal for the serial adapter - owning no command rules, completion or readiness claims of its own; listening to the serial line without sending is the same program with nothing to say.
_Avoid_: serial monitor (for the program), bench driver, test harness, the console (for the host side), terminal (when the program rather than the operator's shell is meant)

**Operation**:
A canonical registry entry of type action, status or config that the Controller Console can execute or query, resolved from its name or an accepted alias to exactly one transport-free callable; events are output, not Operations, and meta-commands such as `help` are Console vocabulary, not entries.
_Avoid_: command (for the catalog entry), token, route

**Operation Catalog**:
The flash-resident runtime table of every Operation - name, type, aliases, help, argument schema, availability metadata, executor reference - generated from the action registry and drift-checked against it, from which help and completion derive identically on every board.
_Avoid_: command table, `ACTION_REGISTRY` (the RC-bindable subset), a second copy of the registry, curated per-board list

**Console Record**:
One line of a Console result - a single `result`, or a `begin` / `field` / `item` / `end` group - carrying a Request ID, kebab-case outcome and Availability Reason tokens, and field names that are the API's JSON keys verbatim; rendered as key=value text on serial and parsed as the same model in the browser, never JSON.
_Avoid_: response body, console message, JSON result, log line (for a result)

**Request ID**:
The firmware-assigned monotonic number, shared across both Console Adapters, that ties every Console Record of one request together so results stay attributable when logs and events interleave; operators never type it.
_Avoid_: operator-supplied correlation id, per-adapter sequence number

**Console Source**:
The provenance of a command that entered through a Console Adapter - serial console or web console - carried as a Command Source so logs and state can distinguish it from RC, REST forms, sequences and internal writes.
_Avoid_: session, user, client

**Availability Reason**:
The stable token a Known-but-unavailable Operation - or a **Part** a sequence step names - reports: `not-in-this-build` and `not-on-this-board` (the Feature Availability states), `component-disabled`, `blocked-by-state`, `temporarily-unavailable`, and `part-not-assigned` (a known Part that no **Servo Output** records on this droid). On the Console only, `not-on-console` says an Operation that is never on the Console - a file transfer, an editor step, a browser-only act - and names the page where the builder does it instead; it is declared on the registry row, so unlike the others it is known at discovery (ADR 0037). Always re-evaluated at execution, never only at discovery - which is what lets a step authored before its arm was wired start working once an output claims that Part, with no re-authoring (#301). Each reason belongs to an **Availability Family**, which is what the operator surface actually renders (#327).
_Avoid_: error code, `not_included`, hidden operation, reporting an unwired Part as `component-disabled` (that names a deliberate choice, not missing wiring)

**Availability Family**:
The four groups every way protoR2 says no falls into, named by **what the builder does next** rather than by what is true inside the controller: **change it here** (`off`, a **Part** not among the **Fitted Parts**, a Part no **Output** claims), **change it elsewhere** (`not-in-this-build`, so reflash; `not-on-this-board`, so different hardware; `not-on-console`, so the page that does it), **waiting** (`checking`, and the retryable half of `identity-unavailable`), and **settled no** (a roadmap card, and the terminal half of `identity-unavailable`). Eight distinct ways of being unusable had accumulated across #286, #298, #301 and #333 and were competing for one grey; four families is what a builder can learn, and each one answers *so what do I do*. The last two stay apart deliberately — collapsing a settled negative into a transient unknown is the defect #298 had to undo. A family is told apart by treatment, never by hue (#327).

**Every no names the builder's next move, and takes them there.** A "no" that says only what is true has not earned its place: it costs a builder the evening they spend finding out what to do about it. So the three actionable families name the move *and* route to it - the same contract a **Status Plate** chip carries, *a route, not a control* (#324) - while **settled no** says plainly that there is nothing to do and stops, which is why it is the one family with no destination and therefore no link. A settled no never offers a date, a version or another product: pointing a builder at hardware to buy is a **Builder Recommendation** and is kept apart from every surface that merely reports what this droid can do. Naming a move is not enough on its own - measured 2026-09-09, the strings that named one were the ones that stranded a builder: 16 sent them to **Setup**, which is one-shot and leaves the nav, and 15 more named an `S1`/`S2` header that does not exist on firebeetle2 - so a move must resolve to a destination that is actually there (#298).
_Avoid_: one look for everything unavailable, a treatment per state, grouping by what is true in the firmware rather than by what the operator does next, a no that states only what is true, naming a destination the builder cannot reach, a date or a version on a settled no

**Health Signal**:
A reading of how one thing on the droid is doing right now, shown as a lit indicator beside its name - the estop, drive, the RC link, **protoR2link** and the sound link, the file system, memory, a fitted module answering or not. It answers *how is this doing*, which is a different question from *why can you not do this* (an **Availability Family**, told apart by treatment and never by hue) and from *what did the builder set* (a chosen posture, which takes no color at all). It is read as a droid LED - the color **is** the reading - and **Status Color** fixes which four. A health signal reports what the controller last heard, so a thing never asked reads **grey rather than good**: a green meaning *we did not check* is the one failure this term exists to prevent (operator, 2026-09-16). A signal has **one word per state**, and every surface that shows it uses that word, the **Status Plate** setting it in capitals and taking the word's short form where it has one. The droid, not the page, says which state a signal is in: sound, when **protoR2link** holds their shared serial line, is *held* rather than failed and reads grey. protoR2link is never held by sound: it gives the line up only while it runs on WiFi and takes it back at will, so a protoR2link *lost* is always a real loss (#422).
_Avoid_: telemetry (a number on **Dashboard**, not a lit state), a health signal for a setting, green before anything has answered, a per-signal freshness marker where the **Status Plate** already carries one, a page working out a link's state from raw fields, a per-surface phrasing for the same state

**Status Color**:
A **health signal** reads as a droid LED and takes a real LED color; nothing else in the surface colors for state. Four colors, each answering *how is this doing right now*: **green** - nominal: clear, armed, linked, reporting; **amber** - degraded, and you can do something about it, which also covers an uncalibrated **Servo Output** before its first move, a **Rehearsal Warning**, and a Part in a sequence that no **Output** claims; **red** - stopped or refused: a latched estop, a save **Protocol Check** would not take; **grey** - not reporting, never asked, not fitted. A **chosen posture is not a health signal** and takes no color at all - a speed preset, a **Sleep Mode** state, a control mode is a value the builder set, and coloring it would make a setting read as a symptom (**Status Plate**, *values, not exceptions*). **Blue carries no state**: it is the interaction accent alone - selection, the row shown, the primary act, the focus ring - because one hue meaning both *you picked this* and *this is alive* is exactly the overload #327 existed to prevent. One exception, the operator's (2026-09-19, #408): on a droid picture an **open** Part fills with the accent, as the interactive dome always has - it is commanded position, not health. A second, also the operator's (2026-09-19, the Wiring design review): on the **Wiring** diagram **each wire takes its own color and line type**, to tell wires apart the way a real loom does - it names a wire, never a state, and its colors are `:root` tokens like every other. The palette is **dark only** and declared once in `data/style.css`, so there is no second palette to drift against; a color literal outside `:root` is a defect, which is what makes the rule true rather than aspirational (#327, amended by the operator 2026-09-16: *"for the health signals overall we should not limit to only the blue theme colors, instead use the typical red, green, grey, orange colors ... having it be like droid leds with actual colors actually make sense and is star wars theme correct"*).
_Avoid_: blue for a live or healthy state, color on a chosen posture, a second orange beside amber, amber on a state the builder cannot change, amber on a roadmap card, amber on `checking`, coloring an **Availability Family** (those are told apart by treatment, never by hue), a light theme, a color literal in a component

**Receipt**:
The short line a surface shows **after an act whose own question has closed, or after a download**, saying what was done and what was not touched: *`<verb-ed> <object> - <consequence, or what was not touched>`* (*"Import cancelled - your servo config is untouched"*). It exists only where no **feedback** line can sit beside the act; every surface that already writes a feedback line keeps it. At most three at once, each gone on its own after a few seconds or on a click; one host owned by the **Operator Shell**, inside the work area, so a receipt never covers the chrome, the estop or an open question. Its kind is shown only on its edge and follows **Status Color**: an act that went through takes no color, a refused or failed one red (#456, the operator's research pick 6).
_Avoid_: toast (the reference project's word), alert, notification, popup, a green receipt, a receipt for anything the droid streams, a receipt in place of a feedback line

**Known-but-unavailable**:
An Operation that stays listed, completable and describable while its Availability Reason says it cannot run now, so operators discover what exists instead of guessing what is missing.
_Avoid_: unknown command, hidden feature, silently dropped

**Non-RC Control**:
The Commanded Mode by which an operator consents to a non-RC source - browser, Controller Console, sequence - commanding the droid. It is **not** a failsafe override: a latched failsafe layer holds the droid whatever consent says, and consent neither clears nor suppresses one. The clause that used to say otherwise was removed on 2026-09-08 (#292) - it described a mechanism the project has decided against, not merely one it had not built, and a decision ticket must not leave an unwanted behaviour standing as a target. It is not persisted: it boots off, so a controller that has just restarted has consented to nothing.
_Avoid_: web control, network authentication, console unlock, blanket gate, a failsafe override, a mode that survives a reboot

## Relationships

- **Phase 5** can include work that is not yet covered by **Full Hardware Validation**.
- **Full Hardware Validation** is required before claiming complete integrated droid readiness for the covered subsystem.
- **Software Verified** does not imply **Controller Upload Verified**.
- **Controller Upload Verified** does not imply **Full Hardware Verified**.
- **Public Verification Wording** maps to internal verification labels without showing those labels in public docs.
- The **v1.0.0 Release Boundary** allows deferred drive hardware validation only when the gap is clearly documented and not presented as complete integrated validation.
- **Phase 5** closes immediately when `v1.0.0` is tagged; subsequent work moves to the normal branch/PR workflow.
- After release, docs/chore/agent maintenance commits may land directly on `main`; firmware changes should still prefer PRs.
- The **protoR2link Arbiter** decides when the **protoR2link Primary Transport** is promoted and when the **protoR2link Fallback Transport** carries traffic; the transports execute its actions but make no selection decisions of their own.
- The **Release Validation Matrix** is the public form of deferred validation tracking for a tagged release.
- A **Public Release Operator** reaches a newly flashed controller through **WiFi Provisioning** before choosing **WiFi Client Mode** or **Standalone AP Mode** as the ongoing network posture.
- **WiFi Client Mode** is the recommended ongoing mode, but **Standalone AP Mode** remains a valid operator-selected mode beyond onboarding.
- **Device WiFi Settings** are created or changed through **WiFi Provisioning**, not baked into public release artifacts.
- An **Unprovisioned Controller** enters **WiFi Provisioning**; a firmware upgrade with valid **Device WiFi Settings** preserves the existing WiFi posture.
- Operators may switch between **WiFi Client Mode** and **Standalone AP Mode** for different operating contexts, such as home network use versus field use.
- A **Staged Network Switch** is a normal operator workflow for moving between **WiFi Client Mode** and **Standalone AP Mode**.
- A **Default AP Credential** bootstraps access for public releases and should be replaceable through **Device WiFi Settings**.
- A **Developer WiFi Shortcut** may prefill local source builds, but public releases rely on **Device WiFi Settings**.
- **Network Recovery Mode** is entered by explicit local action, not by interpreting ordinary **WiFi Client Mode** connection trouble.
- **Page Load Recovery** covers ordinary page opens and refreshes; heap protection may delay or reject work, but the UI must visibly remain active, show automatic retry attempts, and not require a controller power cycle.
- The **Page Recovery View** provides the operator-visible part of **Page Load Recovery** as soon as the first page response arrives, before the rest of the page is available.
- A **Page Recovery View** runs one **Bounded Page Attempt** at a time; it releases failed work before waiting or retrying so recovery does not create the pressure it is responding to.
- **Immediate Request Refusal** keeps rejected work off the controller while the **Page Recovery View** explains the outcome and controls later retries.
- **Page Recovery Status** distinguishes a confirmed **Immediate Request Refusal** from a request that received no response.
- A **Busy Recovery Page** carries the **Page Recovery View** when a full page is refused; no custom recovery page is possible when the browser receives no first response.
- **Recovery Capacity** keeps one **Busy Recovery Page** available without allowing failure handling to create unbounded memory pressure.
- **Resource Step Recovery** lets a **Bounded Page Attempt** retry one failed requirement without repeating completed work or exposing an incomplete page.
- **Section Recovery** contains API failures within the affected page section after required resources are ready.
- **Page Startup Order** delays **Live Page Updates** until required resources and first section attempts have reached a stable visible state.
- **Browser Request Priority** prevents background page work from delaying operator commands and lets latching Estop bypass queued requests.
- **Hidden Tab Pause** stops new controller work without abandoning the one bounded request or user command already in progress.
- Every request in a **Bounded Page Attempt** has an **Operation Deadline** suited to its work and visible progress.
- A **Background Poll** starts only after **Page Startup Order** allows background work and obeys **Hidden Tab Pause**.
- A **Section Request Handle** carries a section's cancellation and **Operation Deadline** into every request its loader makes during a **Bounded Page Attempt**.
- **Page Load Recovery** includes **Page Load Memory Recovery** after repeated page and retry activity on the **Supported ESP32 Board**.
- **Refresh Resilience** may shed excess rapid attempts, but the final page must regain **Page Load Recovery** and the controller must regain **Page Load Memory Recovery**.
- The **Common Page Bootstrap** applies the agreed loading and recovery behavior consistently to every controller page.
- The **Browser Load Profile** defines the normal and development concurrency used to verify **Page Load Recovery**; Mobile Safari checks the AP-only WiFi recovery path.
- The **Web Server Library** may change to meet **Page Load Recovery** within the limits of the **Supported ESP32 Board**; future controller plans do not defer that requirement.
- **Live Page Updates** keep their current `/api/events` contract while alternatives are measured; changing it requires controller evidence of better memory behavior and recovery with equivalent operator behavior.
- The release matrix should split **Drive command and safety logic** from **Hoverboard motor integration**.
- The release matrix should split **RC decoding and diagnostics** from **RC-to-action dispatch and live controls**.
- The release matrix should split **Audio backend and control logic** from **audible playback on real sound modules**, and sound-module families may have different support levels.
- The release matrix should split **Dome serial/control logic**, **Dome motion/ESC**, and **protoR2link integration**.
- The release matrix should split **Servo command logic**, **Servo setup/persistence**, and **physical servo actuation**; an Output carrying a light rather than a servo is secondary capability, not the primary servo surface.
- The release matrix should split **Network connectivity**, **Web API/UI**, and **Firmware/filesystem update flow**.
- The release matrix should split **Drive failsafe**, **Estop**, **Watchdog recovery**, and **Boot safety defaults**.
- The release matrix should split **Configuration read/write persistence**, **Runtime application**, and **Reboot survival**.
- The release matrix should split **Automated software checks**, **Controller upload smoke checks**, and **Integrated hardware checks**.
- The release matrix should split **Page load**, **Live updates**, and **User action save/apply** for UI surfaces.
- Public release notes should describe missing validation in plain language, for example "drive hardware checks are still to be completed".
- Issue labels should distinguish domain from work type, and `feature request` can cover both user-requested and team-identified improvements.
- Issue triage should stay lightweight and honest rather than process-heavy or gate-driven.
- If an issue is rejected, the reason should be written out honestly instead of relying on a tag-only close.
- Issue submission should stay lightweight rather than forcing rigid forms or templates.
- Issue templates should be minimal Markdown with a friendly tone and light emoji.
- An **Apply Core** carries the write path the way the pure JSON builders carry the read path; both exist so the web API surface is natively testable (ADR 0011).
- A **Commanded Mode** is written through its setter; a **State Zone** is written by its owner; every multi-field read uses a **Zone Snapshot** (ADR 0012).
- The **Audio Config Map** is the single schema home consumed by both the audio task and the api_audio **Apply Core** (ADR 0013); the playback policy stays config-free behind it.
- A **Step Core** decides, its task-loop adapter executes; the **Audio Step Core** calls the playback policy internally, so the policy stays its own tested module behind the step seam.
- A **Component Toggle** and the safety machinery are independent in both directions: a toggle never gates estop latching or the failsafe gate, and estop/safety handling never overrides a toggle or the settings functions — a disabled subsystem stays inert even during estop, since an inert component has no output to stop.
- A **Component Toggle** is runtime by requirement: a **Public Release Operator** must be able to declare fitted hardware from the browser, so component toggles are never compile-time build flags; a **Build Feature Flag** is a separate tier, not a mirror of the toggles.
- A **Board Capability Gate** answers what the board's silicon can do; a **Build Feature Flag** answers what this image was built with; a **Component Toggle** answers what fitted hardware the operator uses. Where a required gate or flag is absent the toggle question never arises — the feature's **Feature Availability** is not-on-this-board or not-in-this-build; where both are present, ADR 0027 toggle semantics apply unchanged.
- A **Component Member** answers which product it is, independently of the three tiers above: the Gate says the board can be wired for a part, the flag what this image was built with, the toggle whether the subsystem is fitted, and the member which product fills it. A member setting exists only where the image offers more than one to choose between — never derived from the Gate's set, which answers wiring rather than what the image carries (ADR 0042, amended 2026-09-09).
- A **Component Registry** row exists for every part the project intends to support and reaches the image whether or not anything drives it, so a row present with no driver is the normal state of an unbuilt part; only the drivers are conditional. Which tier reports a supported part missing from a given image is decided per case, never fixed in advance (ADR 0042, amended 2026-09-09).
- **Feature Availability** is declared once per image and read by every page: each registered action, status, event, or config entry names at most one **Board Capability Gate** and one **Build Feature Flag** it requires, and an entry naming neither is universal (ADR 0029).
- A **Framework Envelope** is a fourth tier below the three above and outside Feature Availability: a **Board Capability Gate** says what the silicon can do, a **Build Feature Flag** what the project built in, a **Component Toggle** what the operator uses, and the Framework Envelope what the framework was allowed to bring along. Nothing in the image, the registry, or the browser reads it; the build budget and the operator docs are its only surfaces.
- **firebeetle2** and **artoo_esp32** are **Board Variants**; the **ESP32-P4 Target** and the classic-generation chip target above them own chip-wide facts. ESP32-P4 supplies the external network-backend seam, while firebeetle2 owns its fitted C6/SDIO/reset topology (ADR 0028). **artoo-esp32** remains fully supported alongside any ESP32-P4 board.
- A **Component Toggle**'s struct field, NVS key, registry name, and JSON API key are generic project vocabulary and never encode one Board Variant's own labeling; a **Board Component Label** is the only per-Board-Variant naming surface (ADR 0033, amended 2026-08-26 to include the API surface).
- **protoR2link** is the Component Toggle covering the entire dome-body link task, both transports together; **Dome Rotation** is a separate Component Toggle for the body's own dome-turning product (it was labelled Dome ESC until #504, 2026-11-09, when Dome ESC narrowed to the RC-pulse kind). The two are independent and never share a group or a label (ADR 0033).
- On the **ESP32-P4 Target**, the **protoR2link Primary Transport** stays UART — carried on a dedicated P4 UART — with the **protoR2link Fallback Transport** unchanged (ADR 0003).
- Evidence gathered in **Bench-Mode** maps to **Software Verified** or **Controller Upload Verified**, never directly to **Full Hardware Verified**.
- An **Epic Branch** is the documented exception to short-lived feature branches; the **Post-Release Main Workflow** still governs how it reaches `main` (a PM-approved PR at closure or milestone).

- The **Controller Console** has exactly two **Console Adapters**; every **Operation** behaves identically through both, on every board.
- **Serial Backpressure** is a property of the serial **Console Adapter**'s transport, never of the **Controller Console**: it changes what reaches the wire, never what an **Operation** does, and it is reported in the **Log Ring**, not refused at the adapter (grilling 2026-09-05).
- An **Operation** of type config is an **Apply Core** plus its **Commit Step**; of type status, a **Zone Snapshot** rendered as **Console Records**; of type action, a **Dispatch Core** returning an outcome instead of nothing.
- Every **Console Record** carries one **Request ID**; a write that entered through a **Console Adapter** carries its **Console Source** as its Command Source.
- A **Console Client** drives exactly one **Console Adapter** per session and adds no behaviour to the **Controller Console**; a scripted client may address either adapter, which is what makes a parity transcript a one-program job.
- A **Bench Runbook** row is replayed by a **Console Client** script that carries commands only; what the row expects stays on the epic's **Closing Ticket**, and each replay still leaves one dated evidence comment there.
- A **Known-but-unavailable** Operation reports exactly one **Availability Reason**; `not-in-this-build` and `not-on-this-board` are the two **Feature Availability** states, and `component-disabled` is a **Component Toggle** that is off.
- **Non-RC Control** is a **Commanded Mode**; the **Controller Console** can set it but is never gated by it for queries, configuration or non-motion actions.
- A **Commit Step** refreshes exactly one **Working Snapshot** and serializes every writer of its configuration path, adapters and Commanded Mode setters alike
- Every log line is written once, to the **Log Ring**; the serial **Console Adapter** is its only serial reader and the only writer of the serial wire after it binds
- Every project-created task has one **Measured Chain** recipe per chip, and its stack is never below its **Recorded Chain**; the sizing margin above the chain is a per-chip judgement recorded beside the chain in the recipe
- Stack safety is two links, not one: a compile-time assert gives `stack >= `**Recorded Chain**, and re-walking gives **Measured Chain**` <= `**Recorded Chain**. Only both together give `stack >= `**Measured Chain**. Where the walk is not run, the second link is absent and the property is unverified rather than false

## Example Dialogue

> **Dev:** "Can we mark the LED strip feature as bench verified after `pio test` and `pio check` pass?"
> **Domain expert:** "No — that is **Software Verified**. It becomes **Controller Upload Verified** after an ESP32 bench upload and smoke check, and **Full Hardware Verified** only after the LED strip is tested on the integrated droid hardware."
>
> **Dev:** "Should `docs/status.md` say `software-verified`?"
> **Domain expert:** "No — public docs should say what happened, such as 'Automated checks are passing.'"
>
> **Dev:** "Can `v1.0.0` ship before hoverboard drive hardware is available?"
> **Domain expert:** "Yes, if the release clearly states the drive hardware validation gap and includes a closure checklist."
>
> **Dev:** "Should the release notes include our internal verification labels?"
> **Domain expert:** "No — use a **Release Validation Matrix** with plain evidence wording by subsystem."
>
> **Dev:** "Should drive be one row in the matrix?"
> **Domain expert:** "No — split the firmware-side drive logic from the physical hoverboard integration."
>
> **Dev:** "Should RC be one row in the matrix?"
> **Domain expert:** "No — split receiver/diagnostic evidence from live dispatch and control evidence."
>
> **Dev:** "Should audio be one row in the matrix?"
> **Domain expert:** "No — split firmware-side audio control from real module playback, because module support and evidence vary."
>
> **Dev:** "Should dome be one row in the matrix?"
> **Domain expert:** "No — serial control, motion control, and body-link integration are separate verification surfaces."
>
> **Dev:** "Should servos and the lights share a row?"
> **Domain expert:** "No — treat servo control and actuation as the primary surface, and keep lighting as secondary capability."
>
> **Dev:** "Should WiFi, web UI, and OTA be one row?"
> **Domain expert:** "No — connectivity, interface behavior, and update/recovery flow need separate evidence."
>
> **Dev:** "Should safety be one row?"
> **Domain expert:** "No — drive failsafe, estop, watchdog recovery, and boot defaults are different safety proofs."
>
> **Dev:** "Should configuration be one row?"
> **Domain expert:** "No — saving, applying, and surviving reboot are separate proofs."
>
> **Dev:** "Should build and test checks be one row?"
> **Domain expert:** "No — public release notes should describe the evidence in plain language, not assume PlatformIO terminology."
>
> **Dev:** "Should UI be one row?"
> **Domain expert:** "No — loading, live updates, and saving/applying user actions are different proofs."

## Flagged Ambiguities
- "factory" names two unrelated things: the **Factory Sequence** catalog in the firmware, and the software factory, the agents that review, rework and triage on GitHub Actions (`docs/factory.md`, ADR 0071). Resolved by keeping the bare word for **Factory Sequence** and writing "software factory" in full in prose; `factory-failure`, `tools/factory.py` and the `factory:` comment markers are names in the software factory's own files, where no sequence is meant (2026-11-30, #520).
- "channel" names at least four unrelated things: an **LEDC channel** (the ESP32 PWM peripheral slot), an **RC channel** (an SBUS input), a PCA9685 board channel, and informally the servo itself. Resolved by naming the servo a **Servo Output**, its wiring an **Output Address**, and qualifying every other use ("LEDC channel", "RC channel") -- never a bare "channel" for a thing that moves (#286, 2026-09-07).
- "bench" was read as *"USB plus whatever test gear you can attach"* — a spare receiver, a signal generator, a loopback, a breakout, a bench servo/ESC, a scope or logic analyser were all listed as in scope. That is not feasible or practical on this project's bench, where a board is powered by the computer's USB cable and nothing else is connected. Resolved by defining **Bench-Mode** as USB-only with nothing attached. Connecting a jumper or probe is possible but is an exceptional measure the operator calls in a dire situation — never a routine capability, and never something a ticket may plan around — so a pin-level electrical check is scoped as droid-gate work by definition rather than by argument. The wrong reading had propagated from this glossary into six tickets and repeatedly produced bench tickets that quietly required hardware nobody could attach.
- "recommended" named two unrelated things: the **WiFi Client Mode** posture and whether the project tells a builder to buy a board; resolved by keeping **recommended** for the WiFi mode and naming the second one a **Builder Recommendation**. The #184 pass-tier vocabulary ("FULL PASS" / "DEVELOPER-ONLY PASS") is retired — it read as a test verdict on the board when it is a documentation decision about purchase advice.
- "measured chain" named two numbers that had drifted 720 B apart (2026-09-06, #271): the depth a fresh walk reports and the `*_MEASURED_CHAIN_BYTES` constant it is compared against. Resolved as **Measured Chain** (walked, of one image at one commit) and **Recorded Chain** (written down, what the stack is floored against). The tool already drew the line - `tools/check_task_stack_chains.py` says "the freshly walked chain must be <= the constant" - but called the second one three things, and this file called both the first. The drift itself was ADR 0040 line 25 coming true: "nothing notices the chain growing past it."

- "bench verified" was used for both clean software verification and actual ESP32 bench upload/testing; resolved by replacing it with **Software Verified**, **Controller Upload Verified**, or **Full Hardware Verified**.
- "dome link" / "dome serial" / "dome WiFi" were used inconsistently across task notes; resolved by using **protoR2link** for the subsystem name and **UART (slip ring)** / **WiFi (fallback)** for transport labels in operator-facing text.
- "AP mode" was used for both first-boot onboarding and ongoing hotspot operation; resolved by using **WiFi Provisioning** for onboarding and **Standalone AP Mode** for the ongoing operator-selected posture.
- "Fresh public release" blurred download source with controller state; resolved by using **Unprovisioned Controller** for the no-settings state.
- "Switch WiFi from the setup page" is resolved as a **Staged Network Switch**, not a fragile live toggle.
- "sleep" named two unrelated things: **Sleep Mode**, the droid-wide Commanded Mode an operator chooses (`robotState.sleepMode`, set through `commandedSetSleep()`, synced to the dome so both halves agree), and the per-output de-energize #286 drafted as "sleep-when-idle". Resolved by naming the second an **Output Release** and never calling it sleep — one is a posture the whole droid is in, the other is a hardware fact about a single servo. The two do meet in one place: `src/tasks/servo_task.cpp:272-278` takes the same park path for sleep as for estop, so both end in a release (#300, 2026-09-07).
- "data panel" names two things on the same square foot of the droid, and the catalog only holds one of them. **`dataport`** is the *door* (`cad_name: DataPortDoor`) - a servo-driven **Part** that opens. The **Data Panel** is the MAX7219 LED display beside it, which ReelTwo files under `body/DataPanel.h` and which [#320](https://github.com/mattiasbrandt/protoR2/issues/320) brought into our model as a body Part with a light **Part Kind**. Resolved by keeping **Dataport** for the door and **Data Panel** for the display, never "data port panel" for either. The same trap sits next door: **`chargebay`** is the *door*, while the **Charge Bay Indicator** is the display behind it - and neither display is in the catalog yet (2026-09-08).
- "CHIRP" names two unrelated things, and only one of them is ours to support. **CHIRP Audio Trigger** is a sound module in the **Sound** lineup, driven by `src/drivers/audio_chirp*` and confirmed in the README's supported set. **CHIRP Droid Control** is a separate project by the same author -- a *peer body controller*, running on an RP2350 with ExpressLRS/CRSF input and an EdgeTX telemetry script, which a builder would choose **instead of** protoR2 rather than alongside it. Resolved by **always qualifying the audio module as CHIRP Audio Trigger in operator copy and in any lineup**, never bare -- the same rule this file applies to "controller" and "channel". Internal identifiers (`chirpVol`, `audio_chirp`) and historical CHANGELOG entries keep the short form; they are unambiguous inside their own subject (operator, 2026-09-08).
- "capability" names two things: a panel verb in the **Dome Layout View Model** (`P1 + open`) and a board topology fact in a **Board Capability Gate**; resolved by qualifying every use — "panel capability" in dome-layout text, **Board Capability Gate** for the compile-time tier.
- "controller" was used bare for the board hosting protoR2, while a droid in fact carries at least four kinds: the **Body Controller** (the coordinator), the **Radio Controller** (the RC gear), the dome's own controller, and a motor controller driving servos, the dome or the feet. Resolved by **qualifying every one and never using "controller" bare in operator copy at all** — unconditionally, not only where a second kind can be on screen, so the word never depends on what else the page happens to show (#298, 2026-09-08). The three established terms (**Controller Upload Verified**, **Unprovisioned Controller**, **Controller Console**) stand: each is unambiguous inside its own subject.
  **Knowingly incomplete.** The backlog was counted at 66 operator-facing occurrences, of which **53** say "controller" bare for the board and become **Body Controller**; 8 more are one asset label copied verbatim into eight files, and the genuine ambiguity is **3 strings on `drive.html`**, the hoverboard's motor controller. The earlier "roughly 35" was low, and the shape is the opposite of what was assumed: nearly all of it is coherent, so the work is a mechanical qualification pass rather than a disambiguation. It is deferred to execution because no ticket on the #175 map ships product code — recorded so this is read as pending work, not as a ruling that bare "controller" is acceptable (#298).
- "capability" was about to gain a third meaning — a board-declared *pin value*, sitting beside the yes/no gate and the option-set. Resolved by naming it a **Board Lane**: a Gate says what a board can support, a Lane says where it routes a signal. This is the same refusal the Framework Envelope entry below records, applied a second time. It surfaced from a real defect: `data/setup.html:274-292` hardcodes artoo-esp32's S1/S2/S3 header legend *and* its GPIO 16/17, 26/35 and 33/34 as fact on every board, so a firebeetle2 operator is shown three headers their board does not have and six pin numbers belonging to another board (#304, 2026-09-07).
- "capability envelope" was drafted for the framework facilities compiled out of the artoo image; that would have been a third meaning of "capability", so it is a **Framework Envelope** — the silicon keeps the capability, the image simply does not carry the framework code for it.
- "feature flag" was used loosely for all three tiers; resolved by naming them **Board Capability Gate**, **Build Feature Flag**, and **Component Toggle**, and never using "feature flag" unqualified. A fourth tier joined them (#302, 2026-09-07): a **Component Member** names which member of a **Component Family** is fitted, wherever the image offers more than one to choose between (#302 again, 2026-09-09 — the condition was first written against the board's gate, and the gate answers a different question). The four answer four different questions — can this board be wired for it, is it in this image, is it fitted, and which one is it — and none of them is a "feature flag". A fifth was proposed for *what a board has room to show* and refused (#382, 2026-09-11): a file that ships to one image and not another is **is it in this image**, so the **Build Feature Flag** widened to cover files rather than the ledger gaining a term — the same refusal recorded for `capability envelope` and for the pin value that became a **Board Lane** (ADR 0065).
- "dome" was used at once for the body's dome-rotation actuator, the **protoR2link** communications link, and the dome's panel/sequence system; resolved by keeping **Dome ESC** (the actuator), **protoR2link** (the link), and **Dome Layout View Model** (the panel read-model) as separate terms, never grouped under a bare "Dome" label (ADR 0033). A fourth sense joined in #303 (2026-09-07): the physical board fitted in the dome is the **Dome Controller**, and the lineup category for what turns the dome is **Dome Rotation** — chosen over "dome drive" so that "drive" stays with the feet, and over "dome motor controller" because it sat one word from Dome Controller while meaning something else entirely. A fifth step came in #504 (2026-11-09): "Dome ESC" had been standing for the actuator in general, but a SyRen 10 on packet serial turns a dome without being an ESC. **Dome ESC** now names the RC-pulse kind only, and the actuator in general is said as **Dome Rotation** plus the product's name, with no new noun.
- Component Toggle identifiers (`arm1`/`s1_hoverboard`/etc.) were named after the artoo.uk PCB's own silkscreen legend; resolved by making the identifier generic project vocabulary and moving the board-specific text into a **Board Component Label** (ADR 0033).
- "web control" read as a network-authentication gate; resolved as **Non-RC Control**, a motion-consent **Commanded Mode** - the `webControlEnabled` identifier and page copy follow in the Controller Console epic.
- **Non-RC Control**'s name reaches wider than the thing does, and the gap is a live one rather than a wording preference (#292, 2026-09-08). The term says an operator consents to a non-RC source commanding the droid; what it actually gates is `POST /api/drive` and the action-test dispatch path, so it holds back playing a random sound while `POST /api/servo` carries no consent check at all and never has - nor do sequences or the dome. On the drive path it is additionally a **no-op in both directions**: it only permits when an SBUS failsafe layer is latched, and that same latch zeroes the output, so consent changes a refusal into a silent zero and never into motion. Resolved for now by **leaving the behaviour exactly as built** (operator, 2026-09-08) and recording the gap here, so the reach is a known fact rather than a surprise - and so the failsafe override is not re-proposed by the next reader of the definition. Three surfaces state the reach wrongly and are recorded on #292 rather than fixed here.
- "action registry" holds status, config and event rows too; resolved by making **Operation** the umbrella for what the **Controller Console** can run or query while "action" stays a registry type, and by keeping rows that only describe a field inside an aggregate response as metadata rather than standalone Operations.
- The Console plan drafted `not_included` / `unsupported_on_board` beside the browser's `not-in-this-build` / `not-on-this-board`; resolved by reusing the browser tokens and one kebab-case convention for every token the protocol defines - field names are carried from the API's JSON keys and are not tokens.
- "the Apply Core contract" was used (2026-09-04, #226) to mean the calling convention of the seam - resolved: the contract is the response bytes and the plain outcome; how a **Working Snapshot** crosses the seam is not part of it
- "one seam" (2026-09-04, #268) was used to mean one function every serial byte passes through - resolved: ownership of the serial wire is by task; the function seam is a consequence, not the invariant
- "OTA" and "firmware update" each named two unrelated things: replacing the controller's own image (host, over WiFi, ArduinoOTA :3232) and replacing the fitted co-processor's image (host-to-module, over SDIO); resolved by keeping **Firmware Update** for the controller and naming the second a **WiFi Module Update**. Issue #241 was retitled for exactly this confusion.
- "verdict" named two different levels at once: a **Soak Driver**'s own result and the whole run's. Resolved by making the **Run Verdict** speak the drivers' words (`PASS`/`FAIL`/`INVALID`) rather than a second vocabulary. The #184 go/no-go wording ("NO IMMEDIATE BLOCKER", "NO-GO", "INVALID / UNKNOWN") is retired for the same reason its pass-tier wording was: it names a gate that closes with one epic, on an instrument meant to outlive it. The collapse of an unavailable driver to `INVALID` is kept — that is the rule, not the wording (ADR 0035).
- "the soak script needs re-running because the vocabulary changed" was wrong and is recorded so it is not repeated: **a rename cannot invalidate a measurement.** Driver verdicts are where judgement lives and they were already neutral. What forces a re-run is a change to what the harness *judges* — the reconnect storm's stall classification — never what it *calls* the answer.
- "sequence" carried two head nouns on one page: `data/seq.html:17` showed the operator **"Learned Sequences"** while `data/shell.js:30` put **"Sequences"** in the nav - the one-concept-two-names finding this map borrowed from the reference's own UX review, live in our own code. Resolved by making **Sequence** the single operator noun whatever the thing's size: one move across eight panels, or a phrase built from three others, is a Sequence, because #331 deliberately made a sequence inside a sequence the same kind of thing and a second word would undo that. **Factory**, **Learned**, **Retrained** and **Migrated** demote to *provenance qualifiers* - they stay exact in this ledger and appear in copy only where provenance is the subject, never as the head noun on the page a builder authors on. A **Gesture** is a step, not a small Sequence (#288, 2026-09-08).
- "Parts" the destination sits one letter from **Part** the model term, and the pairing is deliberate: the plural is the page where a builder meets every Part of their droid, the singular is what the page is full of - the same relationship **Wiring** already has to wiring. The label it replaces, **Servos**, is retired: it was already wrong, because since #320 an **Output** may drive a light, so a page named for one kind of Output misnames itself (#288, #296, 2026-09-08).
- "bearing" names two things that differ by what moves. A **Part**'s `bearing_deg` in the **Droid Parts Catalog** is a *fixed* fact about where that part sits on the dome - PP3 at 59.5 degrees, taken from the vendored dome drawing (#445, 2026-10-02) - and does not move when the dome turns. The **Dome Bearing** is where the whole dome is currently pointing relative to the droid's body, and changes every time it turns. Resolved by keeping `bearing_deg` for the part and **Dome Bearing** for the dome, never a bare "bearing" for either. The two meet in exactly one place: a step that asks the dome to turn until a given part faces front (#322, 2026-09-08).
- "speed" names three unrelated quantities across one droid, and one of them is not a rate at all. The **Foot Drive**'s is a preset tier (`speedPreset`, `speedLimitMax`); the dome's is a signed percentage of full output (`speedPct`, -100..100); and a **Servo Output**'s is a **time** - how long a full throw takes, in milliseconds - because a builder checks a door with a stopwatch, not a rate table. Resolved by qualifying every use and never a bare "speed" in operator copy: **drive speed preset**, **dome speed**, and a Servo Output's **Motion Profile**, whose fields are named for what they are - *time to full throw* and *time to get up to speed* (#286, 2026-09-08).
- "named sound" and "**Named Track**" are one concept under two names across three surfaces: `data/sound.html:106` heads the card **Named Sounds**, `docs/api.md:624` and the `/api/audio/tracks` route say **named tracks**, and `docs/sequence-authoring.md:167` manages both in a single sentence. Resolved by **Named Track** everywhere, matching this ledger and the API. It is the same finding #288 closed for `Learned Sequences` against `Sequences`, one subsystem along - and worth reading as evidence that the sweep #298 owns should cover page headings, not only nav labels (#326, 2026-09-08).
- "radio module" was proposed as the operator noun for the **WiFi Module** and rejected: "radio" already means the RC gear to a droid builder, and in this codebase it already means a radio-button input (`data/wifi.html:77,84`, `data/rc.js:797,934`) - on the two pages the control would sit nearest. The residual risk of **WiFi module** is accepted knowingly: the same chip can serve Bluetooth (`hostedInitBLE()`), so if protoR2 ever uses it for BLE the name needs revisiting, and a rename is a real change rather than a copy tweak.
- "Setup" named two unrelated surfaces: the page an operator returns to in order to change what is fitted, and the guided first run they do once. Resolved by splitting `data/setup.html` into **Configuration** (what the droid is made of) and **Maintenance** (inspecting and repairing it), and reserving **Setup** for guided first run only. The collision was live before a line of wizard code existed - that one page already held eight cards spanning both jobs (#288, 2026-09-07).
- "Drive" is on course to name three things - the feet, a body servo controller and the Dome ESC - once the component families of the operator-experience standing direction land. Resolved early by renaming the wheeled subsystem **Foot Drive** across operator copy and the nav, while the `drive` domain label, the Drive State Zone and `drive`-prefixed identifiers keep their names. Adopted deliberately without a live collision, so the rename lands while the surface is still small; this is the opposite call to "radio module" above, and the difference is that the collision here is scheduled rather than hypothetical (#288, 2026-09-07).
- one page carried three names at once - `data-page="home"`, the nav label "Home" and the browser title "Dashboard" - with "RC" / "RC Control" doing the same on a second, and `data/shell.js` flipping title word order between `{name} - X` and `X - {name}`. Resolved by making the nav label, the page title and the docs agree on one word per page, **Dashboard** for the landing page; `data-page` keys stay identifiers and are not operator vocabulary (#288, 2026-09-07).
- "availability" was about to name two different axes at once: what is true of **this controller** (the seven states `data/setup.js` resolves from the identity manifest) and what is true of **the project** (a component on the roadmap that nobody can have yet). Resolved by keeping roadmap cards out of the availability state machine entirely - they are greyed and unselectable, carry no state token, and never reach `reasonFor()`. `resolve()` therefore never gains a state it has no manifest to produce. The residual is that a greyed card still owes the operator an honest sentence under maker-voice rule 7, which is #298's to write (#288, 2026-09-07).
- three glossaries already existed - this file (Language, Flagged Ambiguities), `docs/terminology.md` (project acronyms) and the Naming section of `docs/ui-copy-voice.md` - and none of them claimed operator-facing words, so a fourth was nearly started. Resolved by making **GLOSSARY.md the single ledger** for terms and collisions whichever audience they start in; the other two carry rules and acronyms and point here (#288, 2026-09-07).
- "Artoo" named both the project (protoArtoo, until v1.3.x) and the artoo.uk board. Resolved by renaming the project **protoR2** (`protor2` where lower case is required) and keeping **Artoo** for the board alone: the Artoo PCB, the `artoo_esp32` environments and the board's `artoo.local` default (operator, 2026-10-06, #477, ADR 0069).
