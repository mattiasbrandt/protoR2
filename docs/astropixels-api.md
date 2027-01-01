# protoR2astropixels API Reference

The HTTP API of protoR2astropixels, the Dome Controller firmware (ADR 0072).
The body's web is the dome's main web: the body's pages call these routes on
the dome directly over WiFi, and the dome's own pages use them too. Every
route `astropixels/src/web/routes.cpp` registers is documented here.
protoR2astropixels is in development.

The dome serves on port 80 at its default access point address,
`http://192.168.4.1` (network `AstroPixels`, passphrase `Astromech`).

## Table of Contents

- [Answers](#answers)
- [The Origin rule](#the-origin-rule)
- [Status](#status)
- [Events](#events)
- [Identity](#identity)
- [Logs](#logs)
- [Restart](#restart)
- [Firmware update](#firmware-update)
- [Go back](#go-back)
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

Every POST checks its `Origin` header before it acts:

- A POST whose `Origin` is present and is not one of the dome's own origins
  answers `403` with `blocked` / `not from the body`, and does nothing.
- The dome's own origins are `http://<its current IP>`,
  `http://astropixelsplus.local` and `http://192.168.4.1`.
- The `Host` header is never compared.
- A POST with no `Origin` acts: tools such as curl send none.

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

## Events

### `GET /api/events`

The dome's status and log as a server-sent event stream, for the body's
pages. The dome's own pages do not open it.

| Event | Data |
|---|---|
| `status` | The `GET /api/status` document. Sent when the dome's state, its update or its last upload changes, at most twice a second, and at least every 5 s. |
| `log` | One new log line. |

At most two streams are open at once. A third answers `503` with `busy`; poll
`GET /api/status` every 5 s instead. A client that stops reading for 250 ms
is dropped, and `EventSource` reconnects by itself.

## Identity

### `GET /api/identity`

```json
{"board":"astropixels","firmware":"protor2astropixels","version":"v1.12.0","provides":["panels","holos","lights"],"shared":["dome_words.js"]}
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

## Over-the-air push

`make ota BUILD_ENV=astropixels OTA_IP=192.168.4.1` pushes a build over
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

- `/` (the Status page), `/update.html`, and their styles and scripts;
- `/shared/<module>`, the modules the dome's pages and the body's sections share;
- `/body/<path>` and `/body/shared/<module>`, everything the body's web loads
  from the dome.

Each is sent gzip-encoded (`Content-Encoding: gzip`), in chunks of at most
2,048 B, with `Cache-Control: no-cache`.

## Web server protections

The dome runs the body's web server and all its protections, from the same
files and with the same values: request admission by free memory, the accept
rate limit, the response deadline, the request body ceiling and the Busy
Recovery Page. Their counters are the ones `GET /api/status` reports.
