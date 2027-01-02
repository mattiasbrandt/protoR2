# protoR2astropixels API Reference

The HTTP API of protoR2astropixels, the Dome Controller firmware (ADR 0072).
The body's web is the dome's main web: the body's pages call these routes on
the dome directly over WiFi, and the dome's own pages use them too. Every
route `astropixels/src/web/routes.cpp` registers is documented here.
protoR2astropixels is in development.

The dome serves on port 80. On the builder's network, the normal case, it is
at the address the network gave it and at `http://astropixelsplus.local`. On
its own network it is at `http://192.168.4.1` (network `AstroPixels`,
passphrase `Astromech` until the builder changes it). See [WiFi](#wifi).

## Table of Contents

- [Answers](#answers)
- [The Origin rule](#the-origin-rule)
- [Status](#status)
- [Health](#health)
- [Events](#events)
- [Identity](#identity)
- [Logs](#logs)
- [Restart](#restart)
- [Firmware update](#firmware-update)
- [Go back](#go-back)
- [WiFi](#wifi)
- [Commands and protoR2link](#commands-and-protor2link)
- [Over-the-air push](#over-the-air-push)
- [Pages and the body's sections](#pages-and-the-bodys-sections)
- [Web server protections](#web-server-protections)

## Answers

A route that acts answers with one of seven words, with status 200:

```json
{"ok":true,"recognized":true,"result":"ok"}
{"ok":false,"recognized":false,"result":"unknown"}
{"ok":false,"recognized":true,"result":"blocked","why":"estop"}
```

| `result` | Meaning |
|---|---|
| `ok` | Done. |
| `unknown` | The dome does not know the request. `recognized` is false only here. |
| `bad value` | A value, or a file, the dome cannot use. |
| `too long` | A value, or a file, too big for the dome. |
| `asleep` | The dome is asleep. |
| `busy` | The dome cannot take it now; ask again. |
| `blocked` | Refused, and `why` says why. |

`why` is present only with `blocked`:

| `why` | Meaning |
|---|---|
| `not set up` | The part is not set up. |
| `estop` | The estop is on. |
| `not fitted` | The part is not fitted on this dome. |
| `out of service` | The part is out of service. |
| `not from the body` | The request did not come from the dome's own pages or the body. |
| `moving` | A move is running. |
| `memory` | The dome is short of memory. |
| `backup in progress` | A backup is running. |
| `wrong firmware` | The file is not firmware for this board. |
| `no previous version` | There is no earlier firmware to go back to. |
| `needs the slip ring` | Only the body sends that, over the slip ring. |

The words are spelt with spaces, once, in `include/dome_result.h`; a page turns
each into a sentence with `astropixels/web/shared/dome_words.js`. A request no
route claims answers 404 with `unknown`.

The firmware upload is the one exception to the status: it keeps the status
codes a page reads to tell success from failure, and carries `result` (and
`why`) beside its `error` message.

`GET /api/status` answers `500` in two cases that mean a fault in the
firmware rather than in the request: `busy` when its buffer was already in use,
and `too long` when its document did not fit the buffer.

## The Origin rule

Every request's `Origin` header is judged against the allowed origins:

- The dome's own: `http://<its current IP>`, `http://astropixelsplus.local`
  and `http://192.168.4.1`. The current IP is the address the dome has now,
  and follows it when the network gives it a new one.
- The linked body's: `http://<body IP>` and `http://<body host>.local` from
  the `#PAID` heard on the slip ring, and `http://<body IP>` set on the WiFi
  page. A new `#PAID` replaces the last one's. Nothing else: not a UDP
  heartbeat's sender, not an mDNS answer.
- An origin is compared whole, as a browser writes it: `http://`, then the
  address or the name, with no port and no path. A name is compared without
  regard to case. The `Host` header is never compared.

What it decides:

- A POST whose `Origin` is present and not allowed answers `403` with
  `blocked` / `not from the body`, does nothing, and counts one in
  `web.originRefused`.
- A POST with no `Origin` acts: tools such as curl, and the body itself, send
  none.
- Every answer to an allowed origin, refusals and errors included, carries
  `Access-Control-Allow-Origin: <that origin>` and `Vary: Origin`, on every
  route, `/api/events` and `/body/` included, so the body's pages can read it.
  Never `*`. A `GET` from any other origin is answered without them.
- The answers the web server gives before a route runs carry no headers, and
  a page on the body reads each as a network failure: a refusal for too little
  memory (a closed connection, or the Busy Recovery Page for a navigation), a
  body that arrived shorter than it said (`400`), an unsupported method
  (`405`) and a body over the server's limit (`400`).
- Every call the body's pages make is a simple request (a `GET`, or a `POST`
  with form fields or a multipart upload and no custom header), so the dome
  answers no `OPTIONS`.

## Status

### `GET /api/status`

One JSON object, written into one fixed buffer. The memory and web keys carry
the body's names and meanings, so one page part and one set of tools read both
firmwares.

| Key | Meaning |
|---|---|
| `firmware` | Always `protor2astropixels`. |
| `firmwareVersion` | This image's version. |
| `uptimeMs` | Milliseconds since this boot. |
| `resetReason` | Why this boot happened: `POWERON`, `BROWNOUT`, `TASK_WDT`, `SOFTWARE` and the other names of `include/reset_reason.h`. |
| `heapFree`, `heapMin`, `heapLargestBlock` | The Internal Data Heap: free now, the lowest since boot, the largest free block. |
| `heapLargest8bit` | The largest free 8-bit block, what the admission floors judge by. |
| `failedAllocs` | Allocations that failed since boot. Above 0 is worth reporting. |
| `httpSocketsOpen`, `sseClients` | Open web connections and event streams. |
| `sseClientsPeak`, `sseEvicted`, `refusedSseCap` | The most event streams open at once; streams dropped because their client stopped reading; streams refused because two were open. |
| `refusedHeapFloor`, `refusedHeapFloorDiag` | Requests refused because the heap was too thin. |
| `tcpAcceptRejectRate`, `tcpAcceptRejectHeap` | Connections refused for arriving too fast, or with too little heap. |
| `refusedInflightCap`, `busyRecoveryPagesServed` | Requests refused for too many at once. |
| `responseDeadlineClosures` | Responses cut off because the client stopped reading. |
| `uploadOutcome` | The last firmware upload: `none`, `complete`, `oversize`, `failed`, `no image` or `wrong firmware`. |
| `update.state` | `pending` while a new image proves itself, `proven` once it is kept, `unknown` otherwise: installed over USB, or a bootloader without rollback, which the log then names. |
| `update.previousVersion` | The version [Go back](#go-back) returns to, read from the other slot's own image; empty when there is none. |
| `update.canGoBack` | Whether Go back would act now. |
| `loopMaxMs`, `loopOverruns` | The owner loop's longest pass, and passes that started late. The one pass that marks a new image kept writes flash and is not counted in either. |
| `wifi.mode` | `station` (on the builder's network), `ap` (its own network) or `recovery` (its own network after the recovery gesture). |
| `wifi.ssid` | The network joined, or the one hosted (`AstroPixels`). |
| `wifi.ip` | The dome's address now; `""` while it has none. |
| `wifi.rssi`, `wifiRssi` | The signal from the network joined, in dBm; 0 when not joined. |
| `wifi.lastError` | Why the last join failed: `none`, `wrong_password`, `not_found`, `no_address` (joined, but no address within 15 s), `not_started` (the radio refused the join three times in a row; the dome keeps asking every second, and a join that starts clears it), or the ESP-IDF disconnect reason's number as text. |
| `wifi.apPasswordIsDefault` | The dome's own network still has the passphrase `Astromech`. |
| `wifi.reconnects` | Times the dome got its address back after losing the network. |
| `wifiConnected` | On a network, or hosting one. The body's meaning. |
| `wifiClientConnected` | A device is on the dome's own network. The body's meaning. |
| `link.transport` | How the body reaches the dome now: `uart` (the slip ring), `wifi` (UDP) or `disconnected`. See [protoR2link](#protor2link). |
| `link.bodyIp` | The body's address as the dome knows it, where UDP heartbeats go; `""` when none. |
| `link.peerSource` | Where that address came from: `manual` (the WiFi page), `paid` (the body, over the slip ring), `sender` (the last UDP heartbeat's sender), `mdns` (a lookup of `artoo` or `firebeetle2`) or `none`. |
| `link.bodyHost` | The body's name, as the body sent it over the slip ring; `""` until it has. |
| `link.hbRxSerial`, `link.hbRxUdp` | Body heartbeats received on the slip ring, and by UDP. Serial not rising with the slip ring fitted: check TX to RX and 9600 baud. |
| `link.rxOverflow` | Lines dropped whole as longer than 63 characters, on every entrance. |
| `link.rxUnrecognised` | Lines no command takes, on every entrance. |
| `link.mdnsLookupFails` | mDNS lookups of the body that found nothing, or could not run. Rising: set the body's address on the WiFi page. |
| `link.txDropped` | Lines the dome had for the body that did not go: the link was disconnected, the UDP send failed, the send queue was full, or the line was longer than a link line. Rising: check the link. |
| `cmd.badLine` | `POST /api/cmd` lines answered `too long` or `bad value`. |
| `wifiShare.received`, `wifiShare.dropped` | WiFi shares from the body stored (`#APWF,ok` sent), and `#APWF,bad` answers sent: a share dropped, one the dome could not store, and the end line of a share that was not in progress, so a share dropped mid-way can count twice. Dropped rising: noise on the slip ring, or a share cut off. Press again, then check the slip ring wires. |
| `web.originRefused` | POSTs the [Origin rule](#the-origin-rule) refused. Above 0: another website tried to change the dome; nothing was changed. Close tabs you do not know. |
| `acceptMinLargestBlockSeen` | The smallest largest free block a connection was accepted at, as on the body; `-1` before the first. |
| `healthWorst` | The worst of the dome's [Health Signals](#health): `ok`, `warn`, `fail`, or `off` when none could be read. Left out until the first judging, just after start, rather than sent as `ok`. |
| `healthCodes` | The codes of the amber and red signals, red first, at most four, each once: `[]` on a healthy dome. Left out with `healthWorst`. |

## Health

The dome judges its own readings once a second and names each Health Signal
by a state and a code. Every body key keeps the body's name and meaning, so
one page part and one set of tools read both firmwares. Later dome changes add
their own signals and groups here, never a route of their own.

| Signal | Reads | `warn` | `fail` |
|---|---|---|---|
| `memory` | The largest free block of the Internal Data Heap, and failed allocations | `heap_low`: 16,000 B or less | `heap_critical`: 12,000 B or less; `alloc_failed`: an allocation failed in the last 10 minutes |
| `loop` | The owner loop's longest start-to-start gap over the last one to two minutes | `loop_slow`: over 50 ms | `loop_stalled`: over 1 s |
| `stacks` | The least free stack of any dome task | `stack_low`: 512 B or less | `stack_critical`: 256 B or less |
| `web` | Requests and connections the web server turned away, and answers it cut off | `web_refused`: any in the last 60 s | - |

A healthy signal is `ok` with code `ok`. A signal with nothing to read yet is
`off` with code `not_read`, never `ok`. The limits are starting values, to be
set again from readings on the droid.

A flash write pauses both of the ESP32's cores while it runs, so a long one,
a firmware upload or push above all, can read `loop_slow` for up to two
minutes after it.

### `GET /api/health`

The body's `GET /api/health` keys that apply to the dome, with the body's
meanings: `wifiConnected`, `wifiClientConnected`, `wifiRssi`, `heapFree`,
`heapMin`, `heapLargestBlock`, `heapLargest8bit`, `allocBlocks`,
`httpSocketsOpen`, `sseClients`, `uptimeMs` and `resetReason`. Admitted like
any ordinary request.

### `GET /api/health/detail`

Every health group, sent in chunks from one copy taken before the answer
starts, so the numbers in one answer belong together. It is on the Diagnostic
Floor: admitted while ordinary requests are refused for memory, which is when
it is needed. Read it when needed, or every 10 s at most; never in a tight
loop, since every request costs the dome the memory it is reporting on.

```json
{"firmware":"protor2astropixels","firmwareVersion":"v1.12.0","uptimeMs":812345,"resetReason":"POWERON",
 "signals":[{"id":"memory","state":"ok","code":"ok"},{"id":"loop","state":"ok","code":"ok"},
            {"id":"stacks","state":"ok","code":"ok"},{"id":"web","state":"warn","code":"web_refused"}],
 "memory":{"heapFree":61234,"heapMin":40112,"heapLargestBlock":31744,"heapLargest8bit":31744,"allocBlocks":402,
           "fragRatio":0.482,"failedAllocs":0,"failedAllocAgeMs":-1},
 "web":{"inflightRequests":1,"refusedHeapFloor":2,"lastRefusalBy":"refusedHeapFloor","lastRefusalAgeMs":12345},
 "loop":{"lastUs":900,"maxUs":12000,"maxAtMs":5012,"recentMaxUs":2100,"overBudget":3,"gapLastUs":10100,
         "gapRecentMaxUs":21000,"gapMaxUs":40000,"gapMaxAtMs":6000,"gapsOverBudget":0,"busyPct":7},
 "cpu":{"core0":18,"core1":7},
 "stacks":[{"name":"loopTask","freeBytes":3120,"stackBytes":8704},{"name":"httpd","freeBytes":null,"stackBytes":8192}],
 "queues":[{"id":"ownerRequests","depth":0,"capacity":4,"drops":0,"dropAgeMs":-1}],
 "queueOverflowCount":0,
 "sources":{}}
```

The `web` group is shortened above; the table says what it holds.

| Group | Meaning |
|---|---|
| `signals` | Every Health Signal: `id`, `state` and `code`, as in the table above. |
| `memory` | The body's heap keys, `allocBlocks` and `fragRatio` as `/api/profiler` has them, `failedAllocs` and the age of the last failure (`-1` for none). Once an allocation has failed, `lastFail` has its `size`, `caps` and backtrace `bt`, to decode with `xtensa-esp32-elf-addr2line` against the image's `firmware.elf`. |
| `web` | Every admission, accept, connection, response and send-retry counter the body publishes in `GET /api/status`, under the same names, the event stream's, and `originRefused`. `lastRefusalBy` names the counter that rose last among the refusals the `web` signal reads, and `lastRefusalAgeMs` says when. |
| `loop` | The owner loop's work per pass (`lastUs`, `maxUs` and when, `recentMaxUs` over the last one to two minutes, `overBudget`: passes longer than the 10 ms tick) and its start-to-start gap (`gap*`, `gapsOverBudget`: gaps over 50 ms). `busyPct` is work over wall time for the last whole minute. The pass that marks a new image kept writes flash and is left out. |
| `cpu` | Each core's busy share over the last second, or `null` until there is one. Core 1 reads near 100% if the owner loop stops waiting for its tick, so it is a reading, never a signal. |
| `stacks` | Each dome task's least free stack since it started, and the stack it was created with. `freeBytes` is `null` for a task not running yet (the web server and ArduinoOTA start with the network), never `0`. |
| `queues`, `queueOverflowCount` | Each dome queue: messages waiting, its capacity, the messages dropped because it was full and the age of the last drop; and the drops on every queue, the body's `queueOverflowCount`. |
| `sources` | One group per reporting part of the dome, added by the changes that report. |

Ages are in milliseconds, `-1` for never.

## Events

### `GET /api/events`

The dome's status and log as a server-sent event stream, for the body's
pages. The dome's own pages do not open it.

| Event | Data |
|---|---|
| `status` | The `GET /api/status` document. Sent when the dome's state, its update, its last upload, its network, its link to the body or `healthWorst` changes, at most twice a second, and at least every 5 s. A change of `healthWorst` sends one at once at most every 5 s, so a reading that hovers at a limit adds at most one in 5 s; the regular status carries the rest. |
| `log` | One new log line. |

At most two streams are open at once. A third answers `503` with `busy`; poll
`GET /api/status` every 5 s instead. A client that stops reading for 250 ms
is dropped, and `EventSource` reconnects by itself.

## Identity

### `GET /api/identity`

```json
{"board":"astropixels","firmware":"protor2astropixels","version":"v1.12.0","provides":["panels","holos","lights"],"shared":["dome_words.js","dome_api.js"]}
```

- `provides` lists what this firmware can drive. A body page gates each dome
  section on it, never on a product name.
- `shared` names the modules served under `/body/shared/`, in load order.
- `tools/ota_board_guard.py` reads `board` before an over-the-air push.

## Logs

### `GET /api/logs`

The Log Ring as plain text, oldest line first, one line per row. `503` when the
ring could not be allocated at boot.

## Restart

### `POST /api/reboot`

Restarts the dome about half a second after answering `ok`. Answers `busy`,
and does not restart, when the dome could not take the request; ask again.
Subject to the Origin rule.

## Firmware update

### `POST /upload/firmware`

A new firmware image, as a multipart body with the image in the field
`firmware`. Subject to the Origin rule, read before any of the image reaches
flash.

| Status | Body |
|---|---|
| `200` | `{"ok":true,"result":"ok","bytes":...,"minHeapFree":...,"durationMs":...}`; the dome restarts into the new image about a second later |
| `400` | no image in the request: `result` `bad value` |
| `400` | not protoR2astropixels firmware: `blocked`, `wrong firmware`, with `is` saying what the file is, `protor2` or `unknown`. Read from the image's first bytes before any of it reaches flash |
| `403` | the Origin rule refused it: `blocked`, `not from the body` |
| `413` | larger than the app partition: `result` `too long` |
| `500` | the image could not be written: `result` `bad value` |
| `503` | the body arrived but could not be read: `blocked`, `memory` |
| `503` | `busy`: the running image is still being proven, or the dome has already been set to restart into another image (an upload or Go back). Nothing is written |

### Keeping a new image

A new image is kept only after it has run for 30 s with no start-up fault in
the dome's own parts; until then `update.state` is `pending`. A web server
that could not start is such a fault. A network that is not there yet is not:
WiFi trouble never undoes a good update. If the dome restarts before the image
is kept, the previous image comes back. While an image is being proven, no
upload or push is taken: it would overwrite the kept image behind it. A held
image stays unkept for that start: restart the dome, or go back. This needs a bootloader built with
rollback, which a USB install of protoR2astropixels writes; a WiFi update never
changes the bootloader.

Every firmware image carries its own identity after the app description:
`PA-FW:`, the firmware's name (`protor2astropixels` or `protor2`) and its
version. `tools/check_image_identity.py` reads it.

## Go back

### `POST /api/update/revert`

Restarts the dome into the firmware in its other slot, about half a second
after answering `ok`. Subject to the Origin rule.

- Only a slot holding a protoR2astropixels image that was kept, or that a USB
  install wrote, and that no upload has touched since, is gone back to; so
  going back cannot loop.
- Going back from a kept image starts the older one as new: it proves itself
  again, and if it cannot, the next restart returns to the image it left.
- Going back from an image still being proven drops that image, and the one
  behind it runs as it was.
- The slots are switched once per start. Asked again before the restart, it
  writes nothing and asks for the restart again.

| `result` | When |
|---|---|
| `ok` | The dome restarts into the previous version. |
| `blocked`, `no previous version` | There is nothing to go back to. |
| `busy` | An upload is running, or the dome is marking its image kept; ask again. |

## WiFi

No route returns a password: each says only whether one is saved.

### Postures

- **On the builder's network** (`station`): every start once a network is
  saved. The dome's own network is off. mDNS answers for
  `astropixelsplus.local`.
- **Its own network** (`ap`): `AstroPixels` at `192.168.4.1`, on first start
  and when the builder chooses it, with the saved passphrase, `Astromech`
  until one is set.
- **Recovery** (`recovery`): power the dome on three times in a row, each
  time within 20 s of the last. It hosts `AstroPixels` on `Astromech`, whatever
  passphrase was set, and keeps the saved settings.

Settings saved by a firmware with another layout of them are cleared when
this one starts; the recovery gesture's count is kept.

A network that cannot be joined never switches the dome to its own network:
`wifi.lastError` says why, and the dome keeps trying. WiFi trouble never
restarts the dome and never undoes a good update.

### `GET /api/wifi`

```json
{"mode":"station","ssid":"Workshop","lastError":"none","bodyIp":"","staPasswordSet":true,"apPasswordSet":false,"apPasswordIsDefault":true}
```

| Key | Meaning |
|---|---|
| `mode` | The saved choice: `station` or `ap`. |
| `ssid` | The saved network. |
| `lastError` | As `wifi.lastError` in [Status](#status). |
| `bodyIp` | The body's address set by hand; `""` when none. |
| `staPasswordSet`, `apPasswordSet` | Whether a password is saved for the network, and for the dome's own network. |
| `apPasswordIsDefault` | The dome's own network still has `Astromech`. |

### `POST /api/wifi`

Form fields, all optional; a field not sent keeps what is saved. Subject to
the Origin rule. Answers in the shared table.

| Field | Value |
|---|---|
| `mode` | `station` or `ap`. |
| `ssid` | The network to join, up to 32 bytes. Empty keeps the saved one. |
| `password` | Its password, up to 63 characters. Empty keeps the saved one, unless `ssid` names another network, which is then taken as open. |
| `apPassword` | The dome's own network's passphrase, 8 to 63 characters. Empty keeps the saved one; it is used the next time the dome hosts its network. |
| `bodyIp` | The body's address, dotted IPv4. Empty clears it. |

| `result` | When |
|---|---|
| `ok` | Saved. The dome joins or hosts about a second after answering, without a restart, when the mode, the network or its password changed, or when the saved settings call for another network than the one it is on. A join still running is stopped first, and one the radio could not start yet is tried again each second. |
| `bad value` | A value the dome cannot use, or nothing to change. Nothing is saved. |
| `busy` | The settings could not be written; try again. A write cut short never leaves a new network name beside the old network's password. |

In recovery, a save that names the network (`mode`, `ssid` or `password`)
leaves recovery. One that only sets `bodyIp` or `apPassword` stays in it. The
dome's own WiFi page always sends `mode`, so a save from it always leaves
recovery, and a new `apPassword` is used at once.

### `GET /api/wifi/scan`

The networks the dome can see, at most 12, strongest first, one entry per
name, hidden networks left out:

```json
{"scanning":false,"ageMs":1500,"networks":[{"ssid":"Workshop","rssi":-48}]}
```

The route never scans itself. While a scan runs, or when there is no list
younger than 10 s, it asks for one and answers `{"scanning":true}` at once;
ask again after about 3 s. A scan that failed (the radio was busy, most often
joining) answers `"failed":true` with the last list, and is not tried again
for 10 s. The answer is always under 1 KB; a list of long names is cut, never
the answer.
A device on the dome's own network may lose it briefly while the dome scans.

## Commands and protoR2link

### `POST /api/cmd`

One MarcDuino command line, in the form field `cmd`, for outside controllers
and tools, and for the body over WiFi. Subject to the Origin rule; a request
with no `Origin`, as the body and curl send, passes it. Every answer is
status `200`, in the shared table:

| `result` | When |
|---|---|
| `unknown` | No command takes the line. |
| `too long` | Longer than 63 characters. |
| `bad value` | Empty, or a line end inside it. One request is one line; a CR or LF at its end is taken off. |
| `blocked` | The command refused it, and `why` says why: `not from the body` for `#PAID`, which counts only from the slip ring, and `needs the slip ring` for `#PAWF`. |
| `ok` | Taken. |

### protoR2link

The link between the body and the dome, as the dome sees it. A line is at most
63 characters and ends at CR or LF; a longer line is dropped whole and counted
in `link.rxOverflow`. The dome takes lines from four entrances:

| Entrance | |
|---|---|
| The slip ring | Serial2, 9600 8N1, RX GPIO16, TX GPIO17. |
| UDP | Port 4901. A packet may carry several lines, split at NUL, CR or LF. |
| USB | 115200. MarcDuino lines only: a line starting with `:`, `#`, `$`, `@`, `*`, `%` or `!`. |
| `POST /api/cmd` | As above. |

**The heartbeat.** The dome sends
`#APHB,fw=p2a,v=<version>,w=<wifi>,ip=<address>` on the slip ring once a
second, and at once when the body's `#PAHB` arrives there. It sends it by UDP
once a second to the body's address (`link.bodyIp`) when it knows one. `v` is
cut to 20 characters, and `ip` is left out while the dome has no address. `w`
says how the dome's WiFi is:

| `w` | |
|---|---|
| `ok` | Joined, or joining with no failure yet. |
| `auth` | Wrong password. |
| `nf` | Network not found. |
| `noip` | Joined, but no address within 15 s. |
| `err` | Another join failure. |
| `ap` | Hosting its own network. |
| `rec` | Hosting its own network after the recovery gesture. |

The line's writer and reader are in `include/dome_link_lines.h`, which both
firmwares build.

**The transport** is `uart` while a `#PAHB` came on the slip ring within
5000 ms, else `wifi` while one came by UDP, else `disconnected`. Losing the link
changes nothing else: nothing moves, nothing stops.

**The body's address** for UDP is, in order: the one set on the WiFi page
(`bodyIp`), the one the body sent over the slip ring
(`#PAID,ip=<address>,host=<name>`), the sender of the last UDP `#PAHB`, then an
mDNS lookup of `artoo` or `firebeetle2`, asked in turn every 10 s while none of
the others is known.

**From the linked body.** The dome marks every line as from the linked body or
not, by where it came in, never by what it says:

- a slip-ring line, while a `#PAHB` came on the slip ring within 5000 ms;
- a UDP line or a `POST /api/cmd` from the `#PAID` address or the address set
  on the WiFi page, also after the slip ring went quiet;
- never a USB line, nor a line from the last UDP sender or an mDNS answer.

`#PAID` counts only as a slip-ring line from the linked body: one that came
while a `#PAHB` came on the slip ring within 5000 ms. Sent by UDP, USB or
`POST /api/cmd` it answers `blocked`, `not from the body`, and changes nothing.
That is all the dome checks: it cannot tell a line the body wrote on the slip
ring from one the body passed on there for someone else. Keeping other
devices' link lines off the slip ring is the body's part: the body refuses to
queue a line headed `#PAID`, `#PAWF` or `#PAHB`, one with a control
character inside it, or one whose first byte the dome's reader would drop,
from anyone but its own link task.

**The dome's own lines** to the body go out one a pass on the transport shown:
on the slip ring while `uart`, by UDP to `link.bodyIp` while `wifi`. While the
link is `disconnected` they are dropped and counted in `link.txDropped`.

**The WiFi share.** On the builder's press (`POST /api/dome/wifi-share` on the
body) the body sends the name and password of the network it is on, over the
slip ring only, in at most 7 lines of at most 52 characters, the bytes in hex:

- `#PAWF,<i>,<n>,s,<hex>`: part `i` of `n`, the network's name;
- `#PAWF,<i>,<n>,p,<hex>`: its password, none for an open network;
- `#PAWF,<n>,<n>,end,<crc>`: last, the CRC-32 of the name then the password.

The dome takes `#PAWF` only as a slip-ring line from the linked body; from UDP,
USB or `POST /api/cmd` it answers `blocked`, `needs the slip ring`, and keeps
nothing. A share starts at its first line, and is dropped on a gap of more
than 5 s, a line out of its place, or a wrong CRC. A whole share is stored as
the station network, as a save on the WiFi page stores it, and the dome joins
it; it answers `#APWF,ok` once the settings are stored, and `#APWF,bad` for a share
it dropped, or could not hand to its network task or store. Every share ends in
an answer: an end line with no share in progress is answered `#APWF,bad`. The heartbeat's `w` then says how the join went. No log line, status
key or answer carries the name or the password, and the dome wipes each copy of
a `#PAWF` line it held once it is used. The serial driver's own receive buffer
is the framework's, and is not wiped.

## Over-the-air push

`make ota BUILD_ENV=astropixels OTA_IP=<the dome's address>` pushes a build over
ArduinoOTA. `tools/ota_upload.py` first asks `GET /api/identity` for `board`
and refuses unless it is `astropixels`, then refuses unless the image reads as
protoR2astropixels. A pushed image proves itself like an uploaded one.

The dome takes a push only once its running image is kept, and none after it
has been set to restart into another image. Its ArduinoOTA asks a fixed
password, which `tools/ota_upload.py` sends for an `astropixels` target. It is
written in this repository and is not a secret: it only turns away a push that
did not come through the tool, such as a plain PlatformIO upload aimed at
192.168.4.1, the default address of both controllers' access points.

## Pages and the body's sections

`GET` of any other path is served from the pages embedded in the firmware, or
answers 404 with `unknown`:

- `/` (the Status page), `/wifi.html`, `/update.html`, and their styles and scripts;
- `/shared/<module>`, the modules the dome's pages and the body's sections share;
- `/body/<path>` and `/body/shared/<module>`, everything the body's web loads
  from the dome.

Each is sent gzip-encoded (`Content-Encoding: gzip`), in chunks of at most
2,048 B, with `Cache-Control: no-cache`.

### How the body's pages load a section

The body keeps one loader, `data/dome_loader.js`; everything else a dome
section needs comes from the dome:

- The loader finds the dome from the body's `dome_link` (`serves_sections`
  with an `address`) and asks `GET /api/identity`, which must answer
  `board: "astropixels"` within 2000 ms.
- It then loads, as plain scripts and once per page view, each module the
  identity names in `shared`, in that order, from `/body/shared/`, and then
  `/body/<section>.js` for each section the page mounts. Every URL carries
  `?v=<identity version>`, so a section is always the running firmware's.
  A module added to `shared/load_order.txt` loads with no change to the body.
- A section registers itself with
  `PADome.registerSection(name, { mount(el, ctx), unmount(el) })`. `ctx`
  carries `base` (the dome's address), `identity`, `api`
  (`shared/dome_api.js` bound to `base`), `words` (`shared/dome_words.js`),
  `events` and `onDomeLost(fn)`.
- `ctx.events.subscribe(type, fn)` is the page's one stream from
  `GET /api/events`, shared by every section; it calls `fn(type, payload)`
  and returns an unsubscribe. A stream the dome refuses reaches every
  subscriber as `busy`, and a section then reads `GET /api/status` no more
  than once every 5 s. A section never opens a stream of its own.
- A section never finds the dome itself and never reads `dome_link`. When the
  dome goes, the loader calls `unmount()` and shows its own line instead.
- A page mounts a section under a heading, which the loader's lines share, so
  a line always has a subject; `ctx.heading` gives the section the same words.
  With no dome that serves sections, the mount stays hidden and the page looks
  as it did.
- `ctx.bodyVersion` is the body's own firmware version, for a notice that the
  two firmwares differ.
- Only a mount the page makes with `offerWifiShare` carries the WiFi share
  (ADR 0072 point 13). While the dome is off the body's network and the link
  is on the slip ring, the loader's line adds a button that has the body send
  its own WiFi name and password to the dome over the slip ring: a POST to the
  body's `POST /api/dome/wifi-share`, same origin, with no fields. Nothing goes
  to the dome from the browser, and the page never holds the password. The
  outcome comes from the body's `dome_link.wifiShare`, shown only for a press
  made on that page. A loaded section offers the same button through
  `ctx.wifiShare`: `network()` resolves to the body's network name, and
  `offer(el)` puts the button into `el`; the loader hides it whenever the link
  is not on the slip ring.
- A section is drawn with the body's styles, and may use the body's own
  modules where the page loads them, such as `PAUpdateFlow`
  (`data/update_flow.js`) and `PAOverlay`. These come from the other
  controller's firmware and may be of another version than the section, so a
  section uses only what it checks is there, and leaves out what it cannot
  find.
- The page's one upload is `PAUpdateFlow.claim()`: the Firmware section's
  upload to the dome and the body's own uploads refuse each other while one
  runs. An upload to the dome makes it restart, so the link goes quiet and the
  loader takes the section down mid-way; the upload runs apart from the
  section and keeps its state in the page's `sessionStorage`, and the section
  the new firmware serves shows the outcome.

## Web server protections

The dome runs the body's web server and all its protections, from the same
files and with the same values: request admission by free memory, the accept
rate limit, the response deadline, the request body ceiling and the Busy
Recovery Page. Their counters are the ones `GET /api/status` and
[`GET /api/health/detail`](#get-apihealthdetail) report. `GET /api/status`,
`GET /api/events` and `GET /api/health/detail` are on the Diagnostic Floor:
they are admitted at a lower memory floor than every other request.
