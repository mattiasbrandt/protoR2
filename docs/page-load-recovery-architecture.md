# Page Load Recovery architecture and rollout handoff

> **Mechanism updated for PsychicHttp.** This document describes the page-load recovery
> architecture and rollout as currently implemented on ESP-IDF's `esp_http_server`
> backend via PsychicHttp (epic #75 migration). The product decisions -- request classes,
> Recovery Capacity, page bootstrap, rollout order, verification matrix -- remain as
> designed. For architectural decisions see
> [ADR 0021](adr/0021-project-owned-web-request-seam.md) (project-owned request seam),
> [ADR 0022](adr/0022-connection-admission-on-esp-http-server.md) (connection and request admission),
> [ADR 0024](adr/0024-response-phase-deadline-send-override.md) (response-phase deadline), and
> [ADR 0016](adr/0016-busy-recovery-page-wire-contract.md) (Busy Recovery Page).

Implementation-ready design for issue #52 ("Design safe web page-load recovery under
constrained ESP32 memory"), synthesized once the lifecycle evidence, acceptance
envelope, browser prototype, current-stack feasibility, and wire contract were all
resolved (issue #59). This document is the handoff -- it makes each remaining
implementation slice independently grabbable without reopening the decisions below.
It is a synthesis and pointer document, not a replacement for the ADRs it references.

## Table of Contents

- [Admission seam](#admission-seam)
- [Request classes and exception paths](#request-classes-and-exception-paths)
- [Connection-lifetime accounting](#connection-lifetime-accounting)
- [Recovery Capacity boundary](#recovery-capacity-boundary)
- [Common Page Bootstrap interface](#common-page-bootstrap-interface)
- [Page, resource, and section inventory](#page-resource-and-section-inventory)
- [Page rollout order](#page-rollout-order)
- [Operation Deadline categories](#operation-deadline-categories)
- [WiFi-first tracer gate](#wifi-first-tracer-gate)
- [Cross-page generalization gates](#cross-page-generalization-gates)
- [Verification matrix](#verification-matrix)
- [Stop and rollback rules](#stop-and-rollback-rules)
- [Open items not resolved by this document](#open-items-not-resolved-by-this-document)

## Admission seam

Implemented across ADRs 0021 (request seam), 0022 (connection and request admission),
and 0024 (response-phase deadline). On ESP-IDF's `esp_http_server`, admission runs in
two layers:

**Connection Admission** runs from the server's socket-open callback
(`src/web/web_admission_psychic.cpp`) before any HTTP byte is parsed. It is blind to
the URL and makes a rate-limiting and heap-floor decision based only on the socket
itself. Rejected connections are never opened by the HTTP server, allocating nothing
at rejection time.

**Request Admission** runs from a global middleware that chains before route matching
and before a static file is opened. It runs once the HTTP request head has been read,
so it can see the URL and distinguish estop from ordinary requests. This layer gates
the same heap floors and the in-flight request cap that appear in the Request Classes
section below.

The two-layer split is forced, not stylistic (ADR 0022). At the socket layer there is
no HTTP context -- no method, no URL -- so policies that depend on the request must
live in the request layer. Both layers are needed because the socket layer alone
cannot distinguish which requests should bypass the cap. The consequence of this design
is that the estop bypass is exempt at the request layer but cannot be exempt at the
socket layer; this is parity with the prior stack's behavior, not a regression
(ADR 0022).

## Request classes and exception paths

The request-admission middleware (`src/web/web_admission_psychic.cpp`) enforces three
distinct classes:

- **Diagnostic** (`/api/status`, `/api/profiler`, `/api/coredump`,
  `/api/admission/trace`, `/api/health/detail` and `/api/events`;
  `webPathIsDiagnostic()` in `src/web/web_admission.cpp`): gated by the looser
  `PA_ADMISSION_MIN_LARGEST_FREE_BLOCK_DIAG` floor (7500) so operators can still
  see what's happening during a rejection window. These routes should remain
  reachable even under heap pressure. `/api/admission/trace` is listed on every
  build, though only a `PA_ADMISSION_TRACE` build serves it, and
  `/api/health/detail` is the Dome Controller's.
- **Non-diagnostic** (everything else -- static assets, ordinary `/api/*` calls,
  uploads): gated by `PA_ADMISSION_MIN_LARGEST_FREE_BLOCK` (9000) and the inflight cap
  (`PA_ADMISSION_MAX_INFLIGHT_REQUESTS`, typically 6). Diagnostic requests are
  checked against the same cap, apart from `/api/events`: a stream is long-lived,
  so it is neither checked against the cap nor counted in it (the event stream has
  its own cap of 3).
- **Estop** (`/api/estop`): the sole exception path -- bypasses request admission
  entirely, never counted against the cap, never refused. This is not new; it is the
  existing invariant this architecture must preserve, not change.

## Connection-lifetime accounting

An admitted (non-refused) request, other than estop and `/api/events`, is counted in
the inflight cap from the request middleware's entry point until the handler returns (via an RAII `InflightSlot` guard
in `src/web/web_admission_psychic.cpp`). The server writes the response synchronously
from the handler, so this timing covers the whole request-response cycle. A refused
attempt is released immediately via connection closure or the Busy Recovery Page,
never incremented against the cap. This accounting boundary does not change as part of
this rollout; the Common Page Bootstrap's client-side Bounded Page Attempt/Operation
Deadline model is a client-side concept layered on top, not a replacement for it.

## Recovery Capacity boundary

Specified in ADR 0016 (wire contract) and ADR 0024 (implementation on esp_http_server).
When a request-admission floor or cap is exceeded and the refused request is a
main-frame navigation (`webIsMainFrameNavigation()`, read from its `Sec-Fetch-Mode`
and `Accept` headers), the middleware attempts to send a Busy Recovery Page (503
status, `Retry-After: 5` header) before closing the connection. Any other refused
request - a script, a stylesheet, an `/api/*` fetch - gets the bare close with no
body: its caller never renders one, and spending bytes on it during a pressure window
is what this layer exists to avoid (`src/web/web_admission_psychic.cpp`).

The response is one `static constexpr` byte buffer (status line + headers + HTML body,
`kBusyRecoveryResponse` in `include/web_busy_page.h`, `Retry-After` from
`PA_RECOVERY_RETRY_SECONDS`) written directly to the socket by
`webBusyRecoveryPageSend()` (`src/web/web_response_deadline_psychic.cpp`), bypassing
the normal `PsychicResponse` chain. The send is non-blocking (`MSG_DONTWAIT`) and gives
up after 250 ms (`kBusyRecoverySendDeadlineMs`), so a client too stalled to take the
page gets the close it was already headed for. This allocates nothing at rejection
time, which is load-bearing: the header-list allocation that breaks normal response
paths under heap pressure (ADR 0016) is sidestepped by writing directly to the socket.
After the buffer is sent, the middleware returns non-`ESP_OK` so the server closes the
connection.

So the browser sees an admission refusal of an API call or an asset as a dropped
connection - the bootstrap's `no-response` - never as `busy`. `busy` (503) reaches a
section loader only from a handler that answers 503 itself (a full queue, a link that
is down, a config write window held; [api.md](api.md)).

On this stack (unlike the prior AsyncWebServer stack), no Recovery Capacity slot needs
to be reserved: the server services all connections from a single task, so at most one
response can be in flight at once, and the Busy Recovery Page reuse is structural rather
than enforced. The wire contract (503 + `Retry-After: 5`) remains unchanged, grounded in
#54's measured ~10s recovery time rather than the generic 30-120s web-service overload
convention (ADR 0016).

## Common Page Bootstrap interface

Validated by the `prototype/issue-55-bootstrap` prototype (throwaway branch, not
merged). The shape to implement for real:

- A pure reducer over `{ resources, sections }`, mirroring
  `prototype/issue55-bootstrap/core.js`'s validated transitions:
  - **Resource Step Recovery**: resources load in declared order via a single
    cursor; a failure pauses the cursor and retries only that step; earlier
    completed steps are untouched; `resourcesReady` flips only once every resource
    has succeeded.
  - **Section Recovery**: sections are independent once resources are ready; one
    section's failure does not block or reset another; `sectionsStable` requires
    every section to be either done or visibly waiting to retry, not all succeeded.
  - **Page Startup Order**: `/api/events` (Live Page Updates) starts only once
    `resourcesReady && sectionsStable`.
  - **Single Active Request**: a single FIFO active-request slot shared across all
    request types except estop (see ADR 0019). Estop requests bypass the slot entirely
    and are sent immediately without queueing, matching the server-side admission bypass
    in `src/web/web_admission.cpp` (see `include/web_admission.h`).
  - **Hidden Tab Pause**: hiding stops new work dispatch; the one active in-flight
    request is left to finish within its deadline; showing again resumes from the
    actual next unfinished step.
  - **Operation Deadline**: `busy` outcomes retry using the server's `Retry-After`;
    `no-response` outcomes (including a deadline auto-expiry with no result) use
    growing backoff, since no server-given value exists for that case.
- `data/web_api.js` is the real host for this reducer's I/O: its `ApiError` kind
  classification (`timeout`/`network`/`http`/`bad-json`) and 503 -> "Device
  unavailable" mapping already exist and should be read by the reducer's outcome
  classification, not duplicated. Its `MAX_CONCURRENT_REQUESTS` is 1
  (ADR 0019). Its `Retry-After` header should be read directly for API-class busy
  outcomes rather than guessed.
- `data/page_loader.js`'s 3-attempt script retry-with-backoff was the prior art for
  Resource Step Recovery's script-loading half; the bootstrap absorbed that behavior
  rather than running a second, incompatible retry mechanism alongside it, and the
  loader was removed once every page had migrated.
- `data/status_stream.js`'s existing Hidden Tab Pause and reconnect-backoff for
  `/api/events` stays as the SSE transport underneath `liveUpdatesStarted` gating --
  except its known stuck-reconnect-after-first-failure defect (#61), which is a
  separate fix, not something this bootstrap rollout should paper over or wait on
  before generalizing the *gating* logic (see Stop and rollback rules).

### Mounting a surface (ADR 0048, #344)

Under the **Operator Shell** resources no longer arrive once. The shell's own
chain loads at boot; each surface a builder opens then adds a **wave** through
`PABootstrap.mountResources(entries)`:

- A wave is appended to the same single Resource Step Recovery cursor, in
  declared order, behind whatever is already loading. A name already in the
  chain is skipped, so a script shared with an earlier surface loads once for
  the session and its module state is never re-created.
- An entry is a script URL, or `{ name, load }` for a resource the host cannot
  load by itself. The surface's **markup** is the second kind: it must arrive
  before the scripts that bind to it, and a shed connection must be retried
  rather than abandoned, so it is a resource step rather than a second retry
  mechanism beside one -- the mistake ADR 0019 records `page_loader.js` making.
- The surface's scripts are read from the document that has just arrived, not
  restated by the shell, and are declared by the markup step itself once it
  lands. Its sections are declared as those scripts execute, exactly as they
  were when the surface was a page: `DECLARE_SECTIONS` is additive at any time,
  and a name already known is left alone, so no in-progress or completed
  section state can be discarded.
- **Page Startup Order is a session-level fact, not a per-mount one.**
  `liveUpdatesStarted` is sticky, so `pa:assets-ready` is announced once and
  `/api/events` is opened once for the session however many surfaces are
  visited. A surface that mounts afterwards is handed the session's settled
  facts by the shell instead (`data/shell.js`, `replaySessionFacts`), because a
  once-per-session event it registered for after the fact would never reach it.
  A page module that keys off `pa:assets-ready` must therefore guard on
  `window.PAAssetsReady` for the already-ready case, or read its own state from
  `pa:bootstrap-change` (`data/wifi.js` does the latter).

## Section Loader Outcomes

A section loader concludes in success or one of three failure outcome kinds
(`data/page_bootstrap.js`):

- **success**: the loader ran to completion without throwing.
- **busy** (HTTP 503): the server explicitly requested backoff via `Retry-After` header.
  A handler's own 503 only; an admission refusal of a fetch is a dropped connection and
  lands in `no-response` (see Recovery Capacity boundary).
  The bootstrap schedules a retry at the server's requested interval.
- **no-response** (network/timeout/HTTP non-503/malformed JSON): no usable result arrived.
  The bootstrap schedules a retry with exponential backoff, since no server-given interval
  exists for that case.
- **failed-terminal** (incompatible or device-error): unrecoverable permanent failure.
  Examples: invalid manifest structure from a 2xx response, deterministic 500 server error.
  No automatic retry timer is scheduled; the section remains in `failed-terminal` status
  until explicitly reset by operator action (`retryNow` or `refreshSections`). Terminal
  failures count toward `sectionsStable` so a page with one terminal section still starts
  live updates rather than waiting forever for recovery that will not come.

**Recoverability taxonomy:**
- Network loss / connection timeout / truncated JSON → `no-response` (retryable backoff)
- HTTP 404 or 2xx with missing/invalid required keys → `failed-terminal` (incompatible)
- HTTP 503 → `busy` (honor Retry-After)
- Deterministic HTTP 500 (e.g., `GET /api/identity`'s "identity response overflow") -> `failed-terminal` (device-error)

**Fault-Injection Coverage:**
Page bootstrap behavior is verified via deterministic fault-injection fixtures in the web
behaviour suites (`test/test_web/test_page_bootstrap.js`,
`test/test_web/test_section_loaders.js` and the per-slice suites beside them), not
live-hardware iteration. Each page slice requires coverage of:

- Busy (503 Retry-After)
- No-response (network, timeout, malformed JSON)
- Terminal incompatible outcome
- Section successfully completes after failure
- Hidden tab pause and resume
- Operator `retryNow` and `refreshSections`
- Cancellation and queued-deadline lifecycle
- Command priority (estop/safety actions bypass the single active slot)

## Page, resource, and section inventory

Every surface declares its script chain via `data-scripts` on `<html>`. Since
ADR 0048 the browser loads exactly one document -- `index.html`, the Operator
Shell -- and its inline recovery kernel (`data/_recovery_kernel.html`) fetches
`page_bootstrap.js` with retry and hands it the shell's own chain (the
`data-scripts` of `index.html`). Each surface's chain is then
handed over as a wave when that surface is first opened, and the shared prefix
in it is skipped as already loaded. `overlay.js` (the shared question, Escape
and receipt, #456) is in the shell's chain and, after `web_api.js`, in the
chain of every surface that calls it; the loader runs it once. Every surface shares the
shell's prefix, then its own scripts.

Which scripts a surface adds is its own `data-scripts` attribute; this page
does not keep a copy of the list. Two surfaces carry a rule of their own here:
Firmware's upload flow is exempt from the Operation Deadline, and Sound's catalog
load uses the Catalog deadline (both below).

Each surface's file also carries a thin delegate that hands a direct visit to
the shell at that surface's hash route, so every address that worked before
ADR 0048 still opens what it names. A delegate carries **no** recovery kernel:
its `<head>` never runs, so only `index.html` inlines it (ADR 0048 amendment,
2026-09-13, #382). `setup.html` is the exception: since #404 it is a
forwarder with no body and no chain, kept so the old address opens
Configuration through the `setup` alias.

## Page rollout order

Locked in ADR 0019: `wifi` (done by #52) -> `firmware` -> `sound` -> `servo` ->
`dome` -> `setup` -> `rc` -> `drive` -> `seq` -> `index`. Cheap/non-safety pages
first to absorb early mistakes in the newly-generalized bootstrap; `rc`/`drive` wait
until the pattern is proven elsewhere; the two heaviest/highest-traffic pages go last.

## Operation Deadline categories

Locked in ADR 0019: exactly two categories, no more.

1. **Ordinary** (6000ms) -- the default for everything: page documents, static
   resources, ordinary API calls, `/api/events` connect. Matches the existing
   `web_api.js` `DEFAULT_TIMEOUT_MS` and the validated prototype's
   `OPERATION_DEADLINE_MS`.
2. **Catalog** (12000ms) -- `GET /api/audio/catalog` only, matching its
   already-established real value (`CATALOG_DEADLINE_MS` in
   `data/page_bootstrap.js`, which `data/sound.js` passes for that request).

`firmware.html`'s OTA/filesystem-upload flow is exempt from both -- it is not a
deadline-governed flow, it is a separate bespoke progress-and-reconnect mechanism
(`fsProgressBar`, `waitForReconnect` in `data/firmware.js`) predating this epic.

## WiFi-first tracer gate

Per #52's own text: `wifi.html` must be the first page migrated, because it must
remain reachable during WiFi Provisioning and Network Recovery Mode. No other page
may generalize past what the tracer proves until both visible recovery and warmed
memory recovery pass on the Supported ESP32 Board for that tracer.

## Cross-page generalization gates

Locked in ADR 0019. Every page slice requires only the deterministic browser
fault-injection checks (per the #55 fixture seam -- busy, no-response,
required-resource failure, section failure, hide/show, retry, queued-deadline/
cancellation, command-priority), no live hardware. The full live-hardware ADR 0017
envelope run is reserved for three checkpoints only: the WiFi tracer, the *first*
non-tracer page slice, and the *final* page (`index.html`).

## Verification matrix

| Check | Scope | Cadence |
|---|---|---|
| `pio check` / native build | Every code-changing commit | Always |
| Browser fault-injection checks (fixture seam) | Every page slice | Every slice, mandatory gate |
| ADR 0017 live-hardware envelope | WiFi tracer, first non-tracer page, final page (`index.html`) | 3 checkpoints only |
| `/api/audio/catalog` 12000ms deadline behavior | `sound.html` slice specifically | Once, at that slice |
| OTA/filesystem-upload flow unaffected | `firmware.html` slice specifically | Once, at that slice (confirm bootstrap changes did not touch the existing exempt flow) |

## Stop and rollback rules

Locked in ADR 0019:

- A page slice's fault-injection checks fail: that page's migration stays unmerged;
  do not advance to the next page in the rollout order; re-diagnose via the same
  fixture checks, not live-hardware iteration, before retrying.
- A milestone live-hardware envelope check fails even though that page's own
  fault-injection checks passed: pause the entire rollout until root-caused --
  do not migrate further pages on top of a possibly-broken foundation.
- No page may ever claim the rapid-refresh+3-tab scenario class as passing (open
  pending #62). The bootstrap's `liveUpdatesStarted` gating logic may generalize
  page-by-page as designed, but the underlying `/api/events` reconnect behavior is
  not "proven" beyond what is already true today until #61 lands.

## Open items not resolved by this document

- **#61** (SSE stuck-reconnect after first-connect reset) and **#62** (rapid-refresh
  +3-tab sustained-refusal repro) -- both filed, both explicitly out of scope for this
  architecture; the standing exclusions above account for their existence without
  resolving them.
- The small inflight/SSE-cap gap in the early admission seam (ADR 0018) -- scoped as
  a short future follow-up, not blocking this rollout.
- The `artoo_esp32_profiler`-build lifecycle-timing trace (`/api/profiler`'s
  request-start/response-ready/disconnect data) -- still not captured per #54's own
  final comment; any timing-stage thresholds beyond what ADR 0017 already locks stay
  open pending that pass.

With this document, ADR 0016/0017/0018/0019, and the #55 prototype, #52's own epic
issue may be ready to close or re-scope down to just tracking the page-by-page
rollout as a checklist -- that decision belongs to the epic's owner, not this
document.
