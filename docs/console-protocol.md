# Controller Console protocol

The Controller Console is one command language shared by two operator surfaces:
the **Console** command box on the browser Dashboard and a **serial terminal**
attached to the controller's USB port. Both surfaces send the same lines and
receive the same results; this page is the reference for that language and its
result format. Architecture and rationale: ADR 0036. Vocabulary: `GLOSSARY.md`
(Controller Console, Operation, Console Record, Request ID, Availability
Reason, Non-RC Control).

Everything the firmware already implements is reachable here - every action,
every status and profiling query, every non-secret configuration value. Nothing
is reachable here that the firmware does not already implement, and nothing is
hidden behind a per-board subset.

## 1. Command line

A command is one line: an **operation name** followed by zero or more
**arguments**.

```text
sound.action.random-humming
drive.action.move speed=200 steer=0
system.status.health
system.config.log-level
system.config.log-level value=debug
wifi.config.settings mode=client sta-ssid="Workshop WiFi"
```

### 1.1 Operation names

- The canonical name of a registry entry is the command:
  `<domain>.<type>.<verb-noun>`, lowercase, kebab-case within a segment.
- The registry **type** decides what the line does:

  | Type | With no arguments | With arguments |
  |---|---|---|
  | `action` | executes | executes with parameters |
  | `status` | returns a snapshot | invalid (queries take no arguments) |
  | `config` | reads the current value(s) | validates and applies the write |
  | `event` | listed by `help`/`operations`, **not executable** - events are output | - |

- Existing short RC tokens remain accepted **aliases** (`sound_rand_humming`);
  help, completion, responses and documentation always show the canonical
  name. An alias resolves through the same operation and never creates a
  second path.
- Names, argument keys, aliases and meta-commands are **case-sensitive
  lowercase**. Argument *values* preserve case.

### 1.2 Arguments

- Whitespace-separated `key=value` pairs. Keys are kebab-case and belong to the
  operation's argument schema; an unknown or missing required key is
  `invalid` with the key named.
- Double quotes preserve spaces and `=` inside a value:
  `sta-ssid="Workshop WiFi"`. Backslash escapes a quote or a backslash inside
  quotes. Single quotes have no special meaning.
- Quoted values may contain valid UTF-8 **only where the operation's schema
  permits human text** (an SSID, a display label). Raw Marcduino / manual
  command operations keep their existing prefix, length, character-set and case
  rules; the Console does not broaden that protocol.
- Limits are measured in **bytes**, matching the firmware's fixed buffers (for
  example the 32-byte SSID limit).

### 1.3 Line ending and malformed input

- CR, LF or CRLF terminates a command; CRLF is one ending.
- A line longer than the input buffer is **discarded whole** and answered with
  `invalid reason=line-too-long`; a truncated command never executes.
- **The two adapters enforce that at different lengths, and both refuse
  explicitly.** The browser accepts 255 bytes (`src/web/api_console.cpp`'s
  command buffer); serial accepts 62 (embedded-cli's default `cmdBufferSize`
  of 64, less the two bytes tokenisation reserves). Serial used to truncate
  silently and run the prefix instead - closed by the vendored library's
  Patch 7 (`lib/embedded-cli/VENDORED.md`), which refuses the line and calls
  back, and `include/console_line_overflow.h`, which answers with the same
  record the browser emits. Aligning the two *lengths* is a separate question:
  it means growing the Console task's fixed embedded-cli buffer, and task and
  static buffer sizes on this project are measured on real boards, not chosen
  from a host. Until that measurement exists, a command between 63 and 255
  bytes is refused on serial and accepted in the browser - visibly, on both.
- **The refusal is answered when the line ends, so the line's ending has to
  arrive.** On serial that is a property of the transport rather than of the
  Console. The controller's USB CDC driver discards input it has no room for,
  and it does so silently - no flag, no counter, nothing a reader can notice
  afterwards - so the bytes at risk on an over-length line are the ones at its
  end, which is exactly where its terminator is. Losing the terminator does not
  lose the refusal; it **defers** it to the next line's terminator, which then
  answers for both, so the over-length line's `line-too-long` arrives late
  against the wrong request and the command typed after it is never answered
  at all. The controller therefore holds a whole over-length line - four times
  the longest line this protocol defines - in its serial input queue, and reads
  that queue every millisecond while input is arriving instead of every ten
  (`include/console_task.h`, `src/tasks/console_task.cpp`). One host write
  larger than that queue can still lose its tail, and the driver still reports
  nothing when it does: that is the one remaining case in which an over-length
  line's refusal can be late, and it is outside the line lengths this protocol
  defines.
