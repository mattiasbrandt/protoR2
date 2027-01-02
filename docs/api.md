# REST API Reference

This document describes the currently exposed HTTP and SSE API in protoR2,
including request shape, accepted parameters, and observed response contracts.

Every route `src/web/web_seam_routes.cpp` registers is documented here or
listed under "Internal Routes". `/api/admission/trace` (`PA_ADMISSION_TRACE`),
`/api/profiler` (`PA_HEAP_PROFILE`) and the two `/api/profiler/trace` routes
(`PA_HEAP_TRACING`) exist only on builds that carry them.

## Table of Contents

- [Request/Response Conventions](#requestresponse-conventions)
- [Error Contract](#error-contract)
- [Identity](#identity)
- [Safety and Drive](#safety-and-drive)
- [Outputs](#outputs)
- [Audio and Mood](#audio-and-mood)
- [Learned Sequences](#learned-sequences)
- [Takes](#takes)
- [Configuration and RC](#configuration-and-rc)
- [Action Registry](#action-registry)
- [Controller Console](#controller-console)
- [Status and Validation](#status-and-validation)
- [System and OTA](#system-and-ota)
- [SSE Events](#sse-events)
- [Profiling (Build-Conditional)](#profiling-build-conditional)
- [Internal Routes](#internal-routes)

## Request/Response Conventions

- Most POST endpoints read body fields as form parameters, through the WebRequest seam's
  `req.param(name, buf, size)` (ADR 0021).
- Endpoints that support JSON body read `plain` request payload and parse JSON.
- Success payload is usually `{"ok":true}` unless the endpoint returns a full JSON object.
- Errors are returned as JSON with `ok:false` + `error` in most routes.
- Base URL examples below use `http://artoo.local`, the artoo-esp32 controller's
  default hostname. A FireBeetle 2 controller's default mDNS hostname is
  `firebeetle2` (`http://firebeetle2.local`) instead, so the two boards never
  contest the same name on one LAN (#242). Both defaults are overridden by the
  operator-set Droid Name when `mdnsUseName` is enabled — see Identity below.
- If mDNS is unavailable on your host network, use the current device IP from `GET /api/wifi` (`staIp`) or your network lease table.

## Error Contract

Error responses from the API handlers use a unified JSON shape:

```json
{"ok":false,"error":"<error-token>"}
```

Two routes answer `503` as `text/plain` instead, because a browser stream or
a plain-text reader is on the other end: `GET /api/events` ("event stream at
capacity", "event stream unavailable") and `GET /api/logs` ("log buffer
unavailable"). A request the admission layer refuses before any handler runs
gets no JSON either; see [page-load-recovery-architecture.md](page-load-recovery-architecture.md).

An error response may optionally include:
- `"hint"`: a string suggesting recovery action (e.g., `"POST /api/wake"`)
- `"field"`: the name of a request parameter that failed validation (e.g., `"speed"`)

The HTTP status code (4xx, 5xx) indicates the error class:
- `400` — invalid input (missing field, bad format, out of range)
- `409` — conflict with current state (e.g., drive blocked by estop)
- `423` — transient resource unavailable (e.g., sleeping, resource in use)
- `503` — service unavailable (queue full, hardware link down, config write window busy)
- `500` — server error

Example with hint and field:

```json
{"ok":false,"error":"missing password","hint":"POST /api/wifi to list networks","field":"password"}
```

### Refusals from a settings write

The settings writes - `POST /api/config`, `POST /api/wifi`,
`POST /api/audio/tracks`, `POST /api/audio/category-range`,
`POST /api/audio/mood-map`, `POST /api/audio` `action=volume` and
`POST /api/rc/map` - answer a refused value (`400`, or `404` where a
route says so) with three more keys beside `error`:

- `"field"`: the request field the refusal is about, by the name it was sent
  under - a form name, the form name of a field sent in the GET shape
  (`sbusTimeoutMs` for `rc.sbusTimeoutMs`), or `<address>.<key>` for a field of
  an Output row (`ledc:3.ledCount`). An audio value that travels under a
  generic parameter is named by the Setting it was for instead: the key a
  `track` or a category bound was sent for (`scream`, `snd_int_quiet`,
  `snd_cat_gen_lo`), and `volume` for `level`. Absent when no one field is to
  blame (a request that sent nothing usable).
- `"reason"`: why, always present. One of `out-of-range` (not a value this field
  takes), `missing-argument` (a field this write needs was not sent - `field`
  names the missing one), `conflict` (the value is fine on its own and clashes
  with another one, sent or saved), `malformed-argument` (a JSON body that did
  not parse) or `not-in-this-build` (the fitted sound module has no catalog to
  bind into). The tokens are the Controller Console's (docs/console-protocol.md
  section 3.3).
- `"accepts"`: what `field` would have taken, where a range or a set of words
  applies: `0..600` for a number, the words comma-separated otherwise
  (`none,soft,overshoot`). Absent where none does, and always absent on a
  `conflict`.

`error` stays the sentence it has always been. A client reads the three keys
for what was wrong and never parses the sentence for them. `POST /api/servo`'s
width (`positionUs`) is refused the same way, and so is a refused Part move on
`POST /api/config`, which answers `409`.

**The words table is the only place a field reaches a screen.** `field` is the
droid's own name for a Setting and never shown: `data/web_api.js` words every
refusal from `field`, `reason` and `accepts` through its one table of Settings -
`SETTING_WORDS` by form name or GET path, `ROW_SETTING_WORDS` by row key - so a
page says "Maximum speed limit must be 0 to 600" and never `speedLimitMax`. Each Setting
is declared once in the firmware (`src/config_settings.cpp`, ADR 0068 amended
2026-09-26), and `make check-setting-words` (run by `make check-action-drift`)
fails when a declared Setting has no words there. No page keeps its own copy of
a Setting's range: what the builder typed is sent, and the droid rules on it.

```json
{"ok":false,"error":"speedLimitMax must be 0..600","field":"speedLimitMax","reason":"out-of-range","accepts":"0..600"}
{"ok":false,"error":"speed presets must be distinct values","field":"speedPresetSlow","reason":"conflict"}
```

### Unknown routes

A request that matches no endpoint and no static file gets the same shape, with
`content-type: application/json`:

```
GET /api/nonexistent-route
  ->  404   {"ok":false,"error":"not found"}
```

This holds for any method and any path, not only `/api/*`, so a client never has
to parse a non-JSON body to find out an endpoint is gone. Files that exist are
served normally; only requests that had no answer either way reach this reply.

### A body that arrived short

A request to any `/api/` route whose body ends before its `Content-Length` is
refused before the route runs, so nothing in it is applied (#604). The
connection is closed after the answer:

```
POST /api/config   (Content-Length: 50, 8 bytes sent, then the sender closed)
  ->  400   {"ok":false,"error":"The request arrived incomplete. Send it again."}
```

`POST /api/estop` and `POST /api/seq/stop` are exempt: they read no body and
only stop something, so a cut one still stops.

The upload routes (`POST /api/take/file`, `POST /upload/firmware`,
`POST /upload/filesystem`) stream their body in chunks and are not under this
check. A short upload body stops the upload before its finishing step runs,
and the answer is a plain-text `500` from the HTTP library, not this JSON.

## Identity

### GET /api/identity

Returns the droid's cosmetic name, mDNS hostname preference, canonical Board
Variant id, how many Learned Sequences it lets a builder save, the complete
compile-time Feature Availability manifest, and the Board Lanes this image
routes each signal over.

- Success: `200` JSON with:
  - `droidName` and `mdnsUseName`
  - `board`: `artoo_esp32` or `firebeetle2`
  - `learned_sequence_cap`: how many Learned Sequences this droid lets a
    builder save - `5` on `artoo_esp32`, `10` on `firebeetle2` (ADR 0065,
    amended 2026-09-25). It is a board fact the droid reports so no page keeps
    a copy of it: the Sequences page reads it here, from the payload the shell
    already fetches once per page. It is the number that refuses a new save
    (`POST /api/seq`), not a bound on what `GET /api/seq/list` returns: a droid
    a firmware-only update left holding more than its cap lists and plays every
    one it holds
  - `learned_sequence_max_bytes`: the largest Learned Sequence file this droid
    saves, in bytes - `12288` on `artoo_esp32`, `24576` on `firebeetle2`
    (`PA_SEQ_FILE_MAX_KB`, `include/seq_store_util.h`). It is the byte count
    `POST /api/seq` refuses a body above, and the Sequences editor's Rehearsal
    measures a sequence's size against it rather than keeping a copy (#439)
  - `board_capabilities`: an object containing every `PA_CAP_*` declaration
    from `include/board_capabilities.inc`, with boolean values
  - `board_lanes`: an object containing every Board Lane from
    `include/board_lanes.inc`, keyed by signal, each carrying the `uart`
    controller index and the `tx` / `rx` GPIO numbers this board routes it
    over. A capability says what the board can be wired for; a lane says where
    it is routed, so a wiring sheet is generated from the running firmware
    rather than from a page that keeps its own copy of one board's pin numbers.
    The `audio` lane shares its controller with `protor2link` wherever
    `PA_CAP_DEDICATED_AUDIO_UART` is false, and on such a board only its RX
    rides that controller - read the lane and the capability together.
    A lane whose wire contract is the lane's own also carries `baud` and
    `protocol` (`include/board_lane_wire.h`): today only `protor2link`, at
    `9600` and `"marcduino"`. `drive` and `audio` carry neither, because their contract is the
    fitted Component Member's.
  - `build_flags`: an object containing every Build Feature Flag from
    `include/build_flags.inc`, with boolean values
- Errors: `500` on response build overflow

#### Example request

```bash
curl -s http://artoo.local/api/identity
```

#### Example response

```json
{"droidName":"artoo","mdnsUseName":true,"board":"artoo_esp32","learned_sequence_cap":5,"learned_sequence_max_bytes":12288,"board_capabilities":{"PA_CAP_NATIVE_WIFI":true,"PA_CAP_HOSTED_WIFI":false,"PA_CAP_DRIVE_BACKEND_HOVERBOARD":true,"PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC":false,"PA_CAP_DRIVE_BACKEND_SABERTOOTH":true,"PA_CAP_FOOT_KILL_LINE":false,"PA_CAP_DEDICATED_AUDIO_UART":false},"board_lanes":{"drive":{"uart":1,"tx":16,"rx":17},"audio":{"uart":2,"tx":26,"rx":35},"protor2link":{"uart":2,"tx":33,"rx":34,"baud":9600,"protocol":"marcduino"}},"build_flags":{"PA_HEAP_PROFILE":false,"PA_HEAP_TRACING":false,"PA_ADMISSION_TRACE":false}}
```

### POST /api/identity

Persists a new cosmetic droid name and/or mDNS hostname preference.

- Body fields:
  - `droidName`: required; must be 1–32 lowercase letters, numbers, or hyphens (no spaces)
  - `mdnsUseName`: optional; `true`, `false`, `0`, or `1`. Omitted means
    `false`: the stored preference is overwritten either way, so send it on
    every write that should keep the name as the hostname
- Success: `200` JSON with the updated identity and the same `board`,
  `learned_sequence_cap`, `learned_sequence_max_bytes`, `board_capabilities`,
  `board_lanes`, and `build_flags` fields as GET
- Errors:
  - `400` `{"ok":false,"error":"droidName is required"}`
  - `400` `{"ok":false,"error":"droidName must be 1..32 lowercase letters, numbers, or hyphens; spaces are not allowed"}`
  - `400` `{"ok":false,"error":"mdnsUseName must be true/false or 1/0"}`
  - `500` `{"ok":false,"error":"failed to persist identity"}`
  - `503` `{"ok":false,"error":"config write busy"}` when another config writer held the config write window for over a second; nothing was applied

#### Example request

```bash
curl -s -X POST http://artoo.local/api/identity \
  -d 'droidName=r2d2&mdnsUseName=true'
```

#### Example response

```json
{"droidName":"r2d2","mdnsUseName":true,"board":"artoo_esp32","learned_sequence_cap":5,"learned_sequence_max_bytes":12288,"board_capabilities":{"PA_CAP_NATIVE_WIFI":true,"PA_CAP_HOSTED_WIFI":false,"PA_CAP_DRIVE_BACKEND_HOVERBOARD":true,"PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC":false,"PA_CAP_DRIVE_BACKEND_SABERTOOTH":true,"PA_CAP_FOOT_KILL_LINE":false,"PA_CAP_DEDICATED_AUDIO_UART":false},"board_lanes":{"drive":{"uart":1,"tx":16,"rx":17},"audio":{"uart":2,"tx":26,"rx":35},"protor2link":{"uart":2,"tx":33,"rx":34,"baud":9600,"protocol":"marcduino"}},"build_flags":{"PA_HEAP_PROFILE":false,"PA_HEAP_TRACING":false,"PA_ADMISSION_TRACE":false}}
```

### GET /api/identity/components

Returns the Component Registry: every hardware product the project intends to
support, in its category, together with what this image can actually drive.
The controller is the source of the lineup - a browser copy is only a fallback,
because firmware and web assets are uploaded separately and a controller can
report a part its own web assets have never heard of.

Separate from `GET /api/identity` because that payload is bounded at 640 B and
this one runs to roughly 5.5 KB; it is sent chunked.

- Success: `200` JSON with:
  - `categories`: one entry per Component Family, each carrying
    - `id`, `name`: the stable token and the operator-visible category name
    - `selectable`: how many of its members this image can drive
    - `member_key`: the setting that names which member is fitted, or `null`
      where the family has no member setting on this image. Always present,
      whatever `selectable` says. A family has a member setting only where this
      image can drive more than one of its members: the Foot Drive has one on
      both boards, where the Sabertooth 2x32 (and on `firebeetle2` the Flipsky
      Mini V6 MK5) is built beside the hoverboard.
    - `active_member`: the member in use, or `null` where the family has no
      member setting or none is fitted. For Sound and the Body servo
      controller it is the member the controller has been running since its
      last boot: a member change is staged at reboot, so it can differ from
      the saved choice `GET /api/config` reports under
      `components.audio.member` or `components.bodyServo.member`. The Foot
      Drive's, where it has a member setting, is the one DriveTask has run
      since the last boot (`components.footDrive.member`). Dome Rotation's is
      the product the Dome Rotation task has run since the last boot
      (`components.domeRotation.member`), whichever way it is wired. For the Radio
      Controller there is no boot latch, and it is the saved choice.
  - `parts`: one entry per product, each carrying
    - `id`, `name`: the stable token and the operator-visible product name
    - `value`: the stable numeric id a member setting stores
    - `category`: the `categories` id it belongs to
    - `protocol`: the Component Protocol token firmware speaks to it. Several
      products share one token where one driver serves them all.
    - `status`: `supported` (implemented and drivable) or `roadmap` (planned,
      not built). A project fact.
    - `confirmed_on_droid`: `true` where the product has run on a real droid,
      `false` where it is built and drivable but has not yet. A project fact
      about a `supported` part, not a third status: a `roadmap` part is always
      `false`. Firmware older than this field omits it, and a browser reads a
      part without it as not confirmed.
    - `capabilities`: what this product can be asked, as its family's own
      bitmask. `0` where the family has no vocabulary yet. Sound's bits are
      the `AUDIO_CAP_*` words (`include/audio_driver.h`); the Foot Drive's are
      `DRIVE_CAP_*` (`include/drive_capabilities.h`), where `1` says the Foot
      Drive reports readings back.
    - `included`: whether this image carries a driver for it. A controller
      fact, not a project one: a `supported` part can read `false`.
    - `board_capability`: the `PA_CAP_*` gate it requires, or `null` for a part
      that needs none.

#### Example request

```bash
curl -s http://artoo.local/api/identity/components
```

#### Example response

Abridged - the real payload carries all 7 categories and all 22 parts. Every
line below is verbatim from an `artoo_esp32` build.

```json
{"categories":[
  {"id":"body_controller","name":"Body Controller","selectable":1,"member_key":null,"active_member":null},
  {"id":"sound","name":"Sound","selectable":3,"member_key":"snd_member","active_member":"dy_sv5w"}
],"parts":[
  {"id":"hoverboard","value":15,"name":"Hoverboard, hacked firmware","category":"foot_drive","protocol":"hoverboard_gen2_uart","status":"supported","confirmed_on_droid":false,"capabilities":1,"included":true,"board_capability":"PA_CAP_DRIVE_BACKEND_HOVERBOARD"},
  {"id":"chirp","value":20,"name":"CHIRP Audio Trigger","category":"sound","protocol":"chirp_ascii_uart","status":"supported","confirmed_on_droid":true,"capabilities":127,"included":true,"board_capability":null},
  {"id":"dfplayer_mini","value":21,"name":"DFPlayer Mini","category":"sound","protocol":"dfplayer_serial","status":"roadmap","confirmed_on_droid":false,"capabilities":0,"included":false,"board_capability":null}
]}
```

## Safety and Drive

### POST /api/estop

Latches emergency stop.

- Body: none
- Success: `200` `{"ok":true}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/estop
```

#### Example response

```json
{"ok":true}
```

### POST /api/estop/clear

Clears latched emergency stop.

- Body: none
- Success: `200` `{"ok":true}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/estop/clear
```

#### Example response

```json
{"ok":true}
```

### POST /api/web-control/enable

Enables explicit web control mode. With it on, a browser drive command moves
the feet while the radio's sticks are centered, and a moved stick takes over at
once ([docs/failsafe.md](failsafe.md), "Who drives the feet").

- Body: none
- Success: `200` `{"ok":true}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/web-control/enable
```

#### Example response

```json
{"ok":true}
```

### POST /api/web-control/disable

Disables explicit web control mode and pushes a commanded stop: a browser drive
command that stops the feet at once, as `stop=true` on `POST /api/drive` does.
A radio stick that is moved keeps driving.

- Body: none
- Success: `200` `{"ok":true}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/web-control/disable
```

#### Example response

```json
{"ok":true}
```

### POST /api/mode

Sets operation mode.

- Body fields:
- `mode`: `stationary` or `driving`
- Success: `200` `{"ok":true}`
- Errors:
- `400` `{"ok":false,"error":"missing mode parameter"}`
- `400` `{"ok":false,"error":"invalid mode - use 'stationary' or 'driving'"}`
- `500` `{"ok":false,"error":"mode applied but NVS save failed"}`
  (also the answer when another config writer held the config write window for over a second: the mode is applied, the save waits for the next write)

The `500` means the droid IS in the requested mode now, and only the store
missed: it comes back up in the previous mode after a reboot. The mode is not
rolled back, because rolling it back could re-enable drive nobody asked for.

#### Example request

```bash
curl -s -X POST http://artoo.local/api/mode \
  -d 'mode=stationary'
```

#### Example response

```json
{"ok":true}
```

### POST /api/drive/speed-preset

Applies persisted speed preset.

- Body fields:
- `preset`: `slow`, `normal`, `turbo`
- Success: `200` JSON with active preset + `speedLimitMax`
- Errors:
- `400` `{"ok":false,"error":"missing preset"}`
- `400` `{"ok":false,"error":"invalid preset - use slow, normal, or turbo"}`
- `500` `{"ok":false,"error":"failed to persist speed preset"}`
  (also the answer when another config writer held the config write window for over a second; the preset was not changed)
- `500` `{"ok":false,"error":"speed preset response overflow"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/drive/speed-preset \
  -d 'preset=turbo'
```

#### Example response

```json
{"ok":true,"preset":"turbo","speedLimitMax":600}
```

### POST /api/drive

Sends browser drive command.

- Body fields:
- `speed`: integer
- `steer`: integer
- `stop` (optional): `true`/`1` or `false`/`0`. `true` makes this a commanded
  stop, one the droid applies at once and never eases to: speed and steer
  are zero whatever the request carries. A moved radio stick still drives.
  Absent or `false` is an ordinary command, and an ordinary zero is a stick
  let go. `speed` and `steer` stay required with `stop`, so send both as
  `0`: firmware without the field ignores it and still stops
- Behavior:
- clamps both values to `[-cfg_speedLimitMax, +cfg_speedLimitMax]`
- blocked when `estop`, `stationary`, or SBUS unhealthy without web-control
  enable, a stop included
- with a radio live, a command drives the feet while its sticks are centered and
  web control is on, and a moved stick wins at once. Moving a stick ends the
  last command: only one sent after the stick last moved counts. With web
  control off, a command holds the feet only until the radio's next frame. A
  commanded stop holds over centered sticks either way. The rules are in
  [docs/failsafe.md](failsafe.md), "Who drives the feet"
- Success: `200` `{"ok":true}`
- Errors:
- `400` `{"ok":false,"error":"missing speed or steer"}`
- `400` `{"ok":false,"error":"speed and steer must be integers"}`
- `400` `{"ok":false,"error":"stop must be true or false"}`
- `409` `{"ok":false,"error":"drive blocked by safety state"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/drive \
  -d 'speed=260&steer=0'
```

A commanded stop:

```bash
curl -s -X POST http://artoo.local/api/drive \
  -d 'speed=0&steer=0&stop=true'
```

#### Example response

```json
{"ok":true}
```

### POST /api/dome

Queues a Dome Rotation speed command. It goes through the same speed limit as
every other turn. Not gated by web control, as `POST /api/dome/home` is not.
While the estop is latched the command is accepted and then discarded, so it
never runs once the estop clears.

- Body fields:
- `speed`: float in `-1.0..1.0`
- `durationMs` (optional): integer in `0..30000`. Above `0` the turn holds
  that long and then stops by itself; it is never refreshed. Absent or `0`:
  an untimed turn, which stops 0.5 s after the last command unless the
  sender repeats it. The Dome page's calibration helper sends its holds this
  way (#504)
- Success: `200` `{"ok":true}`
- Errors:
- `400` `{"ok":false,"error":"missing speed"}`
- `400` `{"ok":false,"error":"speed must be a float in range -1.0..1.0"}`
- `400` `{"ok":false,"error":"durationMs must be an integer in range 0..30000"}`
- `423` `{"ok":false,"error":"sleeping","hint":"POST /api/wake"}`
- `409` `{"ok":false,"error":"dome output is disabled"}` -- the Dome ESC is off for this boot. A switch saved since takes effect at the restart, in both directions
- `503` `{"ok":false,"error":"dome command queue full"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/dome \
  -d 'speed=0.5'
curl -s -X POST http://artoo.local/api/dome \
  -d 'speed=1.0&durationMs=30000'
```

#### Example response

```json
{"ok":true}
```

### POST /api/dome/front

Front is here: the builder has turned the dome to face the droid's front, by
hand or by stick, and says so. The Dome Bearing is believed again, at `0`, and
moves with every turn the droid commands from then on (ADR 0051, #445). Moves
nothing.

- Body: none
- Success: `200` `{"ok":true}`
- Errors, each with its one clause in `error`:
- `409` `Estop latched. Clear it first.`
- `409` `No radio contact, so the dome holds.` - on FireBeetle 2 with
  the SyRen 10 bound sharing the Sabertooth's wire, while lost radio contact
  holds the dome as the estop does (#602, #603). A SyRen 10 on the dome pin is
  not held (#607)
- `423` `The droid is asleep. Wake it first.`, `"hint":"POST /api/wake"`
- `409` `Dome ESC is switched off in Configuration.`
- `409` `Time the dome's full turn first.` - the full-turn time, its speed or
  which way positive turns is not set, so no turn could be followed
- `503` `dome command queue full`

### POST /api/dome/home

Go home: turn the dome the short way to where it believes front is, at the
speed its full turn was timed at, and stop on time (#445). The end-of-show act,
not the recovery one - while where the dome points is unknown it does not move
the dome.

- Body: none
- Success: `200` `{"ok":true}` - queued; the turn's progress is `domeBearingDeg`
  on the status stream
- Errors: as `POST /api/dome/front`, and
- `409` `Where the dome points is unknown. Turn it to front and press Front is here.`

### POST /api/dome/cmd

Sends a raw dome command or a factory sequence (DM:* name).

The command is routed based on its prefix:
- Starts with `DM:` — queued as a Learned Sequence or factory sequence (same as `POST /api/seq/test`)
- Otherwise - queued as a raw command to protoR2link

- Body fields:
- `cmd`: required; raw string or `DM:*` factory sequence name; max 127 characters, and a raw
  string for the dome at most 63 (the dome TX queue carries no longer a line whole)
- Success: `200` `{"ok":true}`
- Errors:
- `400` `{"ok":false,"error":"missing cmd parameter"}`
- `400` `{"ok":false,"error":"cmd too long (max 127)"}`
- `400` `{"ok":false,"error":"cmd too long (max 63)"}` -- a raw line for the dome
- `400` `{"ok":false,"error":"cmd is a protoR2link line or holds a control character"}` --
  a line headed `#PAID`, `#PAWF` or `#PAHB`, which only the body's own link task sends, a
  line with a CR, LF or other control character inside it, or a line whose first byte is not
  printable ASCII (the dome drops such bytes before a line starts, and would see the head
  behind them). Nothing is sent. The same lines are
  refused everywhere else a line reaches the dome queue: the Console and
  `POST /api/manual-command` refuse it as an unsupported command, and a sequence step or RC
  action carrying one sends nothing
- `409` with the reason, the answer `POST /api/seq/test` gives, when `cmd` names a Learned or
  factory sequence while the estop is latched or the droid is asleep
- `503` `{"ok":false,"error":"sequence queue full"}` (when `cmd` starts with `DM:`)
- `503` `{"ok":false,"error":"dome TX queue full or link not ready"}` (raw command)

#### Example request (factory sequence)

```bash
curl -s -X POST http://artoo.local/api/dome/cmd \
  -d 'cmd=DM:ROCKMARCH'
```

#### Example response

```json
{"ok":true}
```

#### Example request (raw dome command)

```bash
curl -s -X POST http://artoo.local/api/dome/cmd \
  -d 'cmd=$87'
```

#### Example response

```json
{"ok":true}
```

### POST /api/dome/wifi-share

Sends the WiFi name and password of the network the body is on to the Dome Controller, once,
so the dome joins the body's network (ADR 0072 point 13). In WiFi Client Mode that is the
body's station network; in Standalone AP Mode, the network the body hosts. The body sends it
only over the slip ring, as the `#PAWF` lines, and the dome answers `#APWF,ok` once it has
stored the settings or `#APWF,bad` when it dropped them. `dome_link.wifiShare` in
`GET /api/status` shows the outcome. The Console's `dome.action.share-wifi` is the same press,
refused for the same reasons. The body never shares by itself, and no answer, status or log
carries the name or the password.

- Body fields: none
- Success: `200` `{"ok":true}`: the link task sends the share on its next passes
- Errors, each `409`, and nothing sent, asked in this order:
- `{"ok":false,"error":"needs the slip ring"}` -- protoR2link is on WiFi
- `{"ok":false,"error":"the Dome Controller does not take a WiFi share"}` -- on the slip
  ring, no protoR2astropixels dome has been heard there for 5 s: the dome runs another
  firmware, is quiet, or has been heard only by WiFi
- `{"ok":false,"error":"the body is on no WiFi network of its own"}` -- the body is not
  provisioned, or is in network recovery
- `{"ok":false,"error":"a WiFi share is being sent"}`

### GET /api/dome/layout

Fetches cached dome layout JSON from WiFi transport.

The controller makes no HTTPS connections. protoR2link's WiFi (fallback)
transport and OTA both use plain `http://` on the local network, and the
firmware is built without an HTTPS client, so an `https://` peer address
will not connect.

The layout is cached by the protoR2link task. This endpoint streams the cached bytes from a chunked response, so no per-request buffer allocation is needed.

If transport is not WiFi, returns `503` and does nothing else. If the cache
is empty, returns `503` and sets a flag for the background task to fetch on
the next loop.

- Success: `200` chunked JSON with layout structure
- Errors:
- `503` `{"ok":false,"error":"dome layout unavailable (not WiFi)"}`
- `503` `{"ok":false,"error":"dome layout unavailable","retry":true}` (cache miss)

Response includes an `X-Dome-Layout-Age-Ms` header with the age of the cached layout in milliseconds.

#### Example request

```bash
curl -s http://artoo.local/api/dome/layout
```

#### Example response (abridged)

```json
{"servos":[{"channel":0,"id":"arm1","type":"gripper"}],"geometry":{}}
```

## Outputs

### POST /api/servo

Queues servo command.

- Body fields:
- `arm`: the Output, named by **what the running board prints beside its pin**
  (ADR 0033 Amendment 2026-09-19), or `both`. On the Artoo PCB that is `ARM1`
  .. `ARM5`; on the FireBeetle 2 it is `GPIO 49`, `GPIO 50`, `GPIO 4`, `GPIO 5`
  and `GPIO 51`. The word is matched without regard to case or spaces, so
  `arm3`, `ARM 3` and `ARM3` are the same Output, and so are `gpio49` and
  `GPIO 49`. `GET /api/config` (`components.<id>.label`) and
  `GET /api/servo/outputs` (`name`) report the running board's words. The old
  protoR2-wide words `aux1`..`aux3` are not taken on any board, and on the
  FireBeetle 2 neither are `arm1`/`arm2`: there is no alias. `both` is the
  first two Outputs together (`ARM1` and `ARM2`, or `GPIO 49` and `GPIO 50`).
  An Output on a PCA9685 expander (#444) is named by its address, `pca:0` ..
  `pca:15` - the channel number the expander board prints, counted from 0 -
  since no board prints a word for it. A board Output's own address (`ledc:3`)
  is not a second name for it and is refused.
- `action`: `open|close|stop|position|nudge|travel|hold|release`
- `positionUs`: required when `action=position` or `action=hold`; range `500..2500`
- `action=nudge` (Find by Moving, ADR 0050): a small twitch about wherever
  the output is right now — up 100 µs, down 100 µs, and back to where it
  started — so a builder can watch which part moves. It carries no width:
  the controller computes the pair from the width on the pin, keeps both
  sides inside the cautious 1000–2000 µs band by shifting the pair inward,
  and runs the whole out-and-back itself, so the output returns even if the
  browser that asked has gone. Each side rests about 0.6 s. An output sitting
  outside that band is not nudged, and an estop ends a nudge where it is.
  `arm=both` is refused. `GET /api/servo/outputs`'s `nudgesDone` says when a
  nudge has ended.
  A nudge may name a **free** output - no Part on it, nothing on its wire that
  is a light's, and nothing driving it since the droid started (#411). A Find
  by Moving run is how a free output is found, so the controller takes it for
  the run: it puts the output's recorded centre on the pin, moved into
  1100–1900 µs where it sits outside that (the part of the band a nudge can be
  symmetric about; a first width on a servo nobody has driven, so a jump),
  nudges about it, and lets it go again with no pulse - by `action=release`,
  by any estop or Sleep Mode, or on its own a few seconds after nudges for it
  stop arriving, and in any case within ten minutes of taking it (the
  calibration dial's two bounds, ADR 0064). The page cannot extend either. A
  run holds **one** output: a nudge on the next free output lets go of the one
  before first. A Part or a Light Type saved onto the output a run holds lets
  it go within a frame, and a nudge on it is then refused. Nothing is saved:
  the output's wired tick still follows its Parts, and while the run holds it
  `held` stays `false`, which is the dial's.
- `action=travel` (a body view's press, ADR 0063): run the Part on this
  output through its recorded travel and back — out to the end recorded as
  **open**, across to the end recorded as **close**, and back to the width the
  output started from. It carries no width: the two ends come off the output's
  own row, so nothing sent here can name a position. The controller runs the
  whole out-and-back itself and rests about 0.6 s at each end, so the part
  comes back even if the browser that asked has gone. Refused, with nothing
  moved, on an output with no pulse on it, on one no row describes, and on one
  whose `calibrated` is false — an unmeasured row's two ends are whatever it
  was stored with, so travelling to them would be a move of hundreds of
  microseconds on a linkage nobody has measured. `arm=both` is refused: a press
  is about one part. Nothing counts it — `nudgesDone` is a Find by Moving run's
  clock and a travel is nobody's, so a travel leaves it alone.
- `action=hold` (the calibration dial, ADR 0064): drive the output to
  `positionUs` and **keep driving it there**, so you can look at the part and
  listen to the servo while it is still being held. An ordinary move lets go
  once it arrives; this one does not. The controller bounds the hold in two
  ways and a request can extend neither: it lets go about **3 s** after hold
  commands stop arriving, and **10 minutes** after the first one however many
  keep arriving. Either way the output goes limp where it is and
  `GET /api/servo/outputs` reports `limp` as `expiry` or `ceiling`. A plain
  hold is a **press**: it takes the output when no hold stands, which restarts
  both bounds, and otherwise refreshes the one that does. `arm=both` is
  refused — a dial stands on one output.
- `refresh=1` (with `action=hold` only): a refresh, not a press. Send one a
  second to keep a hold alive, and for every move of the dial. The controller
  honours it only while the hold still stands; once a bound, the estop or
  pulses off has let go it moves nothing and takes nothing, and still answers
  `200` (the request was queued; `held` on `GET /api/servo/outputs` says
  whether a hold stands). Only a plain hold takes the output back. Any other
  value, or `refresh` on another action, is refused.
- `action=release` (pulses off, ADR 0043): take the pulse off the output. It
  goes limp **exactly where it is** — nothing is driven to a position first, so
  where the part ends up is whatever gravity and friction decide. It carries no
  `positionUs`. This is how a calibration hold ends, and it is also what the
  estop and Sleep Mode now do to every enabled output at once. A released
  output stays limp until something commands it again, and that first move is a
  jump rather than a ramp, because the controller no longer knows where the
  part is. `arm=both` releases the first two Outputs only.
- Success: `200` `{"ok":true}`
- Errors:
- `400` `{"ok":false,"error":"Missing arm or action parameter"}`
- `400` a word that is not one of the running board's labels, naming the words
  it does take. On the Artoo PCB:
  `{"ok":false,"error":"No output called aux1 on this board. Use ARM1, ARM2, ARM3, ARM4, ARM5, or both"}`;
  on the FireBeetle 2:
  `{"ok":false,"error":"No output called arm1 on this board. Use GPIO 49, GPIO 50, GPIO 4, GPIO 5, GPIO 51, or both"}`
- `400` `{"ok":false,"error":"Invalid action. Use: open, close, stop, position, nudge, travel, hold, or release"}`
- `400` `{"ok":false,"error":"A nudge moves one output. Use ARM1, ARM2, ARM3, ARM4, ARM5"}` (the running board's words; the same sentence names `hold` and `travel`)
- `400` missing/invalid `positionUs`, with `field`, `reason` and `accepts` (`500..2500`) as in "Refusals from a settings write"
- `400` `{"ok":false,"error":"refresh=1 is for a hold only"}`
- `409` the droid has not used the Output since it started, whatever the action
  (pulses off included; for `both`, either of the two) - except a nudge on a
  free output, which a Find by Moving run takes (`action=nudge`), and a release
  on a free output or one a run holds. A release is the run's Stop, and it is
  taken even before the controller has taken the output, because the nudge
  that takes it may still be queued ahead of it: the two land in order, so the
  release wins. A release on an output a Part is on and no run holds is refused
  like any other. The wired ticks are read
  once at start (ADR 0027), so an Output ticked since has nothing behind it until
  a restart. The sentence says what would let it be used:
  `{"ok":false,"error":"Restart the droid to use ARM2."}` when it is ticked now,
  `"ARM2 has no Part on it. Put one on it on Wiring."` when it is not, and
  `"ARM3 carries a light, not a servo."` when its wire carries a light. An
  expander's Output says first what keeps the expander from driving it:
  `"pca:3 is on the PCA9685. Choose it as the body servo controller to use it."`
  when the board's GPIO is the only body servo controller running, and
  `"pca:3 is unreachable - the PCA9685 is not answering."` when it was chosen
  and did not answer at start or has stopped answering since; past those it
  reads like a board Output, by whether a Part is on it.
  `GET /api/servo/outputs` `driven` says the same thing ahead of time. The
  Controller Console's `servo.action.*` rows refuse the same Outputs with
  `unavailable` / `component-disabled`, and the same sentence as `detail`.
- `503` `{"ok":false,"error":"Servo command queue full"}`

#### Example request (open, Artoo PCB)

```bash
curl -s -X POST http://artoo.local/api/servo \
  -d 'arm=ARM3&action=open'
```

#### Example request (open, FireBeetle 2 - the label's space is sent encoded)

```bash
curl -s -X POST http://artoo.local/api/servo \
  --data-urlencode 'arm=GPIO 49' -d 'action=open'
```

#### Example response

```json
{"ok":true}
```

#### Example request (position)

```bash
curl -s -X POST http://artoo.local/api/servo \
  -d 'arm=ARM3&action=position&positionUs=1600'
```

#### Example response

```json
{"ok":true}
```

### POST /api/servo/centre

Puts every Servo Output back to the centre position recorded on its own row —
one press, and the controller paces the sweep itself.

- Body fields: **none**. The sweep covers every output there is, so there is no
  target to name, and how it is paced is not a request's to say: the controller
  expands the one request into one output at a time and holds at least the
  Cadence Floor between them (the stored `servo.cadenceFloorMs` in
  `GET /api/config`, **450 ms** unless a builder has set another), so a whole
  body going back at once cannot brown out the shared servo rail. An output whose row takes longer than that to travel holds the
  next one off until it has finished.
- Each output goes to **its own recorded centre** (`centreUs` in
  `GET /api/servo/outputs`), which is a position a builder sets with Set CENTER
  and is not the middle of its two ends — and not the fixed 1500 µs
  `action=stop` on `POST /api/servo` drives one output to.
- A row recorded as an LED strip is skipped: a light has no centre to go back to.
- An output nothing drives since the droid started - wired after boot, not
  wired at all, or on a driver this build does not carry - is skipped too, at
  no cost to the pace, and the answer names it in `skipped` (`driven` on
  `GET /api/servo/outputs` says the same beforehand). The wired ticks are read
  once at start (ADR 0027), so a restart is what brings one into the sweep.
- Any estop, Sleep Mode, a running sequence starting, or `POST /api/seq/stop`
  ends the sweep where it has got to. Outputs already sent stay where they were
  sent; nothing is driven anywhere as the sweep ends. An estop also releases
  every output on its own edge, so the parts go limp rather than holding.
- Pressing again while a sweep is in flight restarts it rather than running a
  second one alongside.
- The controller refuses to start one under a latched estop or in Sleep Mode.
  The request is still answered `200`; the refusal is in the controller log,
  the same way an ordinary servo command refused under estop is.
- Success: `200` `{"ok":true,"skipped":[]}`; `skipped` lists the outputs the
  sweep passes over for want of a drive, by the board's label (`ARM3`), or by
  Output Address where the board prints none.
- The same act is on the Controller Console as `servo.action.centre-all`, which
  takes no arguments either, and names the same outputs in a `skipped` field
  when there are any.

#### Example request

```bash
curl -s -X POST http://artoo.local/api/servo/centre
```

#### Example response (ARM3 wired after the droid started)

```json
{"ok":true,"skipped":["ARM3"]}
```

### GET /api/servo/outputs

Every live Servo Output row: everything a builder sets on each Output, the
Parts each one drives, and where each has been told to be (ADR 0041, ADR 0050).
**An Output is its row** (ADR 0068): this is the one place an Output is read -
`GET /api/config` carries none of it - and `POST /api/config` takes the same
rows back, in this shape, as `outputs` (the row door). Both projections of the
mapping read this one answer — which Output moves a Part (Parts), and what an
Output moves (Servos) — so they cannot disagree. A page moves a Part with the
`movePart` act on `POST /api/config`; a restore states the Part lists whole.

It is also Servos' and Parts' bench feed: each page reads it once a second while
it is on screen and stops when you leave, so a commanded position reaches the
Outputs rows without riding `/api/events`, which carries the estop (#318).
The Controller Console answers the same rows as `servo.api.get-outputs`.

- Success: `200` JSON:
- `outputs`: one entry per live row, in table order:
  - `address`: the Output Address as one token, `<driver>:<channel>` (`ledc:3`).
    It is the spelling `movePartFrom` and `movePartTo` take, so send back the
    address you read rather than composing one.
  - `name`: what the running board prints beside the Output - `ARM1`..`ARM5`
    on the Artoo PCB, `GPIO 49`/`GPIO 50`/`GPIO 4`/`GPIO 5`/`GPIO 51` on the
    FireBeetle 2 - which is also the word `POST /api/servo` takes to move it,
    or `""` for an address no board labels, such as an expander's row, which
    `POST /api/servo` moves by its `address` instead. Join a row to anything by
    its `address`, never by this name.
  - `id`: the Output's stored config id (`arm1`..`aux3`) where the board has
    one - the key the status frame reports the Output under. Never shown to a
    builder. Absent for an expander's row.
  - `switchable`: whether the Output has a wired tick. `wired`: whether that
    tick is on, as saved; an Output with no tick - an expander's - reports
    `true`, since nothing could have switched it off. It follows the Parts: on
    while a Part is on the Output, set after every write and at every start
    (`movePart` below), and no door writes it on its own. The droid reads it
    once at start (ADR 0027), so a tick changed since waits for a restart.
  - `activeWired`: the wired tick the droid started with. It differs from
    `wired` exactly while a saved tick waits for a restart. `true` on an
    expander's row, like `wired`.
  - `activeLight`: the Light Type on the wire when the droid started (`rgb`),
    or `null` where a servo was; `activeLedCount`, beside `ledCount`, the LED
    count it started with. Both are read once at start, so a saved
    `component` or `ledCount` that differs waits for a restart. Absent on an
    expander's row.
  - `driven`: whether the droid puts servo pulses on this Output since it
    started - wired at start, no light on the wire at start. `POST /api/servo`
    refuses every act on an Output this is `false` for, with `409`. On an
    expander's row: the PCA9685 is the body servo controller the droid started
    with, it is answering, and a Part was on the Output at start.
  - `lightCapable`: whether a Light Type may go on this wire (ADR 0067), and
    `ledCount`, how many LEDs its light has - present exactly where a light can
    go, which is also exactly where it can be saved.
  - `suggestedPart`: the Part id this Output usually carries on this board
    (`utilUp` on ARM1 / GPIO 49, `utilLo` on ARM2 / GPIO 50), declared beside
    `lightCapable` in `include/board_outputs.h`. A suggestion only: nothing
    refuses another Part there. Absent where the board suggests none, and on
    an expander's row.
  - `throwMs`, `accelMs`, `ease`: its **Motion Profile** (ADR 0052, #414) -
    time to full throw, time to get up to speed, and `none`, `soft` or
    `overshoot`. `ease` is the builder's choice as stored: an Output that is not
    `calibrated` moves by none of the three - it jumps, and an `overshoot` there
    runs as `none` - until somebody records its ends.
  - `release`: its **Output Release** (ADR 0043, #443) - how long, in ms, it
    holds after a move **arrives** before it lets go, `0` for never (the
    default: it holds where it stops). Counted from arrival - a ramp's end, an
    overshoot's settle, the last leg of a nudge or a travel, or at once for a
    jump - never from the command, and any later command to the Output starts
    it again from that move's arrival. It is never counted while a calibration
    dial holds the Output, and a light never lets go, whatever is stored. When
    it runs out the Output is limp with `limp` `release`. It applies to the
    power-up move home too: `home-hold` with a release time holds that long
    after it gets home, then lets go.
  - `boot`: what it does at power-up - `limp` (the default), `home-hold` or
    `home-release` (ADR 0052). Calibrating never changes it.
  - `parts`: the Part ids this Output drives, from `data/droid_parts.js`. Empty
    when it drives nothing. More than one is a ganged wire: every Part listed
    moves when the Output does. A Part appears on at most one Output.
  - `bandLoUs`, `bandHiUs`: the pulse widths this Output can be driven between,
    set by the component fitted to it (`1000`..`2000` unless a part that takes
    more is named). Every commanded width is clamped into this band, so it is
    the span a position is drawn against, and it is the range the calibration
    dial opens at.
  - `component`: what is recorded as fitted — `none`, `mg996r`, `mg90s` or
    `rgb`. It is what decides the band above, and it is reported beside it so a
    surface can say *which* band it is showing and why: "what an MG996R takes"
    and "nothing recorded as fitted" are the same two numbers and different
    sentences.
  - `openUs`, `centreUs`, `closeUs`: the three positions recorded for this
    Output. The pair is **directional**: `openUs` is whichever end the builder
    recorded as open, larger *or* smaller than `closeUs`, because a reversed
    linkage is `open < close` and there is no invert flag anywhere. Take the
    min and max of the two if you need an ordering; never sort them into
    storage.
  - `calibrated`: whether somebody has measured this Output against its linkage
    by capturing a position on it (`POST /api/config` `captureOutput`), or a
    restored row said so. Sending endpoint numbers does **not** set it. While it is false there
    are no recorded ends to work within, so overshoot easing degrades to `none`
    and a test sweep has nowhere sane to sweep between.
  - `narrowedFrom`: `{"openUs":2200,"closeUs":2100}` when the pair this Output
    held before an upgrade from a release without Servo Output rows did not fit
    the band above and was narrowed into it, and nobody has saved this Output
    since; `null` otherwise. Those releases took any pair from 500 to 2500; an
    MG996R, or an Output with nothing recorded as fitted, takes 1000 to 2000, so
    2200/2100 arrives as 2000/2000. The numbers are the ones that release
    stored, kept until this Output is saved, so they can be read back and a
    pair that fits chosen from them.
  - `held`: whether a calibration dial currently holds this Output, meaning
    both firmware bounds above are armed and the pulse stays on until one fires
    or the builder lets go.
  - `limp`: why there is no pulse, meaningful only while `commandedUs` is
    `null`. One of `off` (nothing has driven it since boot — switched off, or
    never commanded), `pulses-off` (a release let go of it), `expiry` (a dial's
    hold commands stopped arriving), `ceiling` (a dial held it for the full ten
    minutes), `estop`, `sleep`, `release` (its `release` time ran out after
    a move arrived - the Output Release, #443), or `unreachable` (it is on a
    PCA9685 that did not answer when the droid started, or has stopped
    answering since: nothing can put a pulse on it until a restart with the
    expander answering, #444).
  - `commandedUs`: the width the controller has put on the pin right now, part
    way through a move too. `null` when there is no pulse on the Output at all.
  - `targetUs`: where the move in progress ends, or the same as `commandedUs`
    when nothing is moving. `null` with `commandedUs`.
  - Both widths are **commanded**. Nothing on this droid reads a servo back, so
    neither is where the horn actually is: a jammed or unpowered servo reports
    exactly what a free one does.
  - `nudgesDone`: how many Find by Moving nudges (`POST /api/servo`
    `action=nudge`) have ended on this Output since boot — returned on their
    own, cut short by an estop or a later command, or refused before they
    began. A count rather than a flag because a whole nudge can fall between
    two one-second reads: read it before you ask for a nudge, and the nudge is
    over when it has gone up. Wraps at 256; compare, never subtract. Always a
    number, `0` for an Output never nudged, pulse or no pulse.
- `expander`: the PCA9685, when it is the body servo controller the droid
  started with (#444), else `null`:
  `{"product":"pca9685","address":"0x40","outputs":"pca:0-pca:15","answering":true}`.
  `address` is the I2C address it was brought up at, `outputs` the span of
  Outputs it owns - one row each in `outputs` above, added at start beside the
  board's own - and `answering` whether it answered at start, every write
  since and, while nothing is being sent, a check about once a second.
  `false` is for the rest of the session: the droid makes one last attempt to
  switch every channel off, its Outputs then report `limp` `unreachable` and
  `driven` `false`, and nothing else on the droid changes.
  The Controller Console's `servo.api.get-outputs` gives the same three facts as
  one more item, `expander:pca9685 address:0x40 outputs:pca:0-pca:15 answering:true`.
- Errors: `500` if the answer could not be built.

#### Example request

```bash
curl -s http://artoo.local/api/servo/outputs
```

#### Example response (an Artoo PCB, fresh, with the two utility arms on ARM1 and ARM2; then the same droid with a door ganged to an arm part way through opening, a dial holding a calibrated ARM2, ARM3 - free, no Part on it - let go by a Find by Moving run after its nudge, and ARM5, with a door on it, released by the estop. A FireBeetle 2 answers the same rows named `GPIO 49` .. `GPIO 51`)

```json
{"outputs":[{"address":"ledc:0","name":"ARM1","id":"arm1","switchable":true,"wired":true,"lightCapable":false,"throwMs":1000,"accelMs":250,"ease":"none","release":0,"boot":"limp","parts":["utilUp"],"bandLoUs":1000,"bandHiUs":2000,"component":"mg996r","openUs":2000,"centreUs":1500,"closeUs":1000,"calibrated":false,"narrowedFrom":null,"commandedUs":1500,"targetUs":1500,"held":false,"limp":"off","nudgesDone":0,"activeWired":true,"driven":true,"activeLight":null},{"address":"ledc:1","name":"ARM2","id":"arm2","switchable":true,"wired":true,"lightCapable":false,"throwMs":1000,"accelMs":250,"ease":"none","release":0,"boot":"limp","parts":["utilLo"],"bandLoUs":1000,"bandHiUs":2000,"component":"mg996r","openUs":2000,"centreUs":1500,"closeUs":1000,"calibrated":false,"narrowedFrom":null,"commandedUs":1500,"targetUs":1500,"held":false,"limp":"off","nudgesDone":0,"activeWired":true,"driven":true,"activeLight":null},{"address":"ledc:3","name":"ARM3","id":"aux1","switchable":true,"wired":false,"lightCapable":true,"ledCount":1,"throwMs":1000,"accelMs":250,"ease":"none","release":0,"boot":"limp","parts":[],"bandLoUs":1000,"bandHiUs":2000,"component":"none","openUs":2000,"centreUs":1500,"closeUs":1000,"calibrated":false,"narrowedFrom":null,"commandedUs":null,"targetUs":null,"held":false,"limp":"off","nudgesDone":0,"activeWired":false,"driven":false,"activeLight":null,"activeLedCount":1},{"address":"ledc:4","name":"ARM4","id":"aux2","switchable":true,"wired":false,"lightCapable":true,"ledCount":1,"throwMs":1000,"accelMs":250,"ease":"none","release":0,"boot":"limp","parts":[],"bandLoUs":1000,"bandHiUs":2000,"component":"none","openUs":2000,"centreUs":1500,"closeUs":1000,"calibrated":false,"narrowedFrom":null,"commandedUs":null,"targetUs":null,"held":false,"limp":"off","nudgesDone":0,"activeWired":false,"driven":false,"activeLight":null,"activeLedCount":1},{"address":"ledc:5","name":"ARM5","id":"aux3","switchable":true,"wired":false,"lightCapable":true,"ledCount":1,"throwMs":1000,"accelMs":250,"ease":"none","release":0,"boot":"limp","parts":[],"bandLoUs":1000,"bandHiUs":2000,"component":"none","openUs":2000,"centreUs":1500,"closeUs":1000,"calibrated":false,"narrowedFrom":null,"commandedUs":null,"targetUs":null,"held":false,"limp":"off","nudgesDone":0,"activeWired":false,"driven":false,"activeLight":null,"activeLedCount":1}],"expander":null}
```

```json
{"outputs":[{"address":"ledc:0","name":"ARM1","id":"arm1","switchable":true,"wired":true,"lightCapable":false,"throwMs":1000,"accelMs":250,"ease":"none","release":2000,"boot":"limp","parts":["utilUp","doorFL"],"bandLoUs":1000,"bandHiUs":2000,"component":"mg996r","openUs":2000,"centreUs":1500,"closeUs":1000,"calibrated":false,"narrowedFrom":null,"commandedUs":1620,"targetUs":2000,"held":false,"limp":"off","nudgesDone":0,"activeWired":true,"driven":true,"activeLight":null},{"address":"ledc:1","name":"ARM2","id":"arm2","switchable":true,"wired":true,"lightCapable":false,"throwMs":1000,"accelMs":250,"ease":"none","release":0,"boot":"limp","parts":["utilLo"],"bandLoUs":1000,"bandHiUs":2000,"component":"mg996r","openUs":1150,"centreUs":1500,"closeUs":1850,"calibrated":true,"narrowedFrom":null,"commandedUs":1450,"targetUs":1450,"held":true,"limp":"off","nudgesDone":0,"activeWired":true,"driven":true,"activeLight":null},{"address":"ledc:3","name":"ARM3","id":"aux1","switchable":true,"wired":false,"lightCapable":true,"ledCount":1,"throwMs":1000,"accelMs":250,"ease":"none","release":0,"boot":"limp","parts":[],"bandLoUs":1000,"bandHiUs":2000,"component":"none","openUs":2000,"centreUs":1500,"closeUs":1000,"calibrated":false,"narrowedFrom":null,"commandedUs":null,"targetUs":null,"held":false,"limp":"pulses-off","nudgesDone":1,"activeWired":false,"driven":false,"activeLight":null,"activeLedCount":1},{"address":"ledc:4","name":"ARM4","id":"aux2","switchable":true,"wired":false,"lightCapable":true,"ledCount":1,"throwMs":1000,"accelMs":250,"ease":"none","release":0,"boot":"limp","parts":[],"bandLoUs":1000,"bandHiUs":2000,"component":"none","openUs":2000,"centreUs":1500,"closeUs":1000,"calibrated":false,"narrowedFrom":null,"commandedUs":null,"targetUs":null,"held":false,"limp":"off","nudgesDone":0,"activeWired":false,"driven":false,"activeLight":null,"activeLedCount":1},{"address":"ledc:5","name":"ARM5","id":"aux3","switchable":true,"wired":true,"lightCapable":true,"ledCount":1,"throwMs":1000,"accelMs":250,"ease":"none","release":0,"boot":"limp","parts":["doorRR"],"bandLoUs":1000,"bandHiUs":2000,"component":"none","openUs":2000,"centreUs":1500,"closeUs":1000,"calibrated":false,"narrowedFrom":null,"commandedUs":null,"targetUs":null,"held":false,"limp":"estop","nudgesDone":0,"activeWired":true,"driven":true,"activeLight":null,"activeLedCount":1}],"expander":null}
```

### POST /api/aux-led/color

Sets a lit wire's color, or every lit wire's.

A droid may have several lit body Parts, each on its own wire (ADR 0067), so a
request may name the one it is about with `output` — an Output Address exactly
as `GET /api/servo/outputs` spells it (`ledc:3`). **Leaving `output` out means
every lit wire**, which is what this route has always meant and what a sequence
step and an RC action send.

- Body formats:
- Form: `r`, `g`, `b` (0..255), optional `output`
- JSON: `{"r":<0..255>,"g":<0..255>,"b":<0..255>[,"output":"ledc:3"]}`
- Success: `200` the lit wires JSON below
- Errors:
- `400` `{"ok":false,"error":"payload must contain r,g,b integers 0..255"}`
- `400` `{"ok":false,"error":"output must be an Output Address this droid has"}`
- `503` `{"ok":false,"error":"no light on that wire"}`
- `503` `{"ok":false,"error":"aux LED command queue full"}`
- `500` `{"ok":false,"error":"lights response overflow"}`

#### Example request (form)

```bash
curl -s -X POST http://artoo.local/api/aux-led/color \
  -d 'r=255&g=80&b=10'
```

#### Example response

```json
{"ok":true,"lights":{"aux1":{"r":255,"g":80,"b":10,"effect":"solid","available":true}}}
```

#### Example request (json)

```bash
curl -s -X POST http://artoo.local/api/aux-led/color \
  -H 'Content-Type: application/json' \
  -d '{"r":0,"g":0,"b":255}'
```

#### Example response

```json
{"ok":true,"lights":{"aux1":{"r":0,"g":0,"b":255,"effect":"solid","available":true}}}
```

### POST /api/aux-led/effect

Sets a lit wire's effect, or every lit wire's. `output` works exactly as it does
for the color route above.

- Body formats:
- Form: `effect`, optional `output`
- JSON: `{"effect":"off|solid|blink|pulse"[,"output":"ledc:3"]}`
- Success: `200` the lit wires JSON
- Errors:
- `400` `{"ok":false,"error":"effect must be one of off|solid|blink|pulse"}`
- `400` `{"ok":false,"error":"output must be an Output Address this droid has"}`
- `503` `{"ok":false,"error":"no light on that wire"}`
- `503` `{"ok":false,"error":"aux LED command queue full"}`
- `500` `{"ok":false,"error":"lights response overflow"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/aux-led/effect \
  -d 'effect=blink'
```

#### Example response

```json
{"ok":true,"lights":{"aux1":{"r":0,"g":0,"b":255,"effect":"blink","available":true}}}
```

## Audio and Mood

### GET /api/audio

Returns live audio module status.

- Success: `200` JSON includes backend/driver and runtime status fields
  - `driver`: the active sound module's display name, exactly as its driver
    reports it, which is its Component Registry display name - `DY-SV5W`,
    `MP3 Trigger` or `CHIRP Audio Trigger`. Which one is running is
    the Sound Component Member, chosen at runtime; see
    `GET /api/identity/components`. With sound off (`output: "off"`) it is
    the product name of the module the builder picked instead, since no
    driver is running.
  - `output`: `on`, or `off` when audio output was switched off at boot and
    no sound task runs; every play and sound action is then refused with
    `409` (#370).
  - `capabilities`: the `AUDIO_CAP_*` bitmask declared on that module's
    Component Registry row. Clients branch on a bit, never on `driver`.
    `0x01` status query, `0x02` device type, `0x04` track count, `0x08` current
    track, `0x10` safe to query while playing, `0x20` catalog (banks, pages and
    names), `0x40` mixes: plays a Background Track under vocals (ADR 0054). CHIRP
    declares all seven, `127`.
  - `play_state`: `stop`, `playing`, `paused`, or `unknown`. On the MP3 Trigger
    this follows unsolicited finish/cancel/missing-track bytes (`'X'`/`'x'`/`'E'`),
    not a query; it is `unknown` until the first such byte after boot.
  - `device`: storage source when the module reports one; `none` when the
    capability is absent (MP3 Trigger).
  - `missing_track`: last track the module said was not on the card (`'E'` on
    the MP3 Trigger); `0` when none.
  - `rx_status`: whether the controller can hear the sound module answer:
    `available`, `blocked_by_dome_uart` (the board shares one UART between
    sound and protoR2link, and protoR2link holds it), `no_response` or
    `unknown`.
  - `rx_detail`: the same as a sentence for a person, e.g.
    `Held by protoR2link`.

#### Example request

```bash
curl -s http://artoo.local/api/audio
```

#### Example response

```json
{"driver":"DY-SV5W","output":"on","capabilities":15,"link_ok":true,"active":false,"play_state":"stop","device":"FLASH","total_tracks":999,"current_track":0,"missing_track":0,"rx_status":"available","rx_detail":"Sound module RX is available"}
```

### POST /api/audio

Action endpoint.

- Body field: `action`
- `action=play`
- requires `track` in `1..65535`
- sleep mode blocked (`423`)
- `action=stop`
- no extra field
- a Track Stop (ADR 0010): stops what the droid is saying. A Background Track
  playing under it plays on (ADR 0054); Quiet (`action=dollar&cmd=$s`) stops
  every stream, the Background Track's included
- `action=volume`
- requires `level` in `0..30`; a refused level carries `"field":"volume"`,
  `reason` and `accepts` (see "Refusals from a settings write")
- sets every stream, a Background Track's included: its own level holds only
  until the volume is next set
- persists to NVS
- `action=dollar`
- requires `cmd` starting with `$`, max length 9 chars
- sleep mode blocked (`423`)
- Success: `200` `{"ok":true}`
- Errors:
- `400` missing/invalid action or missing required action field
- `400` unknown action error (`play|stop|volume|dollar` are accepted)
- `409` `{"ok":false,"error":"Sound is off. Switch it on in Configuration, then restart the droid."}`
  when audio output is off this boot (every action)
- `503` `{"ok":false,"error":"audio command queue full"}`
- `500` `{"ok":false,"error":"volume applied but NVS save failed"}`
- `503` `{"ok":false,"error":"config write busy"}` when another config writer held the config write window for over a second; the volume was not changed (`action=volume`)

#### Example request (play)

```bash
curl -s -X POST http://artoo.local/api/audio \
  -d 'action=play&track=42'
```

#### Example response

```json
{"ok":true}
```

#### Example request (stop)

```bash
curl -s -X POST http://artoo.local/api/audio \
  -d 'action=stop'
```

#### Example response

```json
{"ok":true}
```

#### Example request (volume)

```bash
curl -s -X POST http://artoo.local/api/audio \
  -d 'action=volume&level=18'
```

#### Example response

```json
{"ok":true}
```

#### Example request (dollar)

```bash
curl -s -X POST http://artoo.local/api/audio \
  -d 'action=dollar&cmd=$87'
```

#### Example response

```json
{"ok":true}
```

### POST /api/audio/query

Queues audio-module status query.

- Success: `200` `{"ok":true}`
- Errors:
- `409` sound is off this boot (the same answer as `POST /api/audio`)
- `503` `{"ok":false,"error":"audio command queue full"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/audio/query
```

#### Example response

```json
{"ok":true}
```

### GET /api/audio/tracks

Returns persisted audio mapping/tuning JSON.

- Success: `200` JSON map of named tracks, category bounds, intervals, volume, backend-specific fields
- Errors: `500` on response build overflow

#### Example request

```bash
curl -s http://artoo.local/api/audio/tracks
```

#### Example response (abridged)

```json
{"scream":12,"faint":15,"snd_cat_hum_lo":1,"snd_cat_hum_hi":120,"snd_int_mid":30,"audioVolume":18}
```

On a module with a catalog (CHIRP), the answer also carries `chirp_bindings`, one
object per Named Track bound to a bank, page and index, and `chirp_category_bindings`.
Each binding says whether the card still has the file it was bound to (#447):

```json
"chirp_bindings":{"scream":{"bank":2,"page":"B","index":4,"file":"changed"}}
```

- `file`: `"same"` - the catalog lists the file the binding was made against at
  that address; `"changed"` - it lists another file there, or none on a card it read
  whole; `"unchecked"` - nothing to compare: no catalog read since boot, a refresh
  in progress, the card naming that sound only by index, or a binding made before
  bindings recorded their file, or made with no catalog to read.
- Nothing re-points a binding whose file changed. The builder answers through
  `POST /api/audio/tracks`: the same `bank`, `page` and index keeps the address,
  another re-points it. Either records the file the catalog lists there now; with
  no catalog read since boot, or a name the card gives only by index, the binding
  keeps no record and reads `unchecked`.
- `happy`, the `$H` Named Track, is a key of this route and a Setting since #447,
  and can be bound to a bank, page and index like the others. The key is
  additive: a backup without it restores, and leaves Happy as it is.
- `file` is new with #447. A backup restores through `bank`, `page` and index only
  (`data/maintenance.js`, `restoreAudioTracks`), so a backup from before it and one
  from after it restore the same way. A restore records the files the catalog
  lists now, or none where it has no name to read: a pending `changed` never
  survives a restore.

### POST /api/audio/tracks

Updates one persisted key.

- Body fields:
- `key`: track/tuning key
- `track`: non-negative integer
- optional CHIRP fields: `bank` (`1..6`) and `page` (`A..Z`) together
- Validation: each key is an audio Setting declared once
  (`src/config_settings.cpp`) with its own range - a sound action's track
  `1..999`, or `0..999` where `0` means "no sound"; the random range `1..999`; a
  chatter interval `0..3600` s; a category bound `0..999` - and a refused track
  names the key as its `field`. A CHIRP banked index is `1..65535`.
- Success: `200` `{"ok":true}`
- Errors include:
- missing key/track, unknown key
- invalid track range/type
- invalid CHIRP arguments
- `404` when CHIRP mapping requested on non-catalog backend
- every refusal above carries `field`, `reason` and `accepts` (see "Refusals from a settings write")
- `500` on NVS write failure
- `503` `{"ok":false,"error":"config write busy"}` when another config writer held the config write window for over a second; nothing was applied

#### Example request (non-CHIRP)

```bash
curl -s -X POST http://artoo.local/api/audio/tracks \
  -d 'key=scream&track=23'
```

#### Example response

```json
{"ok":true}
```

#### Example request (CHIRP mapping)

```bash
curl -s -X POST http://artoo.local/api/audio/tracks \
  -d 'key=scream&track=42&bank=2&page=B'
```

#### Example response

```json
{"ok":true}
```

### POST /api/audio/category-range

Atomically updates one category low/high pair.

- Body fields (required):
- `lo_key`, `hi_key`, `lo`, `hi`
- Optional CHIRP binding fields:
- `bank` (`1..6`) + `page` (`A..Z`) together, or `clear_binding=true`
- Range validation:
- values must be integers in `0..999`
- allowed states: `0/0` or both in `1..999` with `lo <= hi`
- Success: `200` `{"ok":true}`
- Errors include:
- missing fields, invalid category key pair
- invalid range values
- invalid CHIRP binding arguments
- `404` when CHIRP binding operation requested on non-catalog backend
- every refusal above carries `field`, `reason` and `accepts` (see "Refusals from a settings write"); a `lo` above its `hi` is `conflict`
- `500` on NVS write failure
- `503` `{"ok":false,"error":"config write busy"}` when another config writer held the config write window for over a second; nothing was applied

#### Example request

```bash
curl -s -X POST http://artoo.local/api/audio/category-range \
  -d 'lo_key=snd_cat_hum_lo&hi_key=snd_cat_hum_hi&lo=1&hi=120'
```

#### Example response

```json
{"ok":true}
```

### GET /api/audio/mood-map

Returns mood category masks.

- Success: `200` JSON with `quiet`, `mid`, `full`, `awakeplus`
- Error: `500` overflow while building response

#### Example request

```bash
curl -s http://artoo.local/api/audio/mood-map
```

#### Example response

```json
{"quiet":1,"mid":3,"full":15,"awakeplus":15}
```

### POST /api/audio/mood-map

Sets mood category masks.

- Supported input:
- Form fields: `quiet`, `mid`, `full`, `awakeplus`
- JSON body with same keys
- Value range: each mask `0..4095`
- Success: `200` `{"ok":true}`
- Errors include:
- invalid/missing fields
- JSON parse failure
- invalid range/type
- every refusal above carries `field`, `reason` and `accepts` (see "Refusals from a settings write")
- `500` on NVS write failure
- `503` `{"ok":false,"error":"config write busy"}` when another config writer held the config write window for over a second; nothing was applied

#### Example request (form)

```bash
curl -s -X POST http://artoo.local/api/audio/mood-map \
  -d 'quiet=1&mid=3&full=15&awakeplus=15'
```

#### Example response

```json
{"ok":true}
```

#### Example request (json)

```bash
curl -s -X POST http://artoo.local/api/audio/mood-map \
  -H 'Content-Type: application/json' \
  -d '{"quiet":1,"mid":3,"full":15,"awakeplus":15}'
```

#### Example response

```json
{"ok":true}
```

### POST /api/mood

Applies runtime mood.

- Body field: `mood` in `{10, 11, 13, 14}`
- Success: `200` `{"ok":true}`
- Errors:
- `400` missing/invalid mood
- `423` sleeping

#### Example request

```bash
curl -s -X POST http://artoo.local/api/mood \
  -d 'mood=14'
```

#### Example response

```json
{"ok":true}
```

### GET /api/audio/catalog

Returns cached CHIRP catalog.

- Optional query param: `bank=1..6`
- Success: `200` JSON with:
  - `ready`: a catalog has been read
  - `busy`: a refresh holds the catalog right now; a reader keeps the rows it
    already has rather than reading this answer as "no catalog"
  - `complete`: `ready` and none of the `limits` below tripped
  - `limits`: `manifest_incomplete`, `missing_names` (a count) and
    `entry_cap_reached`, what the last discovery could not see
  - `refresh`: `request` (the latest refresh id handed out), `active`,
    `settled` (ids) and `state`, how the settled one ended: `none`, `queued`,
    `running`, `completed`, `blocked`, `failed` or `interrupted`
  - `bindings`: `sound_list_changed` and `sound_list_checked`
  - `banks[]`, `entries[]`
- Errors:
- `404` `{"ok":false,"error":"catalog unsupported by active backend"}`
- `400` invalid `bank`

#### Example request

```bash
curl -s 'http://artoo.local/api/audio/catalog?bank=2'
```

#### Example response (abridged)

```json
{"ready":true,"busy":false,"complete":true,"limits":{"manifest_incomplete":false,"missing_names":0,"entry_cap_reached":false},"refresh":{"request":1,"active":0,"settled":1,"state":"completed"},"bindings":{"sound_list_changed":false,"sound_list_checked":true},"banks":[{"bank":2,"page":"A","dir":"BANK2_A","count":20}],"entries":[{"bank":2,"page":"A","index":1,"name":"TRACK_001"}]}
```

### POST /api/audio/catalog/refresh

Queues catalog refresh.

- Success: `200` `{"ok":true,"request":<n>}`: the refresh id that
  `GET /api/audio/catalog` reports under `refresh` once it settles
- Errors:
- `404` unsupported backend
- `409` sound is off this boot (the same answer as `POST /api/audio`)
- `503` queue full

#### Example request

```bash
curl -s -X POST http://artoo.local/api/audio/catalog/refresh
```

#### Example response

```json
{"ok":true,"request":3}
```

### POST /api/audio/play-banked

Plays CHIRP tuple.

- Body fields:
- `index` in `1..65535`
- `bank` in `1..6`
- `page` single letter `A..Z`
- Success: `200` `{"ok":true}`
- Errors:
- `400` missing/invalid fields
- `423` sleeping
- `404` unsupported backend
- `409` sound is off this boot (the same answer as `POST /api/audio`)
- `503` queue full

#### Example request

```bash
curl -s -X POST http://artoo.local/api/audio/play-banked \
  -d 'index=14&bank=2&page=A'
```

#### Example response

```json
{"ok":true}
```

## Learned Sequences

Learned Sequences are named command sequences stored in the controller's persistent storage. The `seq` endpoints manage playback, storage, and metadata. Each sequence is identified by a `DM:*` name (factory sequences and Learned Sequences use the same namespace).

### GET /api/seq/list

Returns an index of all Learned Sequences stored in the controller - every one
it holds, up to ten on any board, which can be more than the board's save cap
(`learned_sequence_cap` in `GET /api/identity`) after a firmware-only update.

- Success: `200` JSON array of sequence metadata objects
  - `name`: sequence identifier (e.g., `"DM:ROCKMARCH"`)
  - `id`: the stable id a sequence inside another refers to it by (1..16
    lowercase letters or digits); absent on a sequence saved before sequences
    could hold sequences, until it is saved again
  - `toggleGroup`: toggle group assignment
  - `suppressMs`: suppression interval in milliseconds
  - `source`: where the sequence came from, the saved file's `meta.source`:
    `"user"` (also when the file names none), `"guild"`, or `"factory"` for one
    tuned from a factory sequence
  - `modified`: boolean; the saved file's `meta.modified`, `false` when the
    file names none. The controller never sets it. Not a time: the controller
    keeps no save time
  - `valid`: boolean indicating if the sequence is valid and runnable
  - `retrained`: boolean; true if this sequence shadows a factory sequence
  - `stepCount`: steps in the main branch, the end step included
  - `lengthMs`: how long a run is, in milliseconds: the end step's time, with
    beats resolved against the sequence's tempo. A Servo Loop still on its
    last pass at that time finishes it first, and that overrun is not counted.
    `0` for an invalid sequence with no end step
  - `purpose`: the first 40 bytes of the sequence's `meta.purpose`, cut on a
    whole character; `""` when it has none. The whole purpose is in
    `GET /api/seq?name=`
  - `purposeCut`: boolean; true when the stored purpose is longer than `purpose`
- Errors: `500` on response overflow

`stepCount`, `lengthMs`, `purpose` and `purposeCut` are worked out when a
sequence is saved, and at boot for what is already stored.

#### Example request

```bash
curl -s http://artoo.local/api/seq/list
```

#### Example response (abridged)

```json
[
  {"name":"DM:ROCKMARCH","id":"7c1e09ab","toggleGroup":"none","suppressMs":49000,"source":"user","modified":false,"valid":true,"retrained":true,"stepCount":14,"lengthMs":47000,"purpose":"Imperial March, one ring panel per beat","purposeCut":false},
  {"name":"DM:SPINNY","toggleGroup":"none","suppressMs":8000,"source":"user","modified":false,"valid":true,"retrained":false,"stepCount":6,"lengthMs":6000,"purpose":"Spins the dome left, then right, while t","purposeCut":true}
]
```

### GET /api/seq/builtins

Returns factory sequence metadata and optionally a full factory sequence JSON.

- Query params:
  - `name=<sequence-name>`: optional; if provided, returns the full factory sequence JSON v1 for that name
- Success (list): `200` JSON array of factory sequence metadata: `name`, `toggleGroup`,
  `suppressMs`, `stepCount` and `lengthMs` as in `/api/seq/list`, and `purpose` in full
- Success (single): `200` JSON v1 of a single factory sequence (full step data)
- Errors:
  - `404` `{"ok":false,"error":"not found"}` (when fetching a single sequence by name)
  - `500` `{"ok":false,"error":"payload too large"}` or
    `{"ok":false,"error":"response buffer alloc failed"}`

#### Example request (list all factory sequences)

```bash
curl -s http://artoo.local/api/seq/builtins
```

#### Example response (abridged)

```json
[
  {"name":"DM:HELLO","toggleGroup":"none","suppressMs":4000,"stepCount":6,"lengthMs":950,"purpose":"\"Hello There\" greeting: front and rear logic text, then P1 opens and closes (4 s)."},
  {"name":"DM:NOD","toggleGroup":"none","suppressMs":3000,"stepCount":5,"lengthMs":300,"purpose":"Short acknowledgment: a sound, logic text, and a P1 panel wave (3 s)."}
]
```

#### Example request (fetch single factory sequence)

```bash
curl -s 'http://artoo.local/api/seq/builtins?name=DM:NOD'
```

#### Example response (abridged)

```json
{"format":1,"name":"DM:NOD","suppressMs":3000,"toggleGroup":"none","meta":{"source":"factory","origin":"","license":"","notes":"","purpose":"Short acknowledgment: a sound, logic text, and a P1 panel wave (3 s).","modified":false},"steps":[{"t":0,"type":"audio","cmd":"$H","boundAudio":false},{"t":0,"type":"dome","cmd":"@1MYes"},{"t":0,"type":"dome","cmd":":OP01"},{"t":150,"type":"dome","cmd":":CL01"},{"t":300,"type":"end"}],"closeSteps":[]}
```

### POST /api/seq/test

Queues a sequence for playback by `DM:*` name (Learned or factory). A Learned
Sequence's takes play with its steps ([Takes](#takes)); no Non-RC Control
consent is asked (ADR 0064).

Accepts the sequence name via query parameter or JSON body. The body form is preferred for editor automation.

- Body (form):
  - `name`: `DM:*` sequence name
- Body (JSON):
  - `{"name":"DM:*"}`
- Success: `200` `{"ok":true}`
- Errors:
  - `400` `{"ok":false,"error":"missing or invalid DM:* name"}`
  - `400` `{"ok":false,"error":"invalid json body"}`
  - `413` `{"ok":false,"error":"payload too large"}` for a JSON body over 512 B
  - `500` `{"ok":false,"error":"request buffer alloc failed"}`
  - `409` `{"ok":false,"error":"Estop latched. Clear it to run a sequence."}` while the estop
    is latched, or `{"ok":false,"error":"The droid is asleep. Wake it to run a sequence."}` in
    Sleep Mode, for a Learned or factory sequence. A name the dome runs itself (an alias or an
    unknown `DM:*` name) is still forwarded. The Sequence Coordinator refuses the run again if
    a halt lands after the answer.
  - `503` `{"ok":false,"error":"sequence queue full"}`
  - This route never answers `423`: Sleep Mode is the `409` above

#### Example request (form)

```bash
curl -s -X POST http://artoo.local/api/seq/test \
  -d 'name=DM:ROCKMARCH'
```

#### Example response

```json
{"ok":true}
```

#### Example request (JSON body)

```bash
curl -s -X POST http://artoo.local/api/seq/test \
  -H 'Content-Type: application/json' \
  -d '{"name":"DM:ROCKMARCH"}'
```

#### Example response

```json
{"ok":true}
```

### POST /api/seq/stop

Asks the Sequence Coordinator to stop what it is doing. The handler (`handleSeqStopPost`) calls `sequenceStopRequest()`, which raises `robotState.seqStopRequested` and clears a pose that has not been taken yet. The Coordinator lives in `src/tasks/sequence_dispatcher.cpp`.

On each tick the Coordinator receives at most one item from `sequenceQueue` before it reads the flag. When the flag is set it clears the flag and applies the Stop row of the Run Takeover (`include/sequence_run_takeover.h`): it ends an active bulk centre, the Gestures, flutters and takes, a pose being reached, and an active sequence (`seqEngineAbort`, evidence outcome `aborted`, reason `web stop`). A staged ring close carries on. It does not remove items still waiting in `sequenceQueue` (depth 4).

A start that is still queued, and was not the one item received on this tick, is taken on a later tick. The flag has already been cleared, so that start runs. A Stop that arrives before the Coordinator has the run in the engine does not cancel a start that is only waiting in the queue. The item received on the same tick is started first; the stop on that tick can then abort it.

Stop is non-latching. The handler answers `200` `{"ok":true}` whether or not anything was running. It does not latch estop and it does not change other subsystems.

- Body: none
- Success: `200` `{"ok":true}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/seq/stop
```

#### Example response

```json
{"ok":true}
```

### POST /api/seq/pose

Sends the droid to one instant of a sequence (Learned or factory): the pose press on the Sequences timeline (#440).

The request names the sequence and the instant, and nothing else. The firmware works out the pose from the sequence it stores, and the Sequence Coordinator sends it one command at a time:
- Sound and lights go first: each light in the mode it is in at that instant, and the sound that was playing, started from its beginning.
- Then each dome panel and body Part goes to where the last step before that instant left it, one at a time. Consecutive motions are at least the Cadence Floor apart, a body Output also holds the next one off for its own throw, and nothing is ever sent as a group command.
- A Part the routine has not yet moved is not commanded, and neither is a dome panel's flutter, a random step's pick, a dome turn or a raw light code. A body Part whose last word is a flutter goes to its closed end, where a flutter leaves it; a pose swings nothing.
- Past the end, the pose is what the routine's own ending leaves: ring panels closed, pies and body Parts where they were.
- The later word wins. A sequence started, or `POST /api/seq/stop`, after the press cancels a pose the controller has not taken yet. A second press replaces the first, and its first motion still waits out the first one's spacing. A dome resync (after an estop clears, or when protoR2link comes up) ends a pose being reached, and a pose that starts ends a resync's panel-by-panel close.

No Non-RC Control consent is asked: it commands what a normal run commands at that instant.

- Body (JSON): `{"name":"DM:*","t":<ms from the start, 0..2147483647>}`
- Success: `200` `{"ok":true}`. The pose is under way; a running sequence or back to centre is ended by it.
- Errors:
  - `400` `{"ok":false,"error":"missing or invalid DM:* name"}`
  - `400` `{"ok":false,"error":"t must be whole milliseconds from the start"}`
  - `400` `{"ok":false,"error":"missing JSON body"}` or `{"ok":false,"error":"invalid json body"}`
  - `413` `{"ok":false,"error":"payload too large"}`: a body over 512 B
  - `404` `{"ok":false,"error":"not a saved or factory sequence"}`: the name is not one whose steps the droid holds
  - `409` `{"ok":false,"error":"Estop latched. Clear it to send the droid to this moment."}`, or the Sleep Mode sentence. The Coordinator applies the same rule again when it takes the request.

#### Example request

```bash
curl -s -X POST http://artoo.local/api/seq/pose \
  -H 'Content-Type: application/json' \
  -d '{"name":"DM:CANTINA","t":6000}'
```

#### Example response

```json
{"ok":true}
```

### GET /api/seq/last-run

Machine-readable evidence of the most recent sequence run, built by `populateSeqLastRunJson` (`src/seq_last_run_json.cpp`) from a `SeqRunEvidence` snapshot.

When nothing has run since boot the body is only:

```json
{"valid":false,"note":"no sequence run recorded since boot"}
```

When a run has been recorded:

- `valid`: `true`
- `name`: sequence name
- `source`: the `CommandSource` value as a number, not a name
- `outcome`: `seqRunOutcomeName` — `running`, `completed`, `aborted`, `preempted`, `estop`, `reconnect`, or `none`
- `running`: `true` only while `outcome` is `running`
- `reason`: present when the evidence reason is non-empty: `preempt`, `pose`, `back to centre`,
  `web stop`, `estop`, `sleep mode` (outcome `aborted`) or `dome reconnect`, one per Run
  Takeover row (`include/sequence_run_takeover.h`)
- `startMs`: when the run started
- `endMs`: present only when non-zero
- `fxScopes`: string array, any of `panel`, `logic_psi`, `holo`, `audio`, `dome_seq`
- `netOpenRingPanels` / `touchedRingPanels`: panel numbers still net-open, and panel numbers the run touched
- `cleanup`: `{count, total, truncated, cmds}` — the cleanup commands kept, and how many there were in all
- `tx`: `{total, capacity, omittedFromRecent, truncated, retained, recent}`. `capacity` is `SEQ_EVID_TX_CAP` (32 on artoo-esp32, 112 on firebeetle2). `recent` is the retained ring, oldest first
- `warnings`: `bodyQueueFullDelta`, `dispatchRetryCount`, and `remoteDomeQueue` (`sampled`, `queueFullDelta`). The builder currently emits `sampled: false` and `queueFullDelta: null`

There is no `runDurationMs`, `step`, or `state` field.

- Success: `200` with the object above
- Errors: `500` `{"ok":false,"error":"request scratch unavailable"}` or `{"ok":false,"error":"last-run response overflow"}`

#### Example request

```bash
curl -s http://artoo.local/api/seq/last-run
```

#### Example response (abridged)

```json
{"valid":true,"name":"DM:ROCKMARCH","source":1,"outcome":"aborted","running":false,"reason":"web stop","startMs":1234567890,"endMs":1234572890,"fxScopes":["panel"],"netOpenRingPanels":[],"touchedRingPanels":[1],"cleanup":{"count":0,"total":0,"truncated":false,"cmds":[]},"tx":{"total":3,"capacity":32,"omittedFromRecent":0,"truncated":false,"retained":3,"recent":[]},"warnings":{"bodyQueueFullDelta":0,"dispatchRetryCount":0,"remoteDomeQueue":{"sampled":false,"queueFullDelta":null}}}
```

### GET /api/seq/pins

The pinned Sequences, in the order they were pinned (#472). The Dashboard's Sequences line puts them first, after a running one. They are kept on the droid, so every browser shows the same pins, and they survive a reboot.

They live in their own NVS key (`seq_pins`), not in the configuration: `GET /api/config` does not carry them and `POST /api/config` does not change them. Nothing is pinned on a fresh droid.

- Success: `200` `{"ok":true,"max":8,"pins":["DM:VADER","DM:CANTINA"]}`. `max` is how many may be pinned. An empty `pins` means none are.
- Error: `500` `{"ok":false,"error":"pins not read"}`: NVS would not give the list back.
- A pin naming a Sequence deleted since stays pinned; the Dashboard skips it. Only its form is checked, as the Stand Down Sequence's is.

#### Example request

```bash
curl -s http://artoo.local/api/seq/pins
```

### POST /api/seq/pins

Pins or unpins one Sequence, and answers the list as it now stands. One name per request rather than the whole list, so two browsers pinning at once each keep the other's pin. Pinning a pinned name, or unpinning one that is not pinned, changes nothing and answers `200`.

- Body (JSON): `{"name":"DM:*","pinned":true|false}`
- Success: `200`, the same object as `GET /api/seq/pins`
- Errors:
  - `400` `{"ok":false,"error":"missing or invalid DM:* name"}`: not `DM:` and 1 to 18 of `A-Z`, `0-9`, `_`
  - `400` `{"ok":false,"error":"pinned must be true or false"}`
  - `400` `{"ok":false,"error":"missing JSON body"}` or `{"ok":false,"error":"invalid json body"}`
  - `413` `{"ok":false,"error":"payload too large"}`: a body over 128 B
  - `409` `{"ok":false,"error":"8 are pinned. Unpin one first."}`: a ninth pin
  - `500` `{"ok":false,"error":"pins not read; nothing changed"}`: NVS would not give the list back, so it is not written over.
  - `500` `{"ok":false,"error":"pins not saved"}`: NVS refused the write - most often a full namespace. Nothing changed.

#### Example request

```bash
curl -s -X POST http://artoo.local/api/seq/pins \
  -H 'Content-Type: application/json' \
  -d '{"name":"DM:VADER","pinned":true}'
```

#### Example response

```json
{"ok":true,"max":8,"pins":["DM:VADER"]}
```

### GET /api/seq

Fetches the raw JSON of a single Learned Sequence by name.

- Query params:
  - `name=<sequence-name>`: required; Learned Sequence name to fetch
- Success: `200` JSON v1 of the Learned Sequence
- Errors:
  - `400` `{"ok":false,"error":"missing name parameter"}`
  - `404` `{"ok":false,"error":"not found"}`
  - `500` `{"ok":false,"error":"read failed"}`: the file is streamed off
    LittleFS in chunks, so there is no overflow path

#### Example request

```bash
curl -s 'http://artoo.local/api/seq?name=DM:CUSTOM'
```

#### Example response (abridged)

```json
{"format":1,"name":"DM:CUSTOM","steps":[{"t":0,"type":"dome","cmd":":OP01"},{"t":800,"type":"dome","cmd":":CL01"},{"t":1000,"type":"end"}]}
```

### POST /api/seq

Validates and persists a Learned Sequence.

Sends a full sequence JSON v1 in the body. The endpoint runs Protocol Check validation and persists to storage if valid.

- Body: JSON v1 sequence object with:
  - `format`: must be `1`
  - `name`: `DM:*` identifier
  - `steps`: array of valid step objects, the last one `{"type":"end"}`, in the forms
    [`docs/sequence-authoring.md`](sequence-authoring.md) lists. A Background
    Track (ADR 0054) is two of them: `{"t":0,"type":"backgroundTrack","cmd":"$W","vol":12,"boundAudio":true}`
    starts it - `cmd` a `$` sound as on an `audio` step, `vol` 0-30 and
    required, `boundAudio` optional and true by default (the sequence's normal
    end stops it; any other end always does) - and
    `{"t":30000,"type":"backgroundTrackStop"}` stops it. Refused only on form
    (`field` `cmd`, `vol`, or `boundAudio` when it is not a boolean); on a sound module that cannot mix it saves, and
    the run reports `module-cannot-mix` and plays the rest
  - `toggleGroup`: optional toggle group assignment
  - `suppressMs`: optional suppression interval (1000–120000 ms)
  - `takes`: optional; the takes the sequence holds, each `{"id","t"}` - the
    take's 8-character id and where it starts, in ms - and, for a take trimmed
    on the timeline, `from` and `to`: the part of it that plays, in ms into the
    take, each optional (absent: its start, its end). `t` is where `from`
    plays. Refused (`field` `takes`) when it is not a list of those, names a
    take twice, holds more than the board keeps, has a `from` not before its
    `to`, or the sequence has no `id`. The save keeps the takes
    it names and deletes this sequence's other takes ([Takes](#takes))
- Success: `200` `{"ok":true}`
- Errors:
  - `400` `{"ok":false,"error":"...","field":"<field>"}` (Protocol Check failure, see field)
  - `400` `{"ok":false,"field":"name","error":"store full (5 sequences max)"}`
    when the name is new and the droid already holds at least its
    `learned_sequence_cap` (`GET /api/identity`; the number in the message is
    that cap, 10 on `firebeetle2`). Overwriting a name it already holds is not
    refused, even on a droid over its cap
  - `500` `{"ok":false,"error":"sequence save failed"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/seq \
  -H 'Content-Type: application/json' \
  -d '{"format":1,"name":"DM:CUSTOM","steps":[{"t":0,"type":"dome","cmd":":OP01"},{"t":800,"type":"dome","cmd":":CL01"},{"t":1000,"type":"end"}]}'
```

#### Example response

```json
{"ok":true}
```

### DELETE /api/seq

Deletes a Learned Sequence from storage (Memory Wipe), and its takes with it
unless another sequence carries the same `id`.

- Query params:
  - `name=<sequence-name>`: required; Learned Sequence name to delete
- Success: `200` `{"ok":true}`, plus `danglingBindings` when RC triggers are
  left pointing at the wiped name and no Factory Sequence shadows it:
  `[{"source":"sbus1","channel":7}]`, `source` one of `pwm`, `sbus1`, `sbus2`,
  `speed`, `hstop`, `rest`, `track`, `wspeed`, `wamps`. Those triggers do
  nothing from now on.
- Errors:
  - `400` `{"ok":false,"error":"missing name parameter"}`
  - `404` `{"ok":false,"error":"not found"}`
  - `500` `{"ok":false,"error":"delete failed"}`

#### Example request

```bash
curl -s -X DELETE http://artoo.local/api/seq?name=DM:CUSTOM
```

#### Example response

```json
{"ok":true}
```

## Takes

A take is a performance kept off the sticks: the commanded targets of the Parts
that had an RC Channel set to Perform a Part when it was armed (#442, ADR 0061).
Its motion is a file of its own, which a sequence names in its `takes` array;
the cue presses made during it come back in the receipt for the Sequences page
to place as ordinary steps. None of these routes asks for Non-RC Control
consent (ADR 0064).

The file sits in `/seq` as `<owner>.<take>.new` when it is kept off a
performance and `<owner>.<take>.take` once its sequence is saved naming it;
`<owner>` is the sequence's stable `id`. A boot deletes the `.new` takes and
the takes of a sequence that is gone (`include/take_store_util.h`).

When the sequence runs, by any route that starts it, each take it names plays
from its `t`, beside the steps (`include/take_replay.h`). A trimmed take plays
from its `from` to its `to`: at its `t` each Part it has moved by `from` is
sent where the take had it then, and it ends at `to`. Each sample goes to
its Part's Output at that Output's own Motion Profile, the way the stick's
target did. A Part with no Output is logged as `part-not-assigned` and the rest
of the take plays. Where two takes cover one Part at once, the later one in
`takes` moves it. A step's move of a Part, and every leg of a flutter, holds the
takes off it until that move is over. A toggle sequence plays its takes on its
open half only; the close half plays its steps. A take still playing at the end
step stops there; one that ends sooner leaves its Parts where it put them. The
estop, a stop, a later run, a pose, back to centre and the dome resync end it.
Sleep Mode ends it the way it ends a Gesture: after a wake the steps go on and
the takes do not. Replay asks for no Non-RC Control consent either.

### GET /api/take

The take in hand and the store's figures.

- `state`: `idle`, `performing` or `stopped`
- `stopped`: once it has stopped - `kept`, `full` (it reached its size bound)
  or `estop` (the estop latched; what was performed is kept)
- `seq`, `elapsedMs`, `fill` (permille of the size bound used), `nearlyFull`
  (`fill` at 900 or more), `samples`, `cues`, `parts`: while it is not idle
- `store`: `cap` (takes the board keeps: 1 on `artoo-esp32`, 20 on
  `firebeetle2`), `held`, `maxBytes` (one take file at most: 12,288 /
  24,576 B), `floorBytes` (free space a write leaves: twice `maxBytes`),
  `rateHz` (20)

#### Example response

```json
{"state":"performing","seq":"DM:WAVE","elapsedMs":4200,"fill":31,"nearlyFull":false,"samples":96,"cues":1,"parts":["domeLid","doorFL"],"store":{"cap":1,"held":0,"maxBytes":12288,"floorBytes":24576,"rateHz":20}}
```

### POST /api/take/arm

Arms a take for a saved sequence. The take covers the Parts with an RC
Channel set to Perform a Part at this moment.

- Query params: `seq` - the saved sequence, `POST /api/take/arm?seq=DM:WAVE`; no body
- Success: `200` `{"ok":true}`
- Errors:
  - `400` missing or invalid `seq`
  - `409` `{"ok":false,"error":"..."}` when it cannot be armed, saying why: no
    RC Channel is set to Perform a Part, no radio is fitted, no frames are
    arriving, the estop is latched, a take is already running, the sequence
    is not saved, there is no room for a take, or no memory free to capture
    one (the buffer is taken when a take is armed and given back when it is
    kept)

### POST /api/take/keep

Stops the take in hand - or takes one that stopped by itself - and keeps it.
On a full store, a take not yet saved into its sequence is replaced.

- Success: `200` with the receipt:
  - `take`: `{"id","rateHz","lengthMs","samples","parts"}`, or `null` when
    nothing moved
  - `replaced`: the id of the take it replaced, when it did
  - `cues`: each cue pressed during the take, `{"t","action","payload"}`, `t`
    in ms from arming and `action` the RC action token; a cue that sends a
    `:` or `#` Marcduino line also carries `owner` - `dome`, `body` or `both` -
    who answers it (Command Ownership, ADR 0055)
  - `cuesPast`: presses past the 24 a take holds, not kept
  - `stopped`, `seq`
- Errors: `409` when no take is running, or the take could not be written
  (it stays stopped and can be kept again)

#### Example response

```json
{"ok":true,"seq":"DM:WAVE","stopped":"kept","take":{"id":"k3f9q2ab","rateHz":20,"lengthMs":8450,"samples":212,"parts":["domeLid"]},"cues":[{"t":2100,"action":"sound_rand_scream","payload":""}],"cuesPast":0}
```

### GET /api/take/file

One take file as stored, `application/octet-stream`.

- Query params: `owner` (the sequence's stable id), `take` (the take's id)
- Errors: `400` invalid params, `404` no such take, `500` `{"ok":false,"error":"read failed"}`
  when the chunked send could not start

The file is little-endian: `PATK`, format `1`, `rateHz`, `partCount`, a
reserved byte, `lengthTicks` (u32), `sampleCount` (u32), the Part ids at 11
bytes each, then each sample as a u32 `tick << 16 | partIndex << 10 |
permille` (`include/take_capture.h`).

### POST /api/take/file

Puts a take file back, as a multipart upload whose file name is
`<owner>.<take>.take`. The sequence must be on the droid first. The file is
checked as it arrives and lands only whole.

- Success: `200` `{"ok":true}`
- Errors: `400` no file arrived, `409` with the reason it was refused

## Configuration and RC

### GET /api/config

Returns current config snapshot.

- Success: `200` JSON including:
- `drive`: speed limits, presets, web timeout, Smooth Drive's Settings (`timeToSpeedMs`, `timeToStopMs`, `timeToFullTurnMs`, `steeringLimitPct`, `responseCurvePct`), the Foot Mixer settings (`footReverseLeft`, `footReverseRight`, `footSwap`, where a Foot Drive beside the hoverboard is built), stationary
- `rc`: input mode, `member` (the RC Radio: a Radio Controller registry id, or
  `""` with none chosen), SBUS timeout, `sbus.recvCh2`, and `activeInputMode`, the
  input mode the droid started with (#371). A saved `inputMode` that differs
  from it is waiting for a restart.
- `activeToggles`: the ids of the Component Toggles (the `components` keys) the
  droid started with switched on (#371). Every toggle is read once at start
  (ADR 0027), so an entry whose saved `enabled` differs from its membership here
  is a change still waiting for the droid. A page compares against this, never
  against what it happened to read first. An Output's wired tick is not here:
  it is on the Output's row.
- `components`: the Component Toggles that are not an Output - `domeRotation`,
  `rcCh1`..`rcCh6`, `drive`, `audio`, `protoR2link` - each with `enabled` and
  `label`, the Board Component Label (`include/component_labels.inc`) where the
  board has one; `audio` also carries `member` and `activeMember`.
- `components.bodyServo`: the body servo controller (#444) - `member`, the
  saved choice (`esp32_gpio_ledc`, the board's GPIO, or `pca9685`), and
  `activeMember`, the one the droid started with, which differs from it exactly
  while a change waits for a restart; and `pcaAddress`, the PCA9685's I2C
  address as a number (64 is `0x40`). With the PCA9685 chosen its sixteen
  Outputs are rows on `GET /api/servo/outputs` (`pca:0`..`pca:15`), never here.
- `components.footDrive`: the Foot Drive (#543), on both boards -
  `member`, the saved choice (`hoverboard`, the default, `flipsky_vesc` on
  `firebeetle2`, or `sabertooth_2x32`),
  and `activeMember`, the one DriveTask has run since the last boot; and, for
  the Flipsky Mini V6 MK5 (#544), `protocol`, the wire it is driven over
  (`rc_pwm` or `vesc_uart`), `esc2CanId`, the second ESC's CAN id over
  VESC UART as a number (255: found at start), `polePairs`, the motors'
  pole pairs that turn the ESCs' electrical RPM into wheel RPM, and
  `maxDutyPct`, the Maximum duty over VESC UART in percent (#629); and, for the
  Sabertooth (#578), `baud`, the rate its UART opens at, as a word (`"9600"`).
  `protocol`, `esc2CanId`, `polePairs` and `maxDutyPct` are absent on
  `artoo_esp32`, which carries no Flipsky Mini V6 MK5.
- `components.domeRotation.member` and `components.domeRotation.activeMember`:
  the Dome Rotation product (#572), on both boards - the saved choice
  (`isdt_esc70`, the default, or `syren10`) and the one the Dome Rotation task
  has run since the last boot. They differ while a change waits for a restart.
- `components.domeRotation.protocol` and `components.domeRotation.activeProtocol`:
  how the product is wired (#607) - the saved way (`de_packet_serial`, the
  default, sharing the Sabertooth's wire, or `rc_pwm`, on the dome pin), which
  only the SyRen 10 reads, and the protocol of what the Dome Rotation task has
  run since the last boot: `rc_pwm` for the ISDT ESC70 and for a SyRen 10 on the
  dome pin, `de_packet_serial` for a SyRen 10 sharing the Sabertooth's wire. A
  SyRen 10 saved on the shared wire beside a Foot Drive that is not the
  Sabertooth, or beside a `footDriveBaud` above `38400`, boots on the dome pin,
  and reads `rc_pwm` here (#612). `activeProtocol`
  is a reading, ignored when a GET answer is posted back.
- `components.domeRotation.activeFallback` and `components.domeRotation.fallback`:
  why a SyRen 10 saved sharing the Sabertooth's wire runs on the dome pin
  (#614), as one of two words: `no_sabertooth`, the Foot Drive is not the
  Sabertooth, or `baud_too_fast`, `footDriveBaud` is above the `38400` a
  SyRen 10 hears. `activeFallback` is the reason the last boot started it on
  the dome pin; `fallback` is the same rule applied to the saved Settings, so
  it says whether the next boot will do the same. Each is absent when there
  is nothing to report, and only an image with the Sabertooth carries them.
  Equal values mean the saved pair is still one the droid cannot run, and a
  restart changes nothing; `activeFallback` with no `fallback` means the
  saved pair has been fixed and takes effect at the next boot. Both are
  readings, ignored when a GET answer is posted back.
- **No Output.** An Output - its wired tick, what is on its wire, its light's
  LED count, its Motion Profile and boot behaviour, its ends and its Parts - is
  read whole from its row on `GET /api/servo/outputs` and written back the same
  way (ADR 0068). There are no `arm1OpenUs`-style end names here any more.
- `domeRotation`: the Dome ESC's pulse calibration (`neutralUs`,
  `minPulseUs`, `maxPulseUs`) and its `smallestTurnUs`, `speedLimitPct`,
  `reversePauseMs`, the random movement config
  (`rndEnable`, `rndSpeedPct`, `rndPauseMin`, `rndPauseMax`, `rndMoveMs`) and
  the Dome Bearing's calibration (`fullTurnMs`, `fullTurnPct`, `positiveTurn`).
  There is no `dome` key. Before #504 these were `domeEsc` and
  `components.domeEsc`; GET answers with the new names only.
- `protoR2link.wifiPeerIp`: the dome's address for protoR2link over WiFi
- `servo`: `cadenceFloorMs` and `cadenceFloorSource` (see POST below)
- `seq.standDown`: the Stand Down Sequence (see POST below)
- `system.logLevel`
- `droidBuild`: the Droid Build (ADR 0047) — `domeDesign`, `domeVariant`,
  `bodyDesign`, `bodyVariant` (design ids from `data/droid_parts.js`'s
  `designs`, the variant empty for a design that declares none), and `fitted`,
  the Part ids actually on this droid. A design **seeds** the Parts and never
  fences them: `fitted` says what is on the droid, and every Part the catalog
  declares stays legal to author, save and wire whatever it contains.
- `guidedSetup`: where the guided Setup run stands (#351) — `run` (`not-run` |
  `skipped` | `completed`), `visited`, the keys of the steps that have actually
  been on screen, and `recorded`, whether any record exists at all. Skipping ends
  the run exactly as finishing does; the two stay distinguishable because they
  are different facts about a droid. **`recorded` is not redundant with an empty
  `visited`**: a controller configured before this record existed carries no
  record, and only that case may be read as "these answers were given before
  anything could say so". `summaryDone` is whether the builder pressed Done on
  the summary the ended run leaves on Configuration (#371); absent from storage,
  it reads `false`. Which steps EXIST is the browser's, not the
  firmware's — the run is drawn in `data/setup.js` and its list grows, so
  firmware stores the keys it is handed and checks their form alone.
- `wifi`: Device WiFi Settings (ADR 0015) - `provisioned`, `mode` (`client`|`standalone_ap`), `staSsid`, `staPasswordSet`, `apSsid`, `apPasswordSet`, `pendingApply` (true when persisted settings differ from what is currently applied to WiFi hardware - a Staged Network Switch awaiting reboot/restart), `networkRecovery` (true when Network Recovery Mode is the posture this boot entered; see `GET /api/wifi`). Plaintext passwords are never returned.

#### Example request

```bash
curl -s http://artoo.local/api/config
```

#### Example response (abridged)

```json
{"drive":{"speedLimitMax":600,"speedPreset":"normal","webDriveTimeoutMs":500,"stationary":false},"rc":{"inputMode":"dual_sbus","member":"hotrc_ds650","sbusTimeoutMs":300,"sbus":{"recvCh2":false},"activeInputMode":"dual_sbus"},"components":{"domeRotation":{"enabled":true,"label":"DOME"},"drive":{"enabled":true,"label":"S1"}},"domeRotation":{"neutralUs":1500,"minPulseUs":1000,"maxPulseUs":2000,"speedLimitPct":100},"protoR2link":{"wifiPeerIp":""},"servo":{"cadenceFloorMs":450,"cadenceFloorSource":"dome"},"system":{"logLevel":2}}
```

### POST /api/config

Updates supported config fields and persists to NVS.

- Supported form fields include:
- drive: `speedLimitMax(0..600)`, `speedPresetSlow(0..600)`, `speedPresetNormal(0..600)`, `speedPresetTurbo(0..600)`, `webDriveTimeoutMs(100..5000)`, `stationary(bool)`
- drive (Smooth Drive, ms, default `0`): `timeToSpeedMs(0..5000)` (from stop to the speed limit), `timeToStopMs(0..2000)` (from the speed limit to stop, once the stick or the browser asks for zero), `timeToFullTurnMs(0..3000)` (from straight ahead to full steering, either way). Speed's two times are a full sweep of the live speed limit and the time to full turn a full sweep of the steering range below, applied above every Foot Drive to radio and browser driving alike; 0 makes that move immediate, so with all three 0, and the steering limit and curve below at `100` and `0`, the feet are sent exactly what was asked for. A reversal slows to zero on the time to stop, then speeds up the other way on the time to speed. Never ramped: the estop, any failsafe, no valid drive source and every commanded stop, which give zero on that frame, after which driving starts from zero (`docs/failsafe.md`). A lowered speed limit applies on the next frame. Immediate; `driveSpeed` and `driveSteer` in `/api/status` report the ramped values.
- drive (Smooth Drive, %): `steeringLimitPct(10..100)`, default `100`: full steering as a percentage of the live speed limit, rounded and never below 1; the steer command is scaled into that range, not cut off at it, so full stick gives the whole range, and speed is unchanged. `responseCurvePct(0..100)`, default `0` (linear): softens speed and steer around the stick's center, each over its own range, and still gives full output at full stick, the same both ways. The browser's direction buttons send a fixed command, which is part of the stick's range, so a softer curve makes them slower too. The order is the clamp to the speed limit, the steering limit, the curve, then the times above. At `100` and `0` the command is untouched; one set of values serves all three speed presets. Immediate.
  The Console's `drive.config.time-to-speed`, `time-to-stop`, `time-to-full-turn`, `steering-limit` and `response-curve` set the same five values.
- drive (Foot Mixer, bool, default `false`): `footReverseLeft`, `footReverseRight`, `footSwap`. For a Foot Drive that cannot mix speed and steer itself (Flipsky Mini V6 MK5, Sabertooth 2x32): the droid sends `speed + steer` to the left foot and `speed - steer` to the right, each held to the speed limit, then swaps the two when `footSwap` is set, then reverses the left and right outputs as set. Swap comes first, so `footReverseLeft` always acts on what ends up on the left. Present on every board that can carry a Flipsky Mini V6 MK5 or a Sabertooth (both boards today); elsewhere they would be absent from GET and a POST naming one refused. Those backends read them on every drive frame; a hoverboard mixes for itself and ignores all three.
- servo: `cadenceFloorMs(50..5000)` — the Cadence Floor: the least time, in ms, between two body Outputs the droid starts itself (back to centre, the power-up pass, a pose, a Gesture, a flutter's legs). Steps an author wrote keep their own timing. The default, 450, is the dome's measured figure; nobody has measured the body's. Takes effect from the next move. The Console's `servo.config.cadence-floor` sets the same value. GET also reads `servo.cadenceFloorSource`: `dome` while the value is the dome's figure, `builder` once another has been set. It is a reading, ignored on POST.
- system: `logLevel(1..4|error|warning|info|debug)` — 1 Error, 2 Warning, 3 Info, 4 Debug; the words are taken as well as the numbers, at every door (the Console's `system.config.log-level` takes the same), and GET always reads the number. Emission changes immediately; the log ring's depth follows the saved level at the next reboot.
- rc: `rcInputMode(standard_pwm|single_sbus|dual_sbus|elrs|not_fitted)` (`elrs`: ELRS is roadmap, so a request that would change the mode to `elrs` is refused (400, `rcInputMode elrs is not read by this firmware yet`); a droid that stored it earlier keeps it, may state it again, and its RC path behaves as with no receiver. `not_fitted`: no Radio Controller at all, a droid driven from the web alone; storing it also clears `rcMember` and sets `enableRcCh1`..`enableRcCh6` false, each unless the same request states it, and the RC path starts nothing, so the SBUS boot lock and the two radio failsafe layers stand down), `rcMember` (the RC Radio: a Radio Controller registry id), `sbusTimeoutMs(50..1000)`, `sbusRecvCh2(bool)`
- components (bool): `enableDomeRotation`, `enableRcCh1..6`, `enableDrive`, `enableAudio`, `enableProtoR2link`.
  `enableArm1`, `enableArm2`, `enableAux1`, `enableAux2` and `enableAux3` name the
  Outputs' wired ticks, and **every write of one is refused**, `400` with `field`
  the name and `reason` `conflict`: a tick follows the Parts on its Output (an
  Output with a Part on it is wired, one with none is free, #411), so the Parts
  are the only way to set it
- components (Component Member): `soundMember` — a Component Registry part id
  (`dy_sv5w`, `mp3_trigger`, `chirp`), from the `sound` category of
  `GET /api/identity/components`. Only a `supported` sound part this image
  carries a driver for is accepted; anything else is `400`
  `{"ok":false,"error":"soundMember is not a sound module this firmware can drive"}`.
  Independent of `enableAudio`: the toggle says a sound module is fitted, the
  member says which product it is. Saved immediately, **takes effect at the next
  reboot** like a component toggle. Configuration writes it; "not fitted" is
  `enableAudio=false` (#369).
- components (Component Member): `bodyServoMember` — the body servo controller,
  a Component Registry part id from the `body_servo_controller` category:
  `esp32_gpio_ledc` (the board's GPIO, the default) or `pca9685`. Anything else
  is `400` `{"ok":false,"error":"bodyServoMember is not a body servo controller this firmware can drive"}`.
  Choosing `pca9685` **adds** the expander's sixteen Outputs, `pca:0`..`pca:15`,
  beside the board's own, which keep working (#444). Saved immediately, **takes
  effect at the next reboot**. Configuration writes it.
- components (Component Member): `footDriveMember` — the Foot Drive, a Component
  Registry part id from the `foot_drive` category: `hoverboard` (the default),
  `flipsky_vesc` (two Flipsky Mini V6 MK5 ESCs, one per foot, mixed by the
  Foot Mixer, on R/C pulse or VESC UART as `footDriveProtocol` says) or
  `sabertooth_2x32` (a Sabertooth 2x32 or 2x25 V2 in packet serial, mixed by
  the Foot Mixer, at the rate `footDriveBaud` says). `flipsky_vesc` on
  `firebeetle2` only; on `artoo_esp32` the choice is the hoverboard or the
  Sabertooth. Anything else is `400`
  `{"ok":false,"error":"footDriveMember is not a foot drive this firmware can drive"}`.
  While a `syren10` shares the Sabertooth's wire (`domeRotationProtocol`
  `de_packet_serial`, saved), anything but `sabertooth_2x32` is saved and
  moves it to the dome pin: the same request stores `domeRotationProtocol`
  `rc_pwm` (#607). Nothing is refused unless the same request sends
  `domeRotationMember` or `domeRotationProtocol` (below); the builder rewires
  the SyRen. `sabertooth_2x32` beside that SyRen with a `footDriveBaud` above
  `38400` - sent, else saved - is `400` with `field` `footDriveMember` and
  `reason` `conflict` (#612):
  `{"ok":false,"error":"A SyRen 10 cannot hear faster than 38400 baud. Set the Sabertooth's baud to 38400 or slower first."}`.
  Saved immediately, **takes effect at the next reboot**: DriveTask runs one
  Foot Drive for the whole boot, and a stored value an image cannot drive boots
  the hoverboard.
- components (Component Member): `domeRotationMember` — the Dome Rotation
  product (#572), a Component Registry part id from the `dome_rotation`
  category: `isdt_esc70` (the default; a Dome ESC, the R/C pulse on the dome
  pin) or `syren10` (a SyRen 10, wired as `domeRotationProtocol` says), on both
  boards. Any other value is
  `400` `{"ok":false,"error":"domeRotationMember is not a dome rotation product this firmware can drive"}`.
  Saved immediately, **takes effect at the next reboot**: the Dome Rotation
  task runs one product for the whole boot, and a stored value an image cannot
  drive boots the ISDT ESC70.
- components: `domeRotationProtocol(de_packet_serial|rc_pwm)` — how the SyRen
  10 is wired (#607): `de_packet_serial` (the default) shares the Sabertooth's
  wire, packet serial at address 129; `rc_pwm` is its own signal wire on the
  dome pin, R/C mode, which runs the ISDT ESC70's R/C pulse and its pulse
  calibration under the SyRen's name, with any Foot Drive. A droid that stored
  `syren10` before this Setting existed reads `de_packet_serial`. The ISDT
  ESC70 ignores it. Declared on both boards, like `domeRotationMember`.
  A request that sends `domeRotationMember` or `domeRotationProtocol` and
  leaves a `syren10` on `de_packet_serial` beside a Foot Drive that is not
  `sabertooth_2x32` - each sent, else saved - is `400` with `field`
  `domeRotationProtocol` (else `domeRotationMember`, whichever was sent) and
  `reason` `conflict`:
  `{"ok":false,"error":"The SyRen 10 can share the Sabertooth's wire only when the Foot Drive is a Sabertooth. Wire it to the dome pin instead."}`.
  The same sharing pair beside a `footDriveBaud` above `38400` - sent, else
  saved - is `400` with `field` `domeRotationProtocol` (else
  `domeRotationMember`, whichever was sent) and `reason` `conflict` (#585):
  `{"ok":false,"error":"A SyRen 10 cannot hear faster than 38400 baud. Set the Sabertooth's baud to 38400 or slower first."}`.
  A SyRen 10 on the dome pin hears no baud and is never refused for one.
  Saved immediately, **takes effect at the next reboot**. A `syren10` saved on
  `de_packet_serial` beside a Foot Drive this image cannot carry it with, or
  beside a `footDriveBaud` above `38400` saved before the refusal above
  existed, boots on the dome pin and logs which; the saved Settings are left
  as they are (#612).
- components: `footDriveProtocol(rc_pwm|vesc_uart)` — how a Flipsky Mini V6 MK5
  Foot Drive is driven (#544): `rc_pwm` (the default), one R/C pulse per foot
  on the drive lane's two pins, or `vesc_uart`, VESC UART at 115200 baud to the
  left foot's ESC (ESC 1) on the drive lane, with the right foot's ESC (ESC 2)
  reached over a CAN cable from ESC 1 (`COMM_FORWARD_CAN`). Both send duty; the
  ESCs' app must be set in VESC Tool to match (PPM, or an app that starts the
  UART). The hoverboard ignores it. Declared on `firebeetle2` only, the one
  board that carries the Flipsky Mini V6 MK5. Saved immediately, **takes effect at the next reboot**.
- components: `footDriveEsc2CanId(0..255)` — ESC 2's CAN id over VESC UART
  (#544). `255`, the default, finds it at start: ESC 1 is asked which ids
  answer on CAN (`COMM_PING_CAN`, a few seconds), and exactly one id is ESC 2.
  If none answers, ESC 1 is asked again for about 10 s from the first ask,
  since ESC 2 may start after ESC 1 (#545). If none has answered by then, or
  more than one does at any time (a dual-motor ESC 1 lists its own second
  motor), the droid refuses to drive - ESC 1 is held at zero and ESC 2 is sent
  nothing, throughout the asking too - and the log says why; setting the id
  here is the way past it. `0`..`254` uses
  that id without asking. Either way, both feet are held at zero until both
  ESCs answer the droid's telemetry reads, and again whenever either has not
  answered for 600 ms; both ESCs answering, they drive again (#555). While
  held, `driveSpeed` and `driveSteer` in `/api/status` read 0, and Smooth
  Drive ramps from zero once the hold ends (#630). Declared
  on `firebeetle2` only. Takes effect at the next reboot.
- components: `footDrivePolePairs(1..64)` — the Flipsky Mini V6 MK5 motors'
  pole pairs over VESC UART (#547), default 15 (a hoverboard hub motor). The
  ESCs report electrical RPM; wheel RPM in the drive feedback is that divided
  by this number, so set it to the motor's own count, as in VESC Tool.
  Declared on `firebeetle2` only. Takes effect at once.
- components: `footDriveMaxDutyPct(5..100)` — the Flipsky Mini V6 MK5's
  Maximum duty over VESC UART, in percent (#629), default 100. Each foot's duty
  is scaled by it after the Foot Mixer, both ESCs alike: a foot command of 600
  at 40 goes out as 24 % duty. On R/C PWM the ESC stretches full input to its
  own maximum duty (`l_max_duty`), while over VESC UART the duty sent is
  absolute and `l_max_duty` only caps it; set this to the ESC's value and a
  speed preset gives close to the same speed on either connection (the ESC's
  input deadband takes a little more off on R/C PWM). It only lowers a duty: a
  zero stays zero, and 100 sends the duty as before the Setting existed. The
  speed cap and the Drive Shaper are not changed by it, and neither is the
  wheel speed read back, which comes from the motors' RPM. Ignored on R/C PWM.
  Declared on `firebeetle2` only. Takes effect at once. The Console's
  `drive.config.maximum-duty` sets the same value.
- components: `footDriveBaud(9600|19200|38400|115200)` — the rate the
  Sabertooth Foot Drive's UART opens at (#578), for a Sabertooth set to a rate
  other than its factory 9600, the default. `115200` exists only on a 2x32.
  Taken as a word or a number. It matches the droid to the controller and
  nothing more: the droid never sends command 15 and never writes the
  controller's own baud (#562), which is set in DEScribe or with the
  controller's DIP switches or tool. `2400` is not offered, because it cannot
  carry a 50 Hz drive tick; it is refused like any value off the list, `400`
  with `field` `footDriveBaud` and `reason` `out-of-range`. Above `38400`
  while a `syren10` on `de_packet_serial` shares the wire of the
  `sabertooth_2x32` Foot Drive - sent, else saved - is `400`
  with `field` `footDriveBaud` and `reason` `conflict` (#585):
  `{"ok":false,"error":"A SyRen 10 sharing the Sabertooth's wire cannot hear faster than 38400 baud. Pick 38400 or slower, or wire the SyRen to the dome pin first."}`.
  The other Foot Drives ignore it. Declared on both boards, like
  `footDriveMember`.
  Saved immediately, **takes effect at the next reboot**.
- `pcaAddress(64..127)` — the PCA9685's I2C address (`0x40`..`0x7F`, base
  `0x40` plus its address jumpers); default 64 (`0x40`). Takes effect at the
  next reboot. `112`..`115` (`0x70`..`0x73`) are refused, `400` with `field`
  `pcaAddress` and `reason` `conflict`:
  `{"ok":false,"error":"pcaAddress 0x70: 0x70 is answered by every PCA9685, and 0x71-0x73 are kept clear."}`.
  Every PCA9685 on the bus answers `0x70` (LED All Call), so a write meant for
  one board would reach them all; `0x71`..`0x73`, the sub-addresses, are off by
  default and kept clear as a margin.
- droid build (ADR 0047): `domeDesign` + `domeVariant`, and `bodyDesign` +
  `bodyVariant`. Each half is sent as a **pair** — a variant means nothing
  without the design it belongs to — and each must name a design the catalog
  declares at one of that design's own variants (empty for a design with no
  variant set). The two halves are never compared: an MK3 body under an MK4
  dome is an ordinary droid. Anything else is `400`
  `{"ok":false,"error":"domeDesign and domeVariant must be sent together, and
  name a design and one of its own variants"}`.
- droid build: `fittedParts` — the Parts on this droid, as a comma-separated
  list of Part ids. Sent whole; an **empty** value is a real answer (a droid
  with nothing fitted yet) while omitting the field says the request is not
  about the Fitted Parts. An id the build does not model is `400`
  `{"ok":false,"error":"fittedParts names a Part this build does not model"}`.
  This is a form check and not a narrowing: a Part outside `fittedParts` is
  still legal to author, save and wire.
- guided setup (#351): `guidedSetupRun` — `not-run`, `skipped` or `completed`;
  anything else is `400` `{"ok":false,"error":"guidedSetupRun must be not-run,
  skipped or completed"}`. And `guidedSetupVisited` — the step keys that have
  been on screen, as a comma-separated list, sent **whole** rather than one at a
  time. An empty value, or `-`, is a real answer (the run has been drawn and has
  shown nothing yet); omitting the field says the request is not about the
  record. A key is at most 12 characters of `a-z`, `0-9` and `_`, and anything
  else is `400` rather than dropped — a shortened record would report a step the
  builder *was* shown as one they never were. The two fields are independent:
  marking a step visited says nothing about whether the run has ended, and
  ending the run says nothing about which steps were shown. And
  `guidedSetupSummaryDone` — `true` or `false`, anything else `400`
  `{"ok":false,"error":"guidedSetupSummaryDone must be true or false"}`; ending a
  run sends `false` so the run that ended has a summary to show (#371).
- Dome Rotation calibration: `domeRotationNeutralUs(1000..2000)`, `domeRotationMinPulseUs(1000..2000)`, `domeRotationMaxPulseUs(1000..2000)`, `domeRotationSpeedLimitPct(0..100)`
  - The three pulse widths must also run `min <= neutral <= max`, judged with
    the stored values for any the request leaves out. A set out of order is
    refused with `400` naming all three (`domeRotationMinPulseUs 1800,
    domeRotationNeutralUs 1500, domeRotationMaxPulseUs 1200: must be min <=
    neutral <= max`): out of order, a stop does not put neutral on the ESC. A set stored
    out of order by an older firmware loads as `1000`/`1500`/`2000`.
- Dome Rotation Smallest turn (#504): `domeRotationSmallestTurnUs(0..1000)` - a
  Dome ESC's distance from neutral, in us, where every non-zero turn starts:
  the pulse is neutral +/- (Smallest turn + |speed| x (the limited half-range -
  Smallest turn)), and a stop is still exactly neutral. Clamped to the limited
  half-range on each side. The Dome Bearing counts nothing at or inside it.
  `0` (the default) is off.
- Dome Rotation Pause before reversing (#504): `domeRotationReversePauseMs(0..2000)` -
  a turn the other way from the last turn on the wire waits until a stop has
  been on the wire this long; from rest it goes at once. It applies to every
  source, and a timed turn that waits ends that much later, so it turns for
  as long as it asked. `0` (the default) is off.
- Dome Rotation random: `domeRotationRndEnable(bool)`, `domeRotationRndSpeedPct(5..100)`, `domeRotationRndPauseMin(1..120)`, `domeRotationRndPauseMax(1..120)`, `domeRotationRndMoveMs(500..10000)`
- Dome Rotation full turn, the Dome Bearing's calibration (#445): `domeRotationFullTurnMs(0..60000)`
  - how long one full turn takes; `domeRotationFullTurnPct(0..100)` - the speed it was
  timed at, as a share of the ESC's full pulse range, not of the speed limit;
  `domeRotationPositiveTurn(unset|cw|ccw)` - which way a positive command turns the
  dome, seen from above. `0` and `unset` are "never recorded", and the bearing
  cannot be believed until all three are set.
- **Renamed in #504, accepted until the next release.** Each Dome Rotation
  field above was named `domeEsc...` before (`enableDomeEsc`,
  `domeEscNeutralUs` ... `domeEscPositiveTurn`), and its GET path
  `domeEsc.<key>` or `components.domeEsc.enabled`. Either old name is still
  taken on input - a form field, a JSON body, the Controller Console's
  `enableDomeEsc=` - and read as the new one; when a request carries both, the
  new name wins. A request that used an old name is answered with `warnings`
  (below), the Console's with a `renamed` field (docs/console-protocol.md
  section 4), and logged. A value refused under an old name is refused as the
  new one: `field` names the new form name (`domeRotationNeutralUs`), whichever
  name or path it came by.
- protoR2link: `protoR2linkWifiPeerIp(valid IPv4 or empty)`
- seq: `standDownSequence(DM:<NAME> or empty)` — the Stand Down Sequence (#451),
  read back on GET as `seq.standDown`. Empty means never chosen, and the
  Dashboard's Stand Down then runs `DM:RESET`. Only the form is checked
  (`DM:[A-Z0-9_]{1,18}`): a Sequence deleted after it was chosen stays chosen.
- servo capture (ADR 0064, the calibration dial): `captureOutput`,
  `captureEnd`, `captureUs` — sent together or not at all. `captureOutput` is
  an Output Address exactly as `GET /api/servo/outputs` spells it (`ledc:3`);
  `captureEnd` is `open`, `centre` or `close`; `captureUs` is the width the
  dial was standing at, `500..2500`. It records **where the builder drove the
  part**, so unlike the typed endpoints above it marks the Output `calibrated`.
  It never touches boot behaviour: finding an endpoint must not be the act that
  makes a panel move at power-up. A captured *end* that would leave `centreUs`
  outside the travel between the two ends **drags the centre to the nearer end
  and keeps it**, rather than refusing the capture — read `centreUs` back to
  see whether it moved. Capturing the centre itself never drags anything. A
  shape error is `400` `{"ok":false,"error":"captureOutput, captureEnd and
  captureUs must be sent together: an Output Address, one of open/centre/close,
  and a width 500..2500"}`.
- servo reverse (ADR 0041): `reverseOutput` — an Output Address, and nothing
  else. The linkage runs the other way, so the Output's two ends trade places.
  **No widths travel with it**: the swap is made on the row from what the row
  holds, so a surface working from a second-old copy of the pair cannot write a
  stale number back, and a reverse can never be a way to type one. It records
  no measurement — a builder saying which way a linkage runs has not measured
  anything — and `centreUs` does not move, because swapping the ends does not
  change the travel between them. Sending it again is a real undo: the stored
  state **is** the pair, and there is no invert flag anywhere. A bad address is
  `400` `{"ok":false,"error":"reverseOutput must be an Output Address"}`.
- **An Output's settings: the row door** (ADR 0068). In a JSON body,
  `outputs` is a list of rows in the shape `GET /api/servo/outputs` reads them,
  one per Output, each named by its `address`; every key a row can set is
  set, and the rest of a row - `name`, `id`, the band, where it was told to be -
  is a reading and is ignored, so a row read by GET can be posted back as it
  stands. This is the one door onto an Output's settings: pages and a restore
  send rows. A form can carry one row too: `outputRow` names its Output Address
  and the row's keys ride beside it by name (`outputRow=ledc:3&ledCount=30`),
  which is how the Controller Console's `aux.config.led-count` writes one; it is
  checked exactly as a row in `outputs` is, and counts against one row per
  Output.
  - `wired`: its wired tick, read and checked but never written: the Parts on
    the Output win, so after the write every board Output's tick follows the
    Parts it holds (#411). A restore's `wired` beside its `parts` therefore
    lands whole. An Output with no tick takes only `true`.
  - `component`: what is on the wire, `none|mg996r|mg90s|rgb`. `rgb` is a
    **Light Type**, not a servo model (ADR 0067): naming it on an Output is
    what says that wire carries a light, and several Outputs may carry one.
  - `ledCount`: `1..255`, only on an Output where a light can go. Read once
    when the strip starts.
  - `throwMs` (`20..10000`), `accelMs` (`1..10000`), `ease`
    (`none|soft|overshoot`), `release` (`0..60000`, `0` for never) and `boot`
    (`limp|home-hold|home-release`): the stored row's own bounds. Takes effect
    on the next move - `release` from the next arrival - and `boot` at the
    next power-up.
  - `openUs`, `centreUs`, `closeUs`: `500..2500`, what any servo takes. What an
    Output **keeps** is bounded by the component fitted to it, so an `mg996r`
    holds 1000..2000 and a width outside that is **clamped** into it, not
    refused - the band can narrow after the ends were recorded, and refusing
    would throw a calibration away. The answer names what it moved
    (`clamped`, below). Without `centreUs`, an unmeasured Output's centre
    follows the midpoint of its ends.
  - `calibrated`: whether the ends were measured, set as stated. A restore is
    the one write that says so; a page records a measurement with the capture
    act.
  - `parts`: the whole Part list, at most four ids this build models,
    replacing the Output's list. A Part a row names comes off the Output it was
    on. One Part named by two rows is refused `conflict`: a Part is on at most
    one Output.
  - Any other row field out of range is refused, with nothing in the request
    applied: `400` `{"ok":false,"error":"ledc:0.throwMs must be 20..10000 ms",
    "field":"ledc:0.throwMs","reason":"out-of-range","accepts":"20..10000"}`.
    A row's field is named `<address>.<key>`. Two rows for one address are
    refused `conflict`; a row with no usable address is refused on `address`.
  - A row for an address this droid has no row for changes nothing.
  - The rows and every other field in the body land in **one Write Window**:
    a refused row leaves the scalars beside it unwritten, and a restore of the
    Configuration lands whole or not at all.
- Part moves (ADR 0050): `movePart`, `movePartFrom`, `movePartTo` — sent
  together or not at all. `movePart` is a Part id this build models;
  `movePartFrom` is the Output the Part is on **now** and `movePartTo` the one
  it is going to, each an Output Address exactly as `GET /api/servo/outputs`
  spells it (`ledc:3`) or `none`. A Part is on at most one Output, so a move
  takes it off the one it was on; an Output may move several Parts, so the
  destination keeps the Parts already on it. Naming the origin is required
  on purpose: a surface can only take a Part off an Output it has read the Part
  on, which is the moment it must tell the builder so before sending (#347). A
  move that changes nothing — the Part is already there — succeeds. After a
  write lands - a move, or a row's `parts` - every board Output's `wired` tick
  is set from the Parts it holds: on for one with a Part, off for one with
  none (an Output with a Part on it is wired, #411). The same happens at every
  start, so a tick stored with no Part is cleared. The tick is read at start,
  so a Part put on a free Output moves from the next start. A shape
  error is `400` `{"ok":false,"error":"movePart, movePartFrom and movePartTo must
  be sent together: a Part this build models, and each end an Output Address or
  none"}`.

- A JSON body is the **GET shape** (ADR 0068): every setting above that
  `GET /api/config` reports can be sent back where GET puts it, so a restore
  posts back what a backup holds. `drive.speedLimitMax`, `rc.member`,
  `rc.sbus.recvCh2`, `components.audio.member`, `components.domeRotation.enabled`,
  `domeRotation.rndMoveMs`, `protoR2link.wifiPeerIp`, `system.logLevel`,
  `droidBuild.fitted` (an array of Part ids), `guidedSetup.visited` (an array of
  step keys) and the rest each reach **the same check** as their form name, so a
  value is refused in the same words and names the form field
  (`"field":"sbusTimeoutMs"`) whichever door it came in by. A key GET carries
  that is a reading rather than a setting - `wifi`, `activeToggles`,
  `drive.speedPreset`, `rc.activeInputMode`, `servo.cadenceFloorSource`, a
  `label`, `activeMember`, `activeProtocol`, `activeFallback`, `fallback`,
  `guidedSetup.recorded` - is ignored, so a whole GET answer can be posted back
  as it stands. A number or a boolean may arrive as JSON or as the text a form
  would carry; an object or list where one value belongs is refused. When a
  field arrives both on the form and in the body, the form's value wins.

- Success: `200` returns full updated config JSON (same shape as GET /api/config).
  When the write stored a recorded width at a different number than it was
  sent, the answer also carries `clamped`: each such Output by its address, and
  under it each width by its row key with the number it holds now,
  `{"ledc:4":{"openUs":2000,"closeUs":1000}}`. A type change that pulls ends
  the request did not name into the new component's band lists those too.
  Absent when nothing was clamped, and never on `GET /api/config`.
  When the request named a renamed Setting by its old name (above), the answer
  also carries `warnings`, one sentence per name:
  `"warnings":["domeEscNeutralUs is now domeRotationNeutralUs; the old name is accepted until the next release"]`
  (an old GET path is answered with the new path). Absent otherwise, and never
  on `GET /api/config`.
  `components.audio` carries `member` (the saved choice) and `activeMember` (the
  module running since the last boot). The two differ exactly while a member
  change is staged and the controller has not rebooted. Beside them,
  `activeMixes` says whether that running module can play a Background Track
  under its vocals (its `AUDIO_CAP_MIXES` bit): `true` on the CHIRP Audio
  Trigger, `false` on a module that plays one sound at a time. Like
  `activeMember` it is a reading, ignored when a GET answer is posted back.
- Errors:
- `400` on invalid value/type or unsupported request with no accepted fields,
  with `field`, `reason` and `accepts` (see "Refusals from a settings write")
- `409` when a Part move cannot land on the table as it stands, with `field`
  and `reason` beside `error` as in "Refusals from a settings write": the Part
  is not on `movePartFrom` (`field` `movePartFrom`, `reason` `conflict`), the
  destination already has as many Parts as it can take (`movePartTo`,
  `conflict`), no Output is addressed at `movePartTo` (`movePartTo`,
  `out-of-range`), or the Part is not one this build models (`movePart`,
  `out-of-range`). **Nothing in the request was applied**, including any other
  field sent beside the move.
- `413` `{"ok":false,"error":"payload too large"}` — a body over 12 KB, which
  the droid does not buffer. A restore's body is the config and each Output's
  settings, well inside it.
- `500` failed persistence or response build/alloc failure
- `503` `{"ok":false,"error":"config write busy"}` — another config writer (the
  Controller Console, or another form POST) held the config write window for
  longer than one second. Nothing was applied; retry.

#### Example request (form)

```bash
curl -s -X POST http://artoo.local/api/config \
  -d 'speedLimitMax=400&webDriveTimeoutMs=750&enableDomeRotation=true&domeRotationNeutralUs=1500'
```

#### Example response (abridged)

```json
{"drive":{"speedLimitMax":400,"webDriveTimeoutMs":750},"components":{"domeRotation":{"enabled":true}},"domeRotation":{"neutralUs":1500},"protoR2link":{"wifiPeerIp":""}}
```

#### Example request (json)

```bash
curl -s -X POST http://artoo.local/api/config \
  -H 'Content-Type: application/json' \
  -d '{"rc":{"sbusTimeoutMs":300,"sbus":{"recvCh2":false}},"protoR2link":{"wifiPeerIp":"10.0.0.50"},"outputs":[{"address":"ledc:4","component":"rgb","ledCount":24}]}'
```

#### Example response (abridged)

```json
{"rc":{"sbusTimeoutMs":300,"sbus":{"recvCh2":false}},"protoR2link":{"wifiPeerIp":"10.0.0.50"}}
```

#### Example response (json, refused)

```json
{"ok":false,"error":"sbusTimeoutMs must be 50..1000","field":"sbusTimeoutMs","reason":"out-of-range","accepts":"50..1000"}
```

### GET /api/rc/map

Returns channel-centric map.

- Success: `200`
- Response shape:

```json
{
  "mode": "dual_sbus",
  "map": [
    { "source": "sbus1", "channel": 1, "action": "drive_speed" },
    { "source": "sbus1", "channel": 2, "action": "drive_steer" },
    { "source": "sbus2", "channel": 6, "action": "sound_rand_humming" },
    { "source": "sbus2", "channel": 7, "action": "seq", "payload": "31" }
  ],
  "capacity": { "total": 14, "used": 4 }
}
```

- `source` is a radio source (`pwm`, `sbus1`, `sbus2`) or a droid condition,
  which makes the entry a Reaction (ADR 0053): the droid fires the action
  itself when the condition happens, with or without a radio.

| `source` | Condition | `channel` | `threshold` |
|---|---|---|---|
| `speed` | drive speed at or over the threshold | `1` | drive units, `1..1000` |
| `hstop` | a hard stop: the drive drops to zero from at least the threshold; with Smooth Drive on, a let-go stick eases to zero, so the last drop to zero is from a lower speed and the threshold may need lowering to still catch it. A zero from lost contact is not a stop, here or for `rest`: a lost radio, a browser gone quiet, the Foot Drive holding the feet | `1` | drive units, `1..1000` |
| `rest` | the drive has been at rest this long | `1` | tenths of a second, `1..600` |
| `track` | the sound module starts a track | `1` | none (`0`) |
| `wspeed` | one wheel's reported speed at or over the threshold | `1` left, `2` right | RPM, `1..1000` |
| `wamps` | one wheel's reported current at or over the threshold | `1` left, `2` right | A x 100, `1..5000` |

- A Reaction entry also carries `threshold` and `quietS`, the seconds it stays
  quiet after firing (`1..3600`).
- `receivers`: which RC Receivers a map for the receiver type the droid has
  saved may bind (`read`), which of those the drive may use (`drive`), and
  which carry a cue or a puppet string (`cues`; PWM carries none), by the rules
  `POST /api/rc/map` applies (ADR 0070):
  `{"read":["sbus1","sbus2"],"drive":["sbus1"],"cues":["sbus1","sbus2"]}` for
  two SBUS receivers, all three empty with no radio fitted. A Reaction is the
  droid's own and needs no receiver.
- An entry the droid does not read carries `"read": false`: a binding stored
  before a rule of `POST /api/rc/map` existed, which a save for the receiver
  type the droid has saved would now refuse (ADR 0070). It stays still. A client
  leaves it out of the map it posts back, or the droid refuses that map whole.
  `read` says what the droid reads now (ADR 0070, amended 2026-10-10). The
  drive moves on both sticks or neither, so when one drive axis is refused,
  unbound or not read, both are marked: the refused axis with its own refusal
  (a drive split across receivers on the axis a save would refuse), the other
  with `field` `map.drive`, `reason` `conflict`. An entry marked `map.drive`
  alone is not refused by a save: a client posts it back, so mending its
  partner brings the pair back. Two entries on one control (one RC Channel, one
  Part on two puppet strings, or a toggle or `op_mode` bound twice on a
  radio), which a save cut short by a power loss can leave, are both marked,
  with the conflict a save would refuse them for. An axis marked for its ends
  alone (`field` `calibration.*`) is mended by posting it back without them:
  the droid then starts it from the default ends.
  Beside `read` it carries the refusal a save would give it as data: `field`,
  `reason` and, where one applies, `accepts`, as `POST /api/rc/map` refuses:
  `{"source":"sbus2","channel":1,"action":"dome_speed","read":false,"field":"map.source","reason":"out-of-range","accepts":"sbus1"}`
- The drive and dome axes listed are those the droid reads: a save stores each
  axis for both a PWM receiver and an SBUS one, and the droid reads the PWM
  copy on `standard_pwm` and the SBUS copy on every other type. An axis whose
  copy for the saved type is unbound is left out of `map`, even when the other
  copy holds a binding, because the droid moves nothing from it (ADR 0070,
  amended 2026-10-10).

#### Example request

```bash
curl -s http://artoo.local/api/rc/map
```

#### Example response

```json
{"mode":"dual_sbus","map":[{"source":"sbus1","channel":1,"action":"drive_speed"},{"source":"sbus1","channel":2,"action":"drive_steer"}],"capacity":{"total":14,"used":2}}
```

### POST /api/rc/map

Replaces entire RC map.

- Body: JSON only via `plain` body param
- Required shape:

```json
{
  "map": [
    { "source": "sbus1", "channel": 1, "action": "drive_speed" },
    { "source": "sbus2", "channel": 6, "action": "sound_rand_humming" }
  ]
}
```

- Validation rules (enforced):
- `map` must be array of objects
- each entry needs valid `source`, `channel`, `action`
- no duplicate `source+channel`
- no duplicate backbone action: `drive_speed`, `drive_steer`, `dome_speed`
- `drive_speed` and `drive_steer` on the same `source`: the two are read from one
  frame of one receiver, so a map that splits them is refused
  (`drive speed and steer must be on the same receiver`), and that `source` is
  not `sbus2`: only SBUS1, the drive receiver, carries the drive watchdog and the
  hardware-failsafe stop (`drive reads SBUS1, the drive receiver`)
- source/channel must match allowed ranges by source
- the map is for the receiver type the droid has saved (`rc.inputMode`, which
  may differ from the one it runs until a restart): `standard_pwm` reads `pwm`,
  `single_sbus` reads `sbus1` on whichever header it is wired to, `dual_sbus`
  reads `sbus1` and `sbus2`, and `elrs` and `not_fitted` read none. An entry on
  a source the type does not read is refused (`the RC Receiver type does not
  read this source`). A Reaction is the droid's own and is taken under any type
- `pwm` carries only `drive_speed`, `drive_steer` and `dome_speed`: the RC Map's
  cue slots are not read on PWM (`PWM carries only the drive and dome axes`)
- an axis (`drive_speed`, `drive_steer`, `dome_speed`) sits on a stick channel,
  `pwm` 1-6 or `sbus1`/`sbus2` 1-16, never CH17/CH18, which are on/off (`an
  axis needs a stick channel`)
- every axis the map binds, on the calibration it keeps or the one `calibration`
  sends, has `min < center < max` and a deadband narrower than each side of the
  centre (`calibration leaves no travel past the deadband`)
- these are the rules the droid reads a stored map by too (ADR 0070): a binding
  stored before a rule existed that breaks one is not read, and stays still
- `dome.action.sequence` payload must be valid `DM:NAME` format
- a `seq` payload is a body sequence by its two digits, `30`-`36`, and a `cmd`
  payload starts with `:`, `$` or `#`: the dispatcher sends nothing else, so a
  binding with another payload would fire nothing (`field` `map.payload`)
- a droid-condition `source` (a Reaction) takes any trigger action except
  `estop`, `op_mode` and `speed_preset_cycle`, and never an axis action
  (`drive_speed`, `drive_steer`, `dome_speed`, `puppet_part`)
- `puppet_part` (a puppet string, #442) takes a `payload` that is a Droid
  Parts Catalog Part id (`bodyPanel1`), never an Output Address, and only an
  SBUS stick channel (`sbus1`/`sbus2`, channel 1-16): CH17/CH18 are on/off,
  and on `pwm` a string is a cue PWM does not carry
- one Part has one string: a map naming one Part on two `puppet_part` entries
  is refused
- a map holds at most eleven trigger bindings, whatever they fire: a twelfth
  is refused (`conflict: map exceeds capacity`, field `map`). An arm or aux
  toggle or `op_mode` on a radio is bound once (`conflict: arm1_toggle mapped
  more than once`, field `map.action`); a Reaction is not held to it
- a Reaction's `threshold` and `quietS` are optional: one left out keeps what
  the stored Reaction on that condition holds, or takes its default
- optional `calibration` object beside `map` (#389), keyed by axis
  (`drive_speed`, `drive_steer`, `dome_speed`), each `{ "min", "center", "max",
  "reverse" }`, every field optional: one left out keeps what the axis holds.
  Raw values are 0-2047 on SBUS and 900-2100 on PWM, with `min < center < max`
  and the axis's stored deadband narrower than each side of the centre.
  An axis the same `map` does not bind cannot be calibrated. Without
  `calibration` an axis keeps its stored calibration, as before:
  `{"map":[...],"calibration":{"drive_steer":{"min":255,"center":1472,"max":1919,"reverse":true}}}`
- Success: `200` `{"ok":true}`
- Errors:
- `400` with `{"ok":false,"error":"..."}`, an optional `entry` object echoing
  the entry the refusal is about, and `field`, `reason` and `accepts` as in
  "Refusals from a settings write". `field` is the request field: `plain` (a
  body that is not JSON), `map` (the map itself: missing, not an array of
  objects, or no room for one more), `map.source`,
  `map.channel`, `map.action`, `map.payload`, `map.threshold`, `map.quietS`,
  `calibration` (the object, or an axis in it the map does not bind), or
  `calibration.<key>` with `<key>` one of `min`, `center`, `max`, `reverse`
  and `deadband` (a stored dead zone the ends leave no travel past); the axis
  is the one whose map entry the refusal echoes. A rule between two values is
  a `conflict` and names the second one: a drive split across receivers names
  the steer's `map.source`, a calibration out of order its `center`:
  `{"ok":false,"error":"drive reads SBUS1, the drive receiver","field":"map.source","reason":"out-of-range","accepts":"sbus1","entry":{"source":"sbus2","channel":1,"action":"drive_speed"}}`
- `500` `{"ok":false,"error":"failed to persist config"}`
- `503` `{"ok":false,"error":"config write busy"}` — another config writer held
  the config write window; nothing was applied

#### Example request

```bash
curl -s -X POST http://artoo.local/api/rc/map \
  -H 'Content-Type: application/json' \
  -d '{"map":[{"source":"sbus1","channel":1,"action":"drive_speed"},{"source":"sbus1","channel":2,"action":"drive_steer"}]}'
```

#### Example response

```json
{"ok":true}
```

### GET /api/rc

Returns live RC diagnostics snapshot.

- Success: `200`
- Response includes:
- `mode`, `updatedMs`
- `sources` map (`enabled`, `linked`, `ageMs`, `lostFrames`, `failsafe`); `sbus1` and
  `sbus2` also carry `framesPerSecond` (frames decoded in the last second) and
  `decodeFails` (frames the decoder rejected since boot). A single SBUS receiver
  is `sbus1` on either header (`sbusRecvCh2` picks the header only).
- `rawDigital` (`sbus1`, `sbus2`): `[CH17, CH18]` on/off for each receiver whose
  `raw` array is reported, whatever binds them
- `driveAwaitingCentre`: `true` while RC drive is held at zero because the drive
  sticks have not both been at centre since boot. A trigger resting at an end of
  its travel keeps it `true`.
- `channels` analog array (with normalized/mapped/deadband/reverse)
- `digital` action map (`activeSource`, `bindingChannel`, `pressed`)
- `pressed`: for each RC Channel an SBUS cue is bound to, keyed `sbus1:5`,
  whether the droid reads it as pressed - by that binding's own calibration, or
  CH17/CH18's on/off bit (ADR 0070). Only a cue the droid reads, on a receiver
  it has heard, is there; a puppet string is a stick, not a press:
  `"pressed":{"sbus1:5":true,"sbus1:17":false}`
- `mappingProfile.channels` calibration values (`min`, `center`, `max`, `deadband`, `reverse`)
- `raw` arrays (`sbus1`, `sbus2`, `pwm`) when available
- `reactions` array, one entry per Reaction (a map entry whose `source` is a
  droid condition): `source`, `channel`, `state` (`ready`, `held`, `waiting`
  or `not-in-this-build`), `reason` when it is not ready (`estop`, `sleep`,
  `radio-lost`; `feedback-stale`, `no-play-state`; `no-feedback`,
  `no-current`), `fires` - the firings the droid carried out, not the ones it
  refused or could not queue - and `refusedWhileDriving`, the times it was held
  back because firing would have opened a body Part while the droid was
  driving. The droid is driving while the drive output is not zero, while a
  wheel reports turning, and for 1.5 s after the output reaches zero. Counts
  restart when the Reaction is edited, when a restore or a factory reset moves
  it to another place, when it is read again after the RC Map's rules left it
  still, and at boot; a save that leaves it unchanged keeps them.
- Errors: `500` `{"ok":false,"error":"rc json build failed"}`, or `payload too large` /
  `response buffer alloc failed` from the buffered send (no stream)

#### Example request

```bash
curl -s http://artoo.local/api/rc
```

#### Example response (abridged)

```json
{"mode":"dual_sbus","updatedMs":123456,"sources":{"sbus1":{"enabled":true,"linked":true,"ageMs":12,"lostFrames":0,"failsafe":false,"framesPerSecond":71,"decodeFails":3}},"driveAwaitingCentre":false,"channels":[{"id":1,"name":"driveSpeed","type":"analog","activeSource":"sbus1","bindingChannel":1,"raw":1010,"rawUs":1512,"normalized":0.021,"mapped":0.021,"inDeadband":false,"reverse":false}],"digital":{"arm1":{"activeSource":"sbus2","bindingChannel":17,"pressed":true}},"mappingProfile":{"version":1,"channels":{"driveSpeed":{"source":"sbus1","channel":1,"min":172,"center":992,"max":1811,"deadband":0,"reverse":false}}}}
```

### POST /api/rc/debug

Sets RC debug mode.

- Body: JSON `{ "enabled": true|false }`
- Max payload size: 128 bytes
- Success: `200` `{"ok":true}`
- Errors:
- `413` `{"ok":false,"error":"payload too large"}` for an empty body or one over 128 bytes
- `400` `{"ok":false,"error":"invalid json"}`, also for a form-encoded body

#### Example request

```bash
curl -s -X POST http://artoo.local/api/rc/debug \
  -H 'Content-Type: application/json' \
  -d '{"enabled":true}'
```

#### Example response

```json
{"ok":true}
```

## Action Registry

### GET /api/actions

Returns all bindable actions.

- Success: `200` array of objects with:
- `id`, `name`, `display_name`, `domain`, `description`
- An action about one Output (the `*_toggle` tokens) is named by what the
  running board prints beside that Output: `servo.action.toggle-aux1` is
  `"display_name":"ARM3 Toggle"` on the Artoo PCB and `"GPIO 4 Toggle"` on the
  FireBeetle 2. The `token` (`aux1_toggle`) is an id and is the same on both.
- `safety_critical`, `testable`, `one_shot`, `token`
- `rc_input`: `stick` for an action that reads a stick in proportion (the three
  axes and `puppet_part`), `switch` for one fired by a press; `reaction`: whether
  a Reaction may fire it. These are the rules `POST /api/rc/map` applies (ADR
  0070): a stick action takes a stick channel, and a Reaction takes only an
  action whose `reaction` is true
- `board_capability`, `build_flag`: nullable compile-time requirements; `null`
  means the action is universal for that tier
- Error: `500` response stream allocation failure

#### Example request

```bash
curl -s http://artoo.local/api/actions
```

#### Example response (abridged)

```json
[{"id":1,"name":"drive.action.speed","display_name":"Speed","domain":"drive","description":"Forward/reverse drive speed (analog axis)","safety_critical":false,"board_capability":null,"build_flag":null,"testable":false,"one_shot":false,"rc_input":"stick","reaction":false,"token":"drive_speed"}]
```

### POST /api/actions/test

Dispatches one test action through the same dispatch core the RC trigger
path and the Controller Console share (`dispatchRcTriggerActionTest()`,
`SRC_WEB_API`; #220, ADR 0036), and reports what actually happened.

- Input options:
- Form field: `token`
- JSON body: `{ "token": "..." }`
- Success: `200` `{"ok":<bool>,"outcome":"...","token":"...","domain":"..."}`
- `ok`/`outcome` report the real dispatch result, not merely that the request
  reached the guard: `ok:true` only when `outcome` is `queued` (the owning
  queue accepted it). `outcome` is one of:
  - `queued` - accepted; `ok:true`
  - `queue-full` - an owning queue could not accept it; `ok:false`
  - `unavailable` - the action produced no dispatchable effect right now
    (e.g. an unconfigured sound-category range); `ok:false`
- Errors (guard refused the request before any dispatch was attempted):
- `400` invalid json/token
- `403` `safety_critical_blocked`
- `423` `web_control_disabled`
- `422` `action_not_testable`
- `500` response stream allocation failure

#### Example request (form)

```bash
curl -s -X POST http://artoo.local/api/actions/test \
  -d 'token=sound_rand_humming'
```

#### Example response

```json
{"ok":true,"outcome":"queued","token":"sound_rand_humming","domain":"sound"}
```

#### Example request (json)

```bash
curl -s -X POST http://artoo.local/api/actions/test \
  -H 'Content-Type: application/json' \
  -d '{"token":"sound_rand_humming"}'
```

#### Example response

```json
{"ok":true,"outcome":"queued","token":"sound_rand_humming","domain":"sound"}
```

## Controller Console

### POST /api/console

The browser adapter for the Controller Console (ADR 0036) — the same command
processor a serial terminal drives, over HTTP. See
[console.md](console.md) for the command language and
[console-protocol.md](console-protocol.md) for the full record format. This is
the endpoint the Dashboard's Console command box calls.

- Input: form field `command`, or JSON body `{ "command": "..." }`.
- Success: `200` `{"records":[...]}` — one object per Console Record, each
  carrying `id` and `type` (`begin` | `field` | `item` | `result` | `end`)
  plus the fields that record type carries (`operation` on `begin`;
  `name`/`value` on `field`; `value` on `item`; `status`/`outcome`/`reason`
  on `result`/`end` — `reason` is present only when there is one).
- `system.status.logs` is the one command whose record set can run past what
  this endpoint holds in memory: when the log ring has more lines than fit,
  the response keeps the newest lines and adds `"truncated":true` to the
  envelope (a JSON field beside `"records"`, not a Console Record field —
  the wire format itself is unchanged). Every other command's answer is
  small enough that this never applies.
- `operations` (with or without `type=`) answers the same shape but is sent
  as a chunked response rather than assembled in memory first, because the
  full catalog is larger than this endpoint's normal response buffer. This
  is invisible to a normal HTTP client — the body is the same
  `{"records":[...]}` shape either way.
- Errors:
  - `400` `{"ok":false,"error":"missing command"}` — JSON body had no
    string `command` field
  - `400` `{"ok":false,"error":"command too long"}` — JSON body's `command`
    was 256 bytes or more (form-encoded submissions past this length are
    answered on the `200` path instead, as a normal `result` record with
    `reason=line-too-long` — this is what the dashboard's command box
    actually sends)
  - `400` `{"ok":false,"error":"invalid json body"}` — body did not parse
    as JSON
  - `400` `{"ok":false,"error":"empty command"}` — no command supplied at
    all
  - `500` `{"ok":false,"error":"response too large for this adapter"}` —
    a non-`operations` command produced more records or record data than
    this endpoint's bounded response can hold
  - `500` `{"ok":false,"error":"response alloc failed"}` / `{"ok":false,"error":"response too large"}` —
    response-stream allocation failure
  - `500` `{"ok":false,"error":"request scratch unavailable"}` - the request
    scratch this endpoint borrows was not available

#### Example request (form)

```bash
curl -s -X POST http://artoo.local/api/console -d 'command=system.status.health'
```

#### Example response (abridged)

```json
{"records":[{"id":9,"type":"begin","operation":"system.status.health"},{"id":9,"type":"field","name":"estop","value":"false"},{"id":9,"type":"field","name":"heapFree","value":"42120"},{"id":9,"type":"end","status":"ok","outcome":"completed"}]}
```

#### Example request (json)

```bash
curl -s -X POST http://artoo.local/api/console \
  -H 'Content-Type: application/json' \
  -d '{"command":"sound.action.random-humming"}'
```

#### Example response

```json
{"records":[{"id":10,"type":"result","status":"ok","outcome":"queued"}]}
```

(Requires Web control enabled — see [console.md](console.md#web-control-what-actions-need)
— otherwise this answers `{"records":[{"id":10,"type":"result","status":"err","outcome":"blocked","reason":"blocked-by-state"}]}`.)

## Status and Validation

### GET /api/status

Returns controller status snapshot.

- Success: `200`
- Errors:
  - `500` `{"ok":false,"error":"request scratch unavailable"}`
  - `200` `{"ok":false,"error":"status payload overflow"}` when the snapshot did not
    fit its buffer: a `200` that is **not** a status object, so a reader checks
    for `ok:false` before reading fields. The `status` event on `/api/events`
    carries the same fallback body in that case
- Top-level fixed fields include:
- `estop`, `webControlEnabled`, `sbusSignalLost`, `sbusHwFailsafe`, `webDriveExpired`
- `failsafeSource`, `failsafeCount`, `failsafeTriggerMs`, `failsafeZeroMs`, `failsafeTriggerToZeroMs`, `failsafeWatchdogMs`, `failsafeTriggerSource`
- `queueOverflowCount` — non-blocking enqueues that found their queue full,
  summed across every task that enqueues (`logQueueDrop()`). Read it beside
  `failsafeCount` when judging whether the real-time core was degraded across a
  run: both are cumulative since boot, so the evidence is the delta between two
  readings, not the absolute value.
- `driveSpeed`, `driveSteer`, `domeTargetSpeed`, `domeEnabled`.
  `domeTargetSpeed` is the Dome Rotation speed asked for, `-1.0..1.0`, before
  the speed limit
- `domeRotationSentPct` - what Dome Rotation last put on the wire, as a signed
  percentage of its full output after the speed limit, `-100.0..100.0`, one
  decimal. Exactly `0.0` while a stop is on the wire; any turn that goes out
  reads at least `0.1`. Positive turns the way the `domeRotation.positiveTurn`
  Setting names. The droid cannot see the dome move: this is what it sent,
  never what the dome did
- `domeRotationPulseUs` - the RC pulse that went with it, in µs, for a Dome
  ESC; `0` where the Dome Rotation product sends no pulse, and before Dome
  Rotation has written its first one
- `domeBearing` - `believed` or `unknown`, and `domeBearingDeg` - where the dome
  believes it points, degrees from the droid's front clockwise seen from above,
  `0.0..359.9`, or `null` while `unknown`. Integrated from the turns the droid
  commands, never measured; unknown after a boot, an estop, Sleep Mode, a
  cleared turn calibration or (with a SyRen on the Sabertooth's wire) lost
  radio contact until `POST /api/dome/front` (#445, #602).
- `speedLimitMax`, `speedPreset`, `stationary`
- `uptimeMs`, `firmwareVersion`, `fsVersion`, `resetReason`
- `heapFree`, `heapMin`, `heapLargestBlock` — the **Internal Data Heap**
  (`MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`): free bytes, the low-water mark
  since boot, and the largest free block. It leaves out artoo's IRAM-only heap
  and the ESP32-P4's PSRAM, so it is the figure to judge the droid's RAM health
  by. These three keys mean the same on every door: `/api/status`, the
  `status` event, `/api/health` and the Console's `system.status.health`.
- `heapLargest8bit` — the **Buffer Reading**: the largest free
  `MALLOC_CAP_8BIT` block, the largest buffer a request handler could be given
  right now. Admission is judged by it. On the ESP32-P4 it counts PSRAM (a
  `malloc` over 4,096 B can come from there), so it can be megabytes larger
  than `heapLargestBlock`; do not judge heap health by it.
- `failedAllocs` — allocations the heap refused since boot, counted by the IDF
  failed-allocation hook. Reported on every build, production included;
  `/api/profiler` reports the same counter plus the failing request's size,
  capability mask and backtrace, but only exists when `PA_HEAP_PROFILE=1`. ADR
  0017's memory-recovery rule wants this flat across a load wave.
- `sseClients` - registered `/api/events` clients (admission cap is 3);
  `sseClientsPeak` the most at once this boot; `refusedSseCap` streams refused
  because the cap was met; `sseEvicted` streams dropped by the send deadline,
  and `sseEvictAgeMs` milliseconds since the last one (`-1` if none since boot)
- Request admission (`include/web_admission.h`, see
  [page-load-recovery-architecture.md](page-load-recovery-architecture.md)):
  `inflightRequests`, `inflightRequestsPeak` - requests being served now, and
  the most at once; `refusedInflightCap` - refused because the in-flight cap
  was met; `refusedHeapFloor`, `refusedHeapFloorDiag` - refused under the heap
  floor, ordinary and Diagnostic requests counted apart;
  `busyRecoveryPagesServed` - refusals answered with the Busy Recovery Page
  rather than a bare close
- `acceptGuardLastUs`, `acceptGuardMaxUs` - what the connection accept guard
  itself cost, in microseconds: the last run and this boot's longest
- `otaActive`, `otaProgress`, `otaLastError` - an ArduinoOTA (`espota`)
  transfer: running now, its percentage (`255` until one has started this
  boot), and the last error (`none` when there is none). An upload through
  `/upload/firmware` or `/upload/filesystem` does not move them
- `tcpAcceptRejectHeap`, `tcpAcceptRejectRate`, `tcpAcceptRejectAgeMs` —
  accept-guard rejection counters (heap floor / rate pacing) and milliseconds
  since the last rejection (`-1` if none since boot)
- `acceptRejectLargestBlock`, `acceptMinLargestBlockSeen` — Buffer Readings,
  like `heapLargest8bit`: the sample behind the accept guard's last heap-floor
  rejection, and the smallest sample it has taken since boot (`-1` if none)
- Connection lifetime. Counts are cumulative since boot; `httpSocketsOpen`,
  `responseLastMs` and `responseDeadlineAgeMs` are current values; the peaks
  and maxima (`httpSocketsOpenPeak`, `responseMaxMs`, `sendRetryMaxMs`) are
  this boot's highest:
  - `httpSocketsAccepted` — connections admitted
  - `httpSocketsOpen`, `httpSocketsOpenPeak` — admitted sockets open now, and
    the most open at once. Keeping connections alive is only affordable while
    the peak stays inside the server's 10 sockets
  - `httpSocketsUntracked` — admitted sockets the census had no slot to name;
    non-zero means `httpSocketsOpen` is an undercount
  - `httpRequestsServed` — requests admitted. Against `httpSocketsAccepted` it
    is requests per connection: how much the stack reuses a connection
    (ADR 0023)
  - `responseDeadlineClosures`, `responseDeadlineAgeMs` — responses dropped by
    the response-phase deadline, and milliseconds since the last one (`-1` if
    none since boot)
  - `responseLastMs`, `responseMaxMs` — the most recent completed response
    phase and the longest this boot, in milliseconds. The deadline is
    calibrated against the maximum, so it is published on every run (ADR 0024)
  - `sendRetriesWindow`, `sendRetriesMemory`, `sendRetryMaxMs` — writes retried
    because the client's receive window was full, writes retried because the
    stack could not allocate a segment, and the longest one write waited, in
    milliseconds. `sendRetriesMemory` is the one to watch: it is a response
    that ran out of contiguous heap mid-body, retried rather than truncated,
    and this counter is the only place that pressure still shows
- `wifiRssi`, `wifiConnected`, `wifiClientConnected`, `littleFsReady`
- `sleepMode`, `sleepSinceMs`, `activeMood`
- `seqRun` — the Sequence run the droid last recorded, whoever started it
  (a page, the Console or an RC Channel): `{"name":"DM:LEIA","running":true,"startMs":81234}`,
  or `null` until one has run since boot. `startMs` tells two runs of one
  Sequence apart. A run's start and its end each send a status event, so the
  stream carries it without a poll. `GET /api/seq/last-run` has the rest of the
  record (#451)
- `lights` object: one entry per lit wire, keyed by the Output id
  `GET /api/config` names it under `components` (`aux1`), each carrying `r`,
  `g`, `b`, `effect` and `available`. A droid with no light answers `{}`. There
  is no pin here: where a wire plugs in is Wiring's answer (ADR 0067, #413)
- Additional component objects are conditionally present when enabled: each Output under its stored id (`arm1`..`aux3`, the `components{}` keys of `GET /api/config`, never shown - its name is that entry's `label`), and `domeRotation` (named `domeEsc` before #504), `rcCh1..rcCh6`, `drive`, `audio`, `protoR2link`.
  Each carries `state` and `detail`; `domeRotation`'s `state` is `idle` while
  `domeRotationSentPct` is `0.0` and `spinning` otherwise, and its `detail`
  carries the same sent figure; `audio` adds `driver`, `output`,
  `link_ok`, `rx_status` and `rx_detail`, as on `GET /api/audio`
- Top-level `dome_link` object, always present: `state` (`disabled`,
  `not_seen`, `connected` - a heartbeat within 5 s - or `lost`), `transport`,
  `detail`, `hb_tx`, `hb_rx` (heartbeat counts), `rx_overflow` (received
  lines or packets too long for the buffer, discarded or truncated),
  `rx_unknown` (received lines nothing understood), `last_rx_ms`
  (`-1` before the first), `uart_owner` (`dome`, `audio` or `none`, on a board
  where sound and protoR2link share one UART) and `uart_owned_by_dome`. What
  the dome's heartbeat says of it follows (#639):
  - `firmware`: `protor2astropixels`, or `unknown` for a dome that sends a bare
    heartbeat (AstroPixelsPlus); absent before the first heartbeat. For showing
    only: a page asks `serves_sections`, never the firmware
  - `serves_sections`: true while a dome heard within the last 5 s serves its
    web sections to the body's pages
  - `version`, the dome's firmware version, and `wifi`, how its WiFi is: `ok`,
    `auth` (wrong password), `nf` (network not found), `noip` (joined, no
    address), `err` (another failure), `ap` (hosting its own network) or `rec`
    (recovery). `""` when the dome sent none
  - `address`, the dome's IP address, `""` while none is known, and
    `address_age_ms`, how long ago it was heard, `-1` with no address
  - `wifiShare`: `idle`, `sent` while a WiFi share goes out and waits for the
    dome's answer, then `ok` or `bad` (`POST /api/dome/wifi-share`), and
    `wifi_share_age_ms`, how long it has been so, `-1` while `idle`

  Only the dome fills these in: from the slip ring, or, on a droid where the
  slip ring was never heard this boot, from the peer address the body found or
  was given, which is then the `address` shown. A heartbeat by UDP from any
  other host counts in `hb_rx` and changes none of them
- `hoverboard` object, present while Foot Drive feedback is valid: `batteryV`,
  `boardTempC`, `speedL`, `speedR`, `currentL`, `currentR`. The key keeps the
  hoverboard's name whichever Foot Drive reports it (#346). A Foot Drive that
  reports a kill switch per foot adds `killSwitchL` and `killSwitchR`, true
  while that foot's ESC has its kill switch on: the Flipsky Mini V6 MK5 over
  VESC UART, from each ESC's telemetry status (#545). Absent for any other
  Foot Drive
- `footDrive` object, always present: the Foot Drive this boot runs, as
  DriveTask was bound to it at start (it changes only at a reboot). `name`, the
  product's name (`Hoverboard, hacked firmware`, `Flipsky Mini V6 MK5`);
  `protocol`, the protocol its backend speaks (`hoverboard_gen2x`, `rc_pwm`,
  `vesc_uart`); `reportsFeedback`, whether that backend reports readings, so
  whether a `hoverboard` object can arrive at all. Read this rather than the
  Foot Drive row's capability word in `GET /api/identity/components`: the
  Flipsky Mini V6 MK5 reports over VESC UART and not over R/C PWM, which the
  one word per product cannot say (#545). `link`, only where the backend
  keeps a link state, today the Flipsky Mini V6 MK5 over VESC UART (#555):
  `finding` (asking ESC 1 which CAN id is ESC 2), `driving`, `waiting_both`
  (ESC 2's id is known, but an ESC has not answered a telemetry read in
  600 ms, so both feet are held at zero), `refused_no_id` (no ESC 2 found on
  CAN) or `refused_many_ids` (more than one CAN id answered). Absent for any
  other Foot Drive, and while the link has not started (the Foot Drive was
  switched off at boot)
- `hostedLink` object, on the FireBeetle 2 only (ESP-Hosted, the WiFi module
  reached over SDIO; absent on the Artoo PCB): the WiFi module link's recovery
  ladder (#189) and the liveness watch that can arm it (#471). The Console's
  `system.status.hosted-link` answers the same keys over serial, for when this
  route is unreachable because the link is down.
  - `phase` - `idle`, `armed`, `attempting` or `degraded`; `terminal` is true
    once `degraded`, which lasts until the controller restarts (ADR 0032)
  - `transportFailureCount`, `transportUpEventCount` - transport-failure and
    transport-up events from ESP-Hosted since boot. A run the liveness watch
    armed leaves `transportFailureCount` unchanged; `livenessMissCount` counts it
  - `attemptCount` (this run), `totalAttemptCount` (since boot),
    `recoveredCount` (runs that ended back in `idle`)
  - `lastFailureAtMs`, `lastAttemptAtMs`, `degradedAtMs` - uptime of the last
    transport failure, the last attempt, and the move to `degraded` (`0` if
    none)
  - `livenessSource` - what the watch reads: `heartbeat` (the module's beat,
    every 5 s), `probe` (one `esp_wifi_get_mode()` call every 5 s, where the
    heartbeat could not be enabled), or `none` while no watch runs: before the
    link first comes up, during a ladder run, and for good once `degraded`
  - `livenessMissCount` - times the watch went quiet for 3 intervals and tried
    to arm the ladder, since boot
  - `heartbeatCount`, `lastHeartbeatNumber` - heartbeats received since boot,
    and the module's own number on the latest
  - `livenessAgeMs` - milliseconds since the watch's last evidence, or since
    it started when none has arrived yet; the ladder arms near 15,000. `-1`
    while `livenessSource` is `none`
  - `lastAttemptInit` - the last attempt's re-init: `ok`, `failed`, or
    `refused` when the heap would not hold it; `null` before the first attempt
  - `lastAttemptRefusal` - on `refused`, what did not fit: `channel pool`,
    `small allocations`, `SDIO pool`, or `free total short`; otherwise `null`
  - `lastAttemptHeartbeatConfig`, `lastAttemptWifiGetMode` - the last attempt's
    two liveness calls as `esp_err_t` numbers (`0` is `ESP_OK`, `12289` is
    `ESP_ERR_WIFI_NOT_INIT`, which still counts as the module answering), and
    `lastAttemptHeartbeatSeen` - whether a heartbeat arrived after the re-init.
    The attempt recovered when a heartbeat arrived or the mode call was
    answered. All three are `null` when the module was not asked (the host was
    not initialised after the re-init) and before the first attempt

#### Example request

```bash
curl -s http://artoo.local/api/status
```

#### Example response (abridged)

```json
{"estop":false,"webControlEnabled":false,"sbusSignalLost":false,"sbusHwFailsafe":false,"webDriveExpired":false,"failsafeSource":0,"driveSpeed":0,"driveSteer":0,"domeTargetSpeed":0.0,"domeRotationSentPct":0.0,"domeRotationPulseUs":1500,"domeEnabled":true,"domeBearing":"unknown","domeBearingDeg":null,"speedLimitMax":600,"speedPreset":"normal","stationary":false,"uptimeMs":27790,"firmwareVersion":"v1.0.0","fsVersion":"fs-v1.0.0","resetReason":"POWERON","heapFree":173152,"heapMin":150932,"heapLargestBlock":132000,"wifiRssi":-70,"wifiConnected":true,"wifiClientConnected":true,"littleFsReady":true,"sleepMode":false,"sleepSinceMs":0,"activeMood":14,"lights":{"aux1":{"r":0,"g":0,"b":0,"effect":"off","available":true}}}
```

### GET /api/health

Returns a small, fixed health snapshot, held to the same ordinary
admission floor as any other endpoint — it gets no special treatment during
heap pressure. For heap-pressure diagnosis, poll `GET /api/status` instead:
it is on the admission layer's short list of read-only diagnostic paths
(`webPathIsDiagnostic()`), which are let through at a lower floor.

- Success: `200` JSON
- Errors: `500` `{"ok":false,"error":"request scratch unavailable"}`
- Fields: `estop`, `sbusSignalLost`, `sbusHwFailsafe`, `webControlEnabled`,
  `wifiConnected`, `wifiClientConnected`, `littleFsReady`, `heapFree`,
  `heapMin`, `heapLargestBlock` (the Internal Data Heap, the same reading
  `/api/status` publishes under these names), `heapLargest8bit` (the Buffer
  Reading admission judges by, as on `/api/status`), `allocBlocks` (the
  Internal Data Heap's allocated block count, as on `/api/profiler`),
  `httpSocketsOpen` and `sseClients` (sockets the HTTP server holds open and
  event streams open now, as on `/api/status`), `wifiRssi`, `uptimeMs`,
  `resetReason`. The Console's `system.status.health` answers the same fields

#### Example request

```bash
curl -s http://artoo.local/api/health
```

#### Example response

```json
{"estop":false,"sbusSignalLost":false,"sbusHwFailsafe":false,"webControlEnabled":false,"wifiConnected":true,"wifiClientConnected":true,"littleFsReady":true,"heapFree":173152,"heapMin":150932,"heapLargestBlock":132000,"heapLargest8bit":132000,"allocBlocks":412,"httpSocketsOpen":1,"sseClients":0,"wifiRssi":-70,"uptimeMs":27790,"resetReason":"POWERON"}
```

### GET /api/wifi

Returns AP/STA connectivity JSON — the diagnostics/readiness surface for
active WiFi state. For saved Device WiFi Settings (mode, SSIDs,
password-set flags, staged-apply state), see the `wifi` block on
`GET /api/config` below. See also
[docs/wifi-provisioning.md](wifi-provisioning.md) for the operator-facing
provisioning/recovery flow (ADR 0015).

- Success: `200` JSON
- `apSsid`: SSID currently broadcast by the AP radio. During WiFi
  Provisioning or Network Recovery Mode this is the Default AP Credential's
  SSID (`protoR2`), not necessarily the operator's saved Standalone AP
  Mode SSID.
- `staSsid`: the network the client side is joined to; empty while it is
  not connected (`include/web_network_manager.h`).
- `networkRecovery`: `true` only while Network Recovery Mode is active for
  this boot (entered via the local power-cycle gesture — see
  [docs/wifi-provisioning.md](wifi-provisioning.md)). It does not indicate
  ordinary WiFi Client Mode connection trouble.

#### Example request

```bash
curl -s http://artoo.local/api/wifi
```

#### Example response

```json
{"apSsid":"protoR2","apIp":"192.168.4.1","staEnabled":true,"staConnected":true,"staIp":"10.0.0.22","staSsid":"HomeNetwork","wifiRssi":-70,"networkRecovery":false}
```

### POST /api/wifi

Validates, stages, and persists Device WiFi Settings (ADR 0015). This is a Staged
Network Switch: settings are saved to NVS, but WiFi hardware is not touched here —
the new posture takes effect on the next reboot or WiFi restart. Only supplied
fields are changed. See [docs/wifi-provisioning.md](wifi-provisioning.md) for
the end-to-end operator flow this endpoint backs.

- Supported form fields:
- `wifiMode` (`client`|`standalone_ap`)
- `staSsid` (string, 0..32 chars)
- `staPassword` (string, 0..63 chars — write-only, omit to keep the existing saved password)
- `apSsid` (string, 0..32 chars)
- `apPassword` (string, empty for an open network or 8..63 chars — write-only, omit to keep the existing saved password)
- Validation:
- `wifiMode` must be `client` or `standalone_ap`
- `staSsid` is required (non-empty) once the resulting mode is `client`
- `apSsid` is required (non-empty) once the resulting mode is `standalone_ap`
- `apPassword` must be empty or 8..63 characters (ESP32 SoftAP/WPA2 requirement)
- Success: `200` with `{"ok":true,"wifi":{...}}` (same password-safe `wifi` shape as `GET /api/config`'s `wifi` block) and marks the settings provisioned
- Errors: `400` with `{"ok":false,"error":"...","field":"...","reason":"..."}` on invalid/missing fields (see "Refusals from a settings write"); `500` on persistence failure; `503` `{"ok":false,"error":"config write busy"}` when another config writer held the config write window (nothing was applied)

#### Example request

```bash
curl -s -X POST http://artoo.local/api/wifi \
  -d 'wifiMode=client&staSsid=HomeNetwork&staPassword=supersecret'
```

#### Example response

```json
{"ok":true,"wifi":{"provisioned":true,"mode":"client","staSsid":"HomeNetwork","staPasswordSet":true,"apSsid":"protoR2","apPasswordSet":true,"pendingApply":true,"networkRecovery":false}}
```

### GET /api/serial

Returns serial/transport status JSON.

- Success: `200` JSON
- Each port's `label` is the Board Component Label the **running board** prints
  beside that connector, read from `include/component_labels.inc` (ADR 0033) -
  `S1`/`S2`/`S3` on the Artoo PCB, GPIO numbers on a FireBeetle 2. A board that
  declares none answers `""`. Where a signal is routed is the Board Lane, on
  GET /api/identity.
- `hoverboard` is the drive lane, whatever Foot Drive is bound: its key stays
  `hoverboard`, and its `name` is the registry name of the Foot Drive bound at
  boot (`Hoverboard, hacked firmware`, `Flipsky Mini V6 MK5`).
- Every port also carries `name`, `active` and a fixed `note` for a person;
  every port but `debug` carries `hardwareRequired: true`, since its full
  behaviour needs the hardware on the other end wired. `dome` adds
  `heartbeatRx` and `heartbeatTx`, the protoR2link heartbeat counts.

#### Example request

```bash
curl -s http://artoo.local/api/serial
```

#### Example response (from an `artoo_esp32` image)

```json
{"debug":{"label":"S0","name":"ESP debug","active":true,"note":"USB debug serial"},"hoverboard":{"label":"S1","name":"Hoverboard, hacked firmware","active":true,"hardwareRequired":true,"note":"Firmware path active; full behaviour needs the Foot Drive wired"},"sound":{"label":"S2","name":"Sound","active":false,"hardwareRequired":true,"note":"Needs a supported sound module wired and switched on"},"dome":{"label":"S3","name":"protoR2link","active":true,"heartbeatRx":49,"heartbeatTx":52,"hardwareRequired":true,"note":"Body-dome serial transport"}}
```

### GET /api/logs

Returns recent log buffer.

- Success: `200`
- Content type: `text/plain`

#### Example request

```bash
curl -s http://artoo.local/api/logs
```

#### Example response

```text
[WebServer] HTTP server started on port 80
[RC] SBUS1 linked
[AUDIO] POST /api/audio play track=42
```

### GET /api/validation

Returns validation-focused consolidated snapshot.

- Success: `200`
- Response shape:
- `updatedMs`
- `drive` (`estop`, `webDriveExpired`, `sbusSignalLost`, `sbusHwFailsafe`, failsafe metrics)
- `domeLink` (`state`, `hbTx`, `hbRx`, `lastRxMs`)
- `audio` (`enabled`, `active`, `activeMood`, random and interval settings)
- `rc` (`mode`, `timeoutMs`, source map with `enabled|linked|signalLost|failsafe|ageMs`)
- Errors: `500` `{"ok":false,"error":"validation json build failed"}`, or `payload too large` /
  `response buffer alloc failed` from the buffered send (no stream)

#### Example request

```bash
curl -s http://artoo.local/api/validation
```

#### Example response

```json
{"updatedMs":27790,"drive":{"estop":false,"webDriveExpired":false,"sbusSignalLost":false,"sbusHwFailsafe":false,"failsafeSource":0,"failsafeCount":2,"triggerMs":20123,"zeroMs":20138,"triggerToZeroMs":15,"watchdogMs":20123,"triggerSource":1},"domeLink":{"state":"connected","hbTx":52,"hbRx":49,"lastRxMs":110},"audio":{"enabled":true,"active":true,"activeMood":14,"randomMin":1,"randomMax":120,"intervalQuietS":0,"intervalMidS":30,"intervalFullS":20,"intervalAwakeS":10},"rc":{"mode":"dual_sbus","timeoutMs":200,"sources":{"sbus1":{"enabled":true,"linked":true,"signalLost":false,"failsafe":false,"ageMs":12},"sbus2":{"enabled":true,"linked":false,"signalLost":true,"failsafe":false,"ageMs":310},"pwm":{"enabled":false,"linked":false,"signalLost":false,"failsafe":false,"ageMs":0}}}}
```

## System and OTA

### POST /api/sleep

Enables sleep mode.

- Needs no web control: Sleep is a subsystem state, not a drive command, so it works in Stationary Mode too (`29ceddd2`)
- Success: `200` JSON from sleep formatter (`ok`, `sleepMode`, `changed`); a change pushes a status to the event stream
- Errors:
- `500` `{"ok":false,"error":"sleep response overflow"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/sleep
```

#### Example response

```json
{"ok":true,"sleepMode":true,"changed":true}
```

### POST /api/wake

Disables sleep mode.

- Needs no web control: Sleep is a subsystem state, not a drive command, so it works in Stationary Mode too (`29ceddd2`)
- Success: `200` JSON from wake formatter (`ok`, `sleepMode`, `changed`); a change pushes a status to the event stream
- Errors:
- `500` `{"ok":false,"error":"wake response overflow"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/wake
```

#### Example response

```json
{"ok":true,"sleepMode":false,"changed":true}
```

### POST /api/manual-command

Executes supported manual command.

- Body field: `command`
- Rate limit: minimum 100 ms between calls
- Sleep mode blocks prefixed control commands (`$ : # * @ % & !`)
- Accepts: the keyword commands `estop`, `clear_estop`, `enable_web_control`,
  `disable_web_control`, `reboot` (case-insensitive), and any Marcduino line.
  A `:` or `#` line is routed by Command Ownership: the body runs the lines
  naming things it models and forwards the rest to the dome verbatim
  (`docs/marcduino_commands.md`, which lists both)
- Refuses: `#st` and `#sm`, in any case -- see below
- Success: `200` `{"ok":true}` -- the body did it
- Forwarded: `200` `{"ok":true,"forwarded":true}` -- handed to the dome over
  protoR2link, and nothing more is claimed: what the dome does with it is the
  dome's to report
- Errors:
- `429` `{"ok":false,"error":"rate limit exceeded"}`
- `400` `{"ok":false,"error":"missing command"}`
- `423` `{"ok":false,"error":"sleeping","hint":"POST /api/wake"}`
- `400` `{"ok":false,"error":"unsupported command"}`
- `400` `{"ok":false,"error":"a # line goes to the Marcduino body parser, so #st and #sm never change mode","hint":"POST /api/mode with mode=stationary or mode=driving","field":"command"}`
- `409` `{"ok":false,"error":"estop active"}` -- a line the body owns, refused and not forwarded
- `409` `{"ok":false,"error":"<why nothing drives that Output>"}` -- a panel line for an Output nothing drives this boot; the sentence `POST /api/servo` gives
- `409` `{"ok":false,"error":"a $8nn line is bank 8, sound nn, and the fitted sound module has no bank 8","field":"command"}`
- `400` `{"ok":false,"error":"a $8nn line is bank 8, sound nn, and no bank has a sound 00","field":"command"}`
- `400` `{"ok":false,"error":"command too long (max 63)","field":"command"}` -- a Marcduino line longer than the dome TX queue carries whole; refused before any of it runs
- `503` `{"ok":false,"error":"sound catalog is refreshing"}` -- a `$8nn` line while the sound module's catalog is being read again
- `503` `{"ok":false,"error":"dome link not connected"}` -- a line for the dome, not queued
- `503` `{"ok":false,"error":"dome TX queue full"}` -- a line for the dome, not queued
- `503` `{"ok":false,"error":"command queue full"}` -- a line the body owns, not queued
- `500` `{"ok":false,"error":"command applied but NVS save failed"}`

`#st` and `#sm` read like mode keywords but are refused. Every `#`-prefixed
line is a Marcduino line and is routed before the keywords are read, so
neither ever reached a mode change -- and this route used to answer
`{"ok":true}` for that anyway. (The error text still says the line goes to
the body parser; it predates Command Ownership and is kept as the refusal's
fixed wording.) Use `POST /api/mode` with `mode=stationary` or `mode=driving`, which is
the same capability the Console offers as `system.action.set-mode`. The Console
action `dome.action.send-command`, which shares this route's dispatch, refuses
the same two lines with `status=err outcome=invalid reason=out_of_range`.

On the Console, the same action answers a forward with `status=ok
outcome=queued`, never `applied`; an estop refusal with `blocked-by-state`; an
Output nothing drives with `unavailable`, `component-disabled` and a `detail`
field carrying the sentence above; a line for the dome that was not queued
with `temporarily-unavailable` (link down) or `queue-full`; and an unfitted
`$8nn` with `invalid`, `out-of-range` on `command`.

The `500` carries the same meaning as `POST /api/mode`'s: the command ran, its
config store did not reach flash, and a reboot undoes it.

#### Example request

```bash
curl -s -X POST http://artoo.local/api/manual-command \
  -d 'command=estop'
```

#### Example response

```json
{"ok":true}
```

### POST /api/reboot

Requests reboot.

- Success: `200` `{"ok":true}` (reboot scheduled)

#### Example request

```bash
curl -s -X POST http://artoo.local/api/reboot
```

#### Example response

```json
{"ok":true}
```

### POST /upload/firmware

Streams OTA firmware update.

- Body: multipart upload
- Size limit: the size of the next OTA app partition, read from the partition
  table at upload time (`firmwarePartitionSize()`), so it differs per board
- Success: `200` `{"ok":true,"result":"ok","bytes":<n>,"minHeapFree":<n>,"durationMs":<n>}`
  (reboot scheduled): bytes written, the smallest free heap seen during the
  transfer, and how long it took. The device reboots a second later, so this
  is the only report that saw every chunk
- Errors:
- `400` `{"ok":false,"error":"no image received","result":"bad value"}`
- `413` `{"ok":false,"error":"firmware image is larger than the app partition","result":"too long"}`
- `500` `{"ok":false,"error":"update failed","result":"bad value"}`
- `503` `{"ok":false,"error":"the controller could not read the upload body; no image data reached the updater. retry","result":"blocked","why":"memory"}`
- `result`, and `why` on 503, are words of the answer table the dome firmware
  shares (`include/dome_result.h`, `docs/astropixels-api.md`). The Firmware page
  reads `error`.

#### Example request

```bash
curl -s -X POST http://artoo.local/upload/firmware \
  -F 'firmware=@.pio/build/artoo_esp32/firmware.bin'
```

#### Example response

```json
{"ok":true,"result":"ok","bytes":<n>,"minHeapFree":<n>,"durationMs":<n>}
```

### POST /upload/filesystem

Streams OTA filesystem update.

- Body: multipart upload
- Size limit: the size of the filesystem partition, read from the partition
  table at upload time (`filesystemPartitionSize()`), so it differs per board
- Success: `200` `{"ok":true,"result":"ok","bytes":<n>,"minHeapFree":<n>,"durationMs":<n>}`
  (reboot scheduled), as for firmware
- Errors:
- `400` `{"ok":false,"error":"no image received","result":"bad value"}`
- `413` `{"ok":false,"error":"filesystem image is larger than the filesystem partition","result":"too long"}`
- `500` `{"ok":false,"error":"filesystem update failed","result":"bad value"}`
- `503` `{"ok":false,"error":"the controller could not read the upload body; no image data reached the updater. retry","result":"blocked","why":"memory"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/upload/filesystem \
  -F 'filesystem=@.pio/build/artoo_esp32/littlefs.bin'
```

#### Example response

```json
{"ok":true,"result":"ok","bytes":<n>,"minHeapFree":<n>,"durationMs":<n>}
```

### GET /api/coredump/status

Reports whether a crash coredump is stored in the `coredump` flash partition. The
firmware saves an ELF coredump on a PANIC (`abort()`, watchdog, exception). Use
this to discover a crash to retrieve after a reboot. See
[troubleshooting.md](troubleshooting.md) for the full decode procedure.

- Success: `200` `{"present":<bool>,"size":<bytes>}`

#### Example request

```bash
curl -s http://artoo.local/api/coredump/status
```

#### Example response

```json
{"present":true,"size":18432}
```

### GET /api/coredump

Streams the raw ELF coredump from flash (chunked, no large heap buffer). When no
coredump is stored it answers `404` instead (below). Retrieval works on the seated
controller over WiFi — USB read is blocked when the ESP32 is in the PCB
(GPIO15/SBUS strapping). Maintenance offers it for download when
`/api/coredump/status` reports one (#474).

- Success: `200` `application/octet-stream` (ELF). No `Content-Disposition` header is
  sent; name the file yourself (`-o coredump.elf`).
- Errors:
- `404` `{"ok":false,"error":"no coredump"}` — no coredump is stored
- `500` `{"ok":false,"error":"no coredump partition"}`
- `500` `{"ok":false,"error":"response alloc failed"}` - the chunked send could not start

#### Example request

```bash
curl -s http://artoo.local/api/coredump -o coredump.elf
# decode against the firmware.elf for the deployed version (keyed by fw-version.json):
esp-coredump info_corefile -c coredump.elf .pio/build/artoo_esp32/firmware.elf
```

### POST /api/coredump/erase

Erases the stored coredump so the next crash is captured. Do this after
retrieving a coredump.

- Success: `200` `{"ok":true}`
- Errors: `500` `{"ok":false,"error":"erase failed"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/coredump/erase
```

#### Example response

```json
{"ok":true}
```

## SSE Events

### GET /api/events

Server-Sent Events stream.

- Event names currently emitted, from `eventStreamTask` (task `WebEvents`),
  which ticks once a second while a client is connected and sends nothing
  while an OTA upload runs:
- `status` (same payload family as GET /api/status): only when something
  requests a broadcast (`requestStatusBroadcastNow()`): a new client
  connecting, a failsafe edge, a mode, sleep, mood or setting change, a
  sequence starting or ending, and the like. A droid that is not changing
  sends no `status` at all
- `rc` (same payload family as GET /api/rc): every tick
- `log`: every second tick, the new log lines since the last batch, up to
  eight, joined by `\x01`; each line is `[<millis>][<E|W|I|D>][<tag>] <message>`
- Too many clients or a stream that cannot start answer `503` `text/plain`
  (see [Error Contract](#error-contract)).

#### Example request

```bash
curl -N -H 'Accept: text/event-stream' http://artoo.local/api/events
```

#### Example response (stream excerpt)

```text
event: status
data: {"estop":false,"webControlEnabled":false,...}

event: rc
data: {"mode":"dual_sbus","updatedMs":123456,...}

event: log
data: [123456][I][WebServer] HTTP server started on port 80
```

## Profiling (Build-Conditional)

These routes exist only when `PA_HEAP_PROFILE` is enabled.

### GET /api/profiler

Returns heap/profile snapshot JSON including:

- `heapFree`, `heapMin`, `heapLargest`, `fragRatio` — the Internal Data Heap,
  the reading `/api/status` publishes as `heapFree`, `heapMin` and
  `heapLargestBlock`
- allocator block counters, and the `snapshots[]` window figures, of the same
  Internal Data Heap
- `failedAllocs`, and `lastFail` once it is above zero: `size`, `caps` and
  `bt`, the backtrace PCs of the last failed allocation, to decode against the
  matching `firmware.elf` with `addr2line`
- `taskStacks[]` high-water marks
- optional `taskHeap[]` when `CONFIG_HEAP_TASK_TRACKING`
- mode-window `current` and `snapshots[]`
- `requestTrace[]`: a bounded, oldest-first ring of recent requests, each
  `path`, `startMs`, `handlerDoneMs`. Read it once after an experiment; never
  poll it during the workload

#### Example request

```bash
curl -s http://artoo.local/api/profiler
```

#### Example response (abridged)

```json
{"heapFree":173152,"heapMin":150932,"heapLargest":132000,"fragRatio":0.238,"allocBlocks":412,"freeBlocks":128,"totalBlocks":540,"failedAllocs":0,"taskStacks":[{"name":"DriveTask","hwmBytes":2048,"status":"ok"}],"snapshots":[{"label":"boot","heapFree":150932,"largestBlock":120000,"ts":1234}],"requestTrace":[{"path":"/api/status","startMs":51234,"handlerDoneMs":51241}]}
```

### POST /api/profiler/trace/start

Present only when the troubleshooting-only Build Feature Flag
`PA_HEAP_TRACING` is enabled. That flag requires `PA_HEAP_PROFILE=1` and the
SDK's `CONFIG_HEAP_TRACING` support.

- Success: `200` `{"ok":true,"mode":"LEAKS"}`
- Errors:
  - `409` `{"ok":false,"error":"trace already running"}`
  - `500` `{"ok":false,"error":"start failed"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/profiler/trace/start
```

#### Example response

```json
{"ok":true,"mode":"LEAKS"}
```

### POST /api/profiler/trace/stop

Present only when `PA_HEAP_TRACING` is enabled.

- Success: `200` `{"ok":true,"note":"dump written to serial log"}`
- Errors:
  - `409` `{"ok":false,"error":"trace not running"}`
  - `500` `{"ok":false,"error":"stop failed"}`

#### Example request

```bash
curl -s -X POST http://artoo.local/api/profiler/trace/stop
```

#### Example response

```json
{"ok":true,"note":"dump written to serial log"}
```

## Internal Routes

The following routes are intentionally undocumented in the operator-facing API; they are internal diagnostic or measurement tools. They may change without warning and should not be used in operator automation.

### GET /api/admission/trace

**Build-gated: `PA_ADMISSION_TRACE` only.** Absent (404) if not enabled.

Returns a ring buffer of admission decisions — shed count, reasons, admission state snapshots.

Machine-readable evidence for heap pressure analysis and load tuning only. No stability guarantee.

- Query params:
  - `clear`: optional; if present, clears the ring buffer after sending
- Success: `200` JSON with trace data (format not documented)
- Errors: `503` on send failure

#### Example request

```bash
curl -s 'http://artoo.local/api/admission/trace?clear=1'
```