- A NUL byte or malformed UTF-8 in a quoted value fails explicitly
  (`invalid` with a reason); nothing is silently dropped or "fixed".

## 2. Meta-commands

Meta-commands are Console vocabulary, not registry entries; they never appear
in the catalog and cannot be bound or aliased.

```text
help
help sound.action.random-humming
operations
operations type=action
```

- `help` - the command language in brief and how to list operations. On
  serial, carries a `detach_key` field (Ctrl-C - see section 8); the browser
  adapter has no detach convention and this field is absent there.
- `help <operation>` - description, argument schema, aliases, current
  availability and its reason. See section 3.4 for the `help_file_status`
  field that reports help file availability.
- `operations` - every catalog entry with its type and availability;
  `type=<action|status|config|event>` filters. Known-but-unavailable entries
  are listed with their reason - discovery shows what exists, not only what can
  run right now.

### 2.1 Operations listing output volume - no paging (decided, #219 R1)

The `operations` command lists every catalog entry. Measured, not
estimated, by summing each entry's rendered item line against the shipped
catalog table (`src/console/console_catalog.cpp`) and `artoo_esp32`'s actual
macro values: the profiler/admission-trace entries answer `not-in-this-build`
on that board, the WiFi-module entries answer `not-on-this-board`, and the
`not-on-console` entries (#474) carry that reason, each with a longer item line. Line
shape is `< id=<n> type=item value=<name> (<type>[, <reason>])` plus the CR LF
terminator (#267), with a single-digit request id.

At 115200 8N1 the listing takes about a second on the wire. The exact figure
moves with every catalog row; the decision below rests on its order of
magnitude.

**Decision: no paging.** On both serial and web transports the listing is
emitted in full, in one request. Justification:

- The cost is wire time, not a safety cost. `operations` used to hold the
  shared serial mutex for that whole window, blocking every other task's log
  line (#219 R1) - that was the actual defect, and it is fixed by locking
  per record line (section 3.1), not by paging. With the mutex held per
  line, `operations`' second or so is Core 0 non-real-time wall-clock time; it never
  touches Core 1 and never delays a log line by more than one record's
  width. Paging would trade that one linear wait of about a second for a slower,
  stateful, multi-round-trip one, for no remaining safety benefit.
- `operations` is an explicit, operator-typed discovery command, not
  telemetry - it is not issued in a loop, and a bench operator reading a
  catalog can wait about a second for it.
- A paging protocol (chunk size, a `more` continuation, cursor state per
  session) is real design and state to carry on an already resource-constrained
  embedded console, for a command whose entire cost is about a second and
  whose result usefully reassembles by Request ID either way (below).
- This is a function of the byte count, not a fixed exemption: if the
  catalog grows by an order of magnitude, or a board ships at a lower baud
  rate, re-measure (sum each entry's rendered `< id=<n> type=item
  value=<name> (<type>[, <reason>])` line plus its CR LF against the built
  `src/console/console_catalog.cpp` and that env's actual build flags) and
  revisit before assuming the answer still holds.

**What "no paging" does NOT mean:** it does not mean the listing is atomic on
the wire. Per section 3.1, records of one request may be separated by other
lines - `operations`' `item` records can have log lines from other tasks
land between them, and a reader reassembles the group by Request ID, not by
assuming contiguity. The invariant that does hold, unconditionally, is
section 6's "no line is ever interleaved inside another": every record and
every log line is whole on the wire, never split mid-line.

## 3. Results: Console Records

The firmware answers every command with one or more **Console Records**, one
per line, prefixed `< ` on serial. Each record is a sequence of `key=value`
pairs; the first pair is always the Request ID.

### 3.1 Record types

```text
> sound.action.random-humming
< id=18 type=result status=ok outcome=queued

> system.status.health
< id=19 type=begin operation=system.status.health
< id=19 type=field name=heapFree value=42120
< id=19 type=field name=heapMin value=31840
< id=19 type=field name=estop value=false
< id=19 type=end status=ok outcome=completed

> system.config.log-level value=debug
< id=20 type=result status=ok outcome=applied

> system.action.profiler-trace-start
< id=21 type=result status=err outcome=unavailable reason=not-in-this-build
```

| `type=` | Meaning |
|---|---|
| `result` | The whole answer to an action or a config write, in one record |
| `begin` | Opens a multi-record answer (a query) |
| `field` | One scalar of a query: `name=<api-json-key> value=<value>` |
| `item` | One element of a list; repeated `item` records represent lists |
| `end` | Closes the group with `status=ok` or `status=err` |

Every record carries `id=<n>`. Because logs and events keep streaming, records
of one request may be separated by other lines; the Request ID is how a reader
reassembles them.

On serial only, a `result` or `end` record carries `dropped=<n>` when `<n>`
earlier records of that same request did not reach the wire - because the sink
could not secure USB CDC transmit room for them (ADR 0038), or because the
record did not fit the adapter's record-line buffer; the field is absent when
nothing was dropped. The second case is the reason the field counts records
rather than waits: a record that cannot be formatted is lost exactly as
completely as one that cannot be sent, and it used to leave nothing at all
behind (#282). A dropped
closing record itself just leaves the group unterminated, which a reader
already treats as loss - the two together make every drop visible on the
wire. The browser adapter builds its JSON response whole and never emits this
field.

### 3.2 Request ID

Assigned by the firmware, monotonic, and **one counter across both surfaces**:
a browser session may see gaps while a serial session is active. Operators
never type an ID.

### 3.3 Status, outcome and reason

- `status=ok|err` - whether the request was accepted.
- `outcome=` - what happened, from a **stable** set:

  | Outcome | Meaning |
  |---|---|
  | `queued` | accepted by the responsible non-blocking queue; **not** "physically completed" |
  | `completed` | answered in full before the record was written - queries (`help`, status) run synchronously, so nothing was queued and nothing changed |
  | `applied` | a configuration value changed and, where the value persists, was persisted |
  | `staged-until-reboot` | accepted and saved; takes effect at the next boot (Component Toggles, staged network switch) |
  | `unavailable` | the operation exists but cannot run now - see `reason=` |
  | `blocked` | a safety or state rule refused it - see `reason=` |
  | `queue-full` | the owning queue could not accept it |
  | `invalid` | the line, arguments or values failed validation - see `reason=` |
  | `internal-error` | the firmware could not complete the request for a reason of its own |

- `reason=` - a stable token explaining `unavailable`, `blocked` or `invalid`.
  **The field is present exactly when there is a reason and absent otherwise**, so
  a successful record carries no `reason=`. Both adapters decide this the same way,
  by testing the reason itself rather than the status, which keeps an availability
  answer's reason intact on every path.
  The **Availability Reasons** are:

  | Reason | Meaning |
  |---|---|
  | `not-in-this-build` | the feature was built out of this image (operators see "Not included") |
  | `not-on-this-board` | this board's hardware cannot support it |
  | `component-disabled` | the owning Component Toggle is off |
  | `blocked-by-state` | estop, sleep, stationary or another state rule holds it |
  | `temporarily-unavailable` | busy right now; try again |
  | `part-not-assigned` | the droid knows this Part, but no Output on it drives the Part, so nothing moves (#301) |
  | `bearing-unknown` | the dome does not know where it points - a boot, an estop, Sleep Mode or (with a SyRen on the Sabertooth's wire) a lost radio forgot it - so go home and a bearing step do not move it until the builder says front is here (#445) |
  | `dome-not-calibrated` | the dome's full turn is not timed, or which way positive turns it is not set, so no turn can be planned and no bearing believed (#445) |
  | `module-cannot-mix` | the fitted sound module plays one sound at a time, so a sequence's Background Track does not play; the rest of the sequence runs (ADR 0054, #447) |
  | `not-on-console` | the operation is never on the Console - a file transfer, a Sequences editor step, a browser-only act, or the browser Console Adapter itself; `help` names the page that does it as `console_page`. Declared on the registry row, so `operations` lists it too (ADR 0037 Amendment 2026-10-06, #474) |

  `part-not-assigned` is the one that is a fact about the builder's wiring
  rather than about the image, the board or a toggle (`dome-not-calibrated` is
  the same kind of fact about their calibration). The body step type that
  names a Part now exists (#349), and the Sequence Coordinator reports this
  reason when a step names a Part no Servo Output on the droid claims - the step
  is inert and the sequence carries on. It is asked of the Servo Output table at
  execution, every time, which is the whole point of it: a step authored before
  its arm was wired starts working once an Output claims that Part, with nothing
  re-authored.

  Other reasons name the specific failure: `line-too-long`,
  `secret-not-settable`, `read-only` (the operation reads, but nothing in the
  firmware writes the value it names - section 4.2), `unknown-operation`,
  `unknown-argument`, `missing-argument`, `out-of-range`,
  `conflict` (the value is fine on its own and clashes with another one, sent
  or saved - speed presets that are not distinct, a range whose `lo` is above
  its `hi`; it names the argument that was sent and carries no `accepts`),
  `malformed-argument` (a quoted value's escaping/quoting/UTF-8 did not parse,
  or a bare word appeared where `key=value` was required - section 1.2/1.3),
  `not-executable` (an event), and during development only
  `executor-not-ready` (an operation whose executor is not yet wired; the
  count must be zero when the feature is complete).

- An Output is named by what the running board prints beside it (ADR 0033
  Amendment 2026-09-19), so a servo `target=` takes that word - `arm3` or
  `"ARM 3"` on the Artoo PCB, `gpio49` or `"GPIO 49"` on the FireBeetle 2, case
  and spaces set aside - or `both`. An Output on a PCA9685 expander is named
  by its address, `target=pca:3` (`pca:0`..`pca:15`, #444), since no board
  prints a word for it; `accepts`, `target_accepts` and Tab list the board's
  own words only. A word the board does not print is refused
  `out-of-range` with an `accepts` field listing the words it does take, and
  `help` lists them as `target_accepts`; Tab completes `target=` to them:

  ```text
  > servo.action.open target=aux1
  < id=1 type=begin operation=servo.action.open
  < id=1 type=field name=argument value=target
  < id=1 type=field name=accepts value=ARM1,ARM2,ARM3,ARM4,ARM5,both
  < id=1 type=end status=err outcome=invalid reason=out-of-range
  ```

  On the FireBeetle 2 the value is quoted, because its words carry a space:
  `accepts="GPIO 49,GPIO 50,GPIO 4,GPIO 5,GPIO 51,both"`.
- `not-in-this-build` and `not-on-this-board` are the same tokens the browser
  already uses for Feature Availability; the Console never invents a synonym.
- Availability is **re-checked at execution**, not cached from discovery.

### 3.4 Help file status

When a `help` command returns full help text from the LittleFS-backed help file,
all expected fields are populated. When the help file is unavailable or cannot
be read:

- If the help reader is not initialized (LittleFS unavailable, or native test
  without a mock reader), the `help_file_status` field is emitted with value
  `unavailable`, and the file-resident prose fields - `display_name`,
  `description` and `executor` - are omitted.
- If the help file exists and the reader is initialized but a seek or read
  operation fails (e.g., file truncated or stale offsets), the `help_file_status`
  field is emitted with value `unreadable`, and the same three prose fields are
  omitted.
- If a seek and a read both succeed but return a row belonging to a different
  operation, `help_file_status` is `unreadable` as well, and the three prose
  fields are omitted. This is the quiet half of "stale offsets": the offsets are
  compiled into the firmware image, the rows live in the filesystem image, and
  the two are flashed separately, so a firmware-only update can leave every
  offset after an inserted row addressing its neighbour. Nothing fails - the
  answer is simply another operation's prose. The first field of a row is the
  operation name, so the firmware compares it and reports the file rather than
  quoting text it cannot vouch for (#281).
- If the row does not arrive whole - it stops before the delimiter that closes
  the `executor` field, because it is longer than the firmware's read buffer or
  because the file ends mid-row - `help_file_status` is `unreadable` and the
  three prose fields are omitted. A field is parsed out of the row only once its
  closing delimiter is seen, so a row cut short does not truncate a field, it
  loses it: three real catalog rows returned `status=ok outcome=completed` with
  the `description` and `executor` simply missing (#282). The row length is a
  firmware bound, so this state says the answer is incomplete, never that the
  file is at fault.

What is withheld is only that prose. The fields the in-image catalog owns -
`type`, `available_on_board`, `available_in_build`, `requires_web_control`,
`read_only`, `console_excluded`, `console_page`, `aliases`, `params` - do not
come from the file and render regardless of its health (#219 D3).
`console_excluded` (`file-transfer`, `editor-only`, `browser-only` or
`console-itself`) and `console_page` (the page's name in the nav, quoted when
it has a space: `console_page="RC Control"`) are present only on an operation
that answers `not-on-console`.

This field is only present when help text could not be retrieved in full; a
successful help response contains no `help_file_status` field. This allows a
reader to distinguish "help not available" from "no help given" (which does not
occur on a normal path).

**A prose field that is present but shortened says so, separately.** The three
file-resident fields are copied into fixed buffers - 255 bytes for
`description`, 63 for `display_name` and `executor`. A row longer than its
buffer is not refused. The value is emitted
clamped, and a clamped field is followed by a `<name>_truncated` field with
value `true`: `description_truncated`, `display_name_truncated`,
`executor_truncated`. The marker is absent when nothing was cut, so a reader
tells a whole description from a shortened one without knowing any buffer size,
and an operator sees why a sentence stops mid-word.

This is not `help_file_status` and the two never mean the same thing.
`help_file_status` says the prose could not be retrieved and is **absent** from
the answer; `<name>_truncated` says the prose is **present** and shorter than
the row's. A response never carries both for the same field, because a field
that was not emitted cannot be clamped.

**Nor is it the browser adapter's envelope `"truncated"`, which is a different
scope with a different consequence.** The word now appears on this surface in
two senses, and a transcript shows both as `truncated=true`:

| | `<name>_truncated` (this section) | `"truncated": true` on the envelope |
|---|---|---|
| Scope | one prose **field**, clamped to its buffer | the **number of items** in the answer - the bounded sink skipped or refused some (`system.status.logs` on a near-full ring, #239/#240) |
| Where | a Console Record: `type=field name=description_truncated value=true` | a key on the JSON response body, beside `records` (`src/web/api_console.cpp`) |
| Adapter | both | browser only - serial has no envelope at all |
| Consequence | the answer is complete; only that field was clamped | `tools/console_client.py` reports `[ADAPTER-CAPPED]` and exits **4**: a bench sheet stops there |

Reading one as the other inverts what the run means, so it is worth being
explicit that **a machine reader cannot confuse them**: they live in different
structural places, and the client tests the envelope key by lookup
(`payload.get("truncated")`), never by matching text in a rendered line. A
`description_truncated` record has no path to that check. The overlap is in the
English, not in the parse - which is why neither name changes: both are shipped,
and a rename is a protocol break for a readability problem.

### 3.5 Token and field naming

- Every token the protocol *defines* - operation names, argument keys, record
  types, outcomes, reasons, meta-commands - is **kebab-case**.
- A `field` record's `name=` is the API's **JSON key verbatim** (`heapFree`,
  `sbusSignalLost`): field names are existing schema identifiers carried from
  the REST API, not protocol tokens, so a serial transcript and `/api/health`
  name the same thing the same way. Each query's field list is owned by the
  action registry (`fields:`), and the JSON builder, the registry and the
  record emitter are checked against each other.
- Booleans are `true` / `false`; numbers are plain decimal; strings that
  contain spaces, `=`, or quotes are double-quoted with the same escaping as
  input.

## 4. Configuration

- A `config` operation with no arguments **reads**; with arguments it
  **writes** through the same validation and apply path the web page uses, so
  range, type, enum and grouped rules are identical.
- Grouped settings are validated as one configuration: `wifi.config.settings`
  rejects a `mode=client` without a usable SSID as a whole, naming the failing
  field, exactly as the WiFi page does.
- A refused write answers in the shape a refused `target=` has (section 3.3):
  the argument the builder typed, never the field the firmware saves it under;
  the reason the validation gave; and `accepts=` with what the argument takes,
  where a range or a set of words applies. All three come from the refusal the
  shared validation returns as data, never from its sentence:

  ```text
  > drive.config.speed-limit value=9999
  < id=1 type=begin operation=drive.config.speed-limit
  < id=1 type=field name=argument value=value
  < id=1 type=field name=accepts value=0..600
  < id=1 type=end status=err outcome=invalid reason=out-of-range
  ```
- A write reports `applied`, `staged-until-reboot`, or an explicit persistence
  failure; a restart-required condition is reported, never assumed.
- A setting renamed in #504 still takes its old name as its own key until the
  next release (`enableDomeEsc=` on `system.config.enable_dome_esc`). A write
  that lands under the old name answers with the name it has now:

  ```text
  > system.config.enable_dome_esc enableDomeEsc=true
  < id=1 type=begin operation=system.config.enable_dome_esc
  < id=1 type=field name=renamed value=enableDomeRotation
  < id=1 type=end status=ok outcome=staged-until-reboot
  ```
- There is no raw key/value escape hatch into the settings store.

### 4.1 Secrets

Password writes are **excluded**. Every non-secret WiFi field is settable; a
password argument is rejected with `invalid reason=secret-not-settable`, `help`
marks the field as write-excluded, and passwords are entered through the WiFi
provisioning page. No read ever returns a secret value.

### 4.2 Read-only values

A few configuration rows **read but do not write**: the value is a real setting
the Console can report, and nothing on this interface sets it. A write is
rejected with `invalid reason=read-only`, and `help` reports `read_only=true`
for the operation; the entry's own description says where the value is set
instead.

`read-only` is not `executor-not-ready`, which promises wiring that has not
happened yet and must reach zero before a feature is complete, and it is not
`secret-not-settable`, which is a value deliberately withheld from this
transport (section 4.1). The distinction is stable: a row's answer here does
not change as the firmware is finished.

The fact belongs to the **operation**, and it comes from the action registry
(`read_only: true`) through the generated operation catalog - the same route a
parameter's write-exclusion takes. Neither adapter carries a list of
read-only operation names, so marking one more row is a registry edit, not a
code change.

## 5. Actions, safety and provenance

- Success for an action means **accepted or queued** - valid, permitted, and
  taken by the owning non-blocking queue. It does not mean the physical action
  finished; later logs do not retroactively change the result.
- Every existing safety rule applies unchanged: estop, stationary and sleep,
  component availability, queue limits, speed caps, input validation.
- **Non-RC Control** is the only consent gate, and it gates only what it gates
  today: a non-RC source commanding motion while the RC link is unhealthy. With
  the RC link healthy it also decides who drives the feet: on, a drive command
  moves them while the sticks are centered, and a moved stick takes over; off,
  the radio's next frame replaces it (`docs/failsafe.md`, "Who drives the
  feet"). It never gates queries, configuration, diagnostics or unrelated
  actions. The Console can turn it on or off like any other Commanded Mode.
- Commands carry their origin - serial console or web console - so logs and
  state can tell them from RC, REST forms, sequences and internal writes.
- Physical serial is a trusted local operator source: no unlock, no runtime
  enable, no dependency on the network being up.

## 6. Logs and events keep streaming

Firmware log lines and events continue in their existing formats, on both
surfaces, before, during and after a command. They are never held back while a
command is typed or executed, and there is no Console command that mutes them;
the ordinary log level is a configuration value like any other.

On serial, a log line arriving while a command is being typed clears the
visible input line, prints the log line whole, and redraws the prompt with the
buffered command. No line is ever interleaved inside another.

That last sentence is a property of how the redraw is sent, not a hope about
timing, and it now rests on two things. The clear, the line, the prompt and the
buffered command are composed into one sequence and handed to the port in a
**single write**; and the Console is the **only writer of the serial port**.
Firmware log lines are written once, to the controller's log ring - the same
ring `/api/logs` and `system.status.logs` read - and the Console takes them
from there. Nothing else in the controller writes this port.

That has two consequences you can see on the wire:

- **Log lines are ordered against Console Records**, to within one record or
  one poll of the Console's cadence - 10 ms when nothing is being typed, 1 ms
  while input is arriving (section 1.3). The Console empties the ring at each
  poll, before it starts a command, and between the records of a command's
  answer - so a log line emitted during a long listing appears between two of
  its records, not after the whole thing.
- **The way a log line is lost from the port is announced.** If the
  controller logs faster than the port can carry for long enough that the ring
  wraps, the Console prints one counted marker line before it carries on:

  ```
  [log] dropped=7
  ```

  It is the same `dropped=<n>` token a Console Record's closing line carries
  (section 3.3), and it means the same thing: exactly that many lines are
  missing at that point. The lines themselves are gone from the ring too, so
  `/api/logs` does not have them either. One loss is **not** covered by that
  marker, and section 7 is where it is described: a host that is attached but
  has stopped reading can make a single line miss its transmit-room wait, and
  that line is then absent from the port with nothing to mark it. `/api/logs`
  still has that one.

One thing serial no longer shows: a log line written by the Console itself
inside a command that crashes the controller before its next record stays in
the ring and is lost with the reboot. The command echo and everything up to
that point are already on the port, and the crash handler prints the fault,
the task and a backtrace on its own path.

## 7. Transport-safe text

- The record envelope - keys, record types, tokens, numbers, booleans - is
  printable ASCII. Quoted human-text values may carry UTF-8.
- Output escapes control and invalid bytes visibly and **never emits ANSI**
  inside a record.
- Editor-only cursor sequences (section 8) are distinct from records and are
  never part of a result.
- **Every line the serial sink writes ends CR LF** - Console Records, and the
  boot-time log lines that share the same framed writer - which is the
  terminator embedded-cli's interactive log path already uses. A Console
  session attaches in raw mode (section 8), and raw mode turns off the host
  kernel's NL->CR-NL translation: a bare LF would feed the line down without
  returning the carriage, so records would staircase down-right across the
  terminal while log lines on the same wire stayed at column 0. Every
  supported client treats the CR as line-terminator whitespace, so a
  transcript is unchanged by it. The browser adapter is unaffected: it builds
  a JSON response and has no line terminator on the wire at all.
- A serial line waits briefly for USB CDC transmit room before it is written,
  and is dropped whole (never split, never sent short) if that room never
  clears. This is **one write or none** - a line that starts on the wire always
  finishes on it - and it now covers both kinds of line the Console writes.
  Console Records were the first (ADR 0038); a log line arriving mid-entry is a
  whole redraw rather than just a line, and it reached the wire one byte per
  `Serial.write()` call until the line editor could render that redraw into a
  buffer, which is what made the same rule reachable for it. Since the Console
  became the only writer of the port, a drained log line also waits for room
  under the same bound as a record instead of being best-effort (ADR 0039
  supersedes ADR 0038's "log lines stay best-effort"). What a dropped line
  costs differs by kind: a record is counted on its request's closing line as
  `dropped=<n>`, while a log line that misses its wait is simply absent from
  the port - `/api/logs` still has it (section 6). The browser adapter is
  unaffected: it builds a JSON response and has no line terminator on the wire
  at all.

## 8. Serial terminal

- The serial adapter uses the embedded-cli line editor as shipped: Enter,
  Backspace/Delete, Tab, history Up/Down, Left/Right/Home/End, with
  editor-only VT100 cursor sequences.
- Pressing **Enter never autocompletes**: a typed prefix runs only if it is a
  complete name or alias.
- **Tab** completes operation names and argument keys from the catalog: one
  match completes fully; several extend to the longest common prefix; a
  further Tab lists the candidates and restores the line. Canonical lowercase
  spellings are inserted; known-but-unavailable operations complete too.
- The host must attach in **raw mode** so Tab and cursor bytes reach the
  controller unchanged (`pio device monitor --raw`, or picocom); a plain
  terminal can still submit complete lines, with imperfect in-line editing.
- Firmware echoes; host local echo should be off. The prompt is `> `.
- On connect, before the first prompt, the firmware prints a one-line ready
  banner naming the detach key: `Controller Console ready. Type 'help' for
  commands, Ctrl-C to leave.` The firmware states the convention; it never
  attempts to close a terminal it does not own, and there is no `quit`/`exit`
  operation. Bare `help` carries the same key as a `detach_key` field
  (section 2) - serial only, since the browser adapter has no detach
  convention and must not claim one.
- 115200 baud on both boards. Attach rules for each board (and the artoo-esp32
  reset-on-open caveat) are in `docs/troubleshooting.md`.

## 9. Browser

The Dashboard's Console command box sends the raw line to one endpoint and receives the
same records, rendered inline between the live log lines. History, Tab
completion and ambiguity listing behave as on serial; the browser additionally
keeps its own persistent session history.

## 10. What is not on this interface

- Uploading or downloading documents and images: sequence and RC-map documents,
  full configuration documents, firmware and filesystem images, coredumps. Each
  keeps its dedicated mechanism.
- Factory reset (not on the web either), a raw settings-store escape hatch, a
  console-specific log mute, a runtime enable toggle, or any operation the
  firmware does not already implement.

## 11. Measured, not chosen

Task stack size, exact input and output buffer sizes, and whether a bounded
output queue is needed are measurement outcomes recorded by the implementing
tickets, not values fixed by this page.
