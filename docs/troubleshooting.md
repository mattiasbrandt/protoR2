# Troubleshooting — crash/coredump + heap (agents + operators)

Procedures for diagnosing body-controller crashes (`resetReason=PANIC`), heap
exhaustion, and the flashing constraints that affect how you collect evidence.
Written for both the operator and a troubleshooting agent: each section is a
concrete, ordered procedure with exact commands and decision points.

Base URL: `http://artoo.local` — the artoo-esp32 controller's default mDNS name
(or the device IP — `GET /api/wifi` → `staIp`, or `10.0.0.22` if mDNS is
flaky). A FireBeetle 2 controller answers at `http://firebeetle2.local`
instead; the two boards default to different names so they never contest each
other on the same LAN (#242). On the Artoo PCB, all HTTP probes work on the
**seated** controller; esptool flash/write operations do **not**. USB serial monitoring
remains readable with the reset caveat below.

---

## 1. A crash happened (`resetReason=PANIC`) — get the backtrace

The firmware saves an **ELF coredump to flash** on a PANIC (abort/exception/WDT),
retrievable over HTTP. This works seated (no USB needed).

```bash
# 1. Is there a coredump waiting?
curl -s http://artoo.local/api/coredump/status            # {"present":true,"size":...}

# 2. Fetch it (raw coredump-partition image).
curl -s http://artoo.local/api/coredump -o coredump.elf

# 3. Decode. Put a WORKING xtensa GDB on PATH first (see gotcha below), then:
GDB_DIR="$HOME/.platformio/packages/tool-xtensa-esp-elf-gdb/bin"
PATH="$GDB_DIR:$PATH" ~/.platformio/penv/bin/esp-coredump \
  --chip esp32 \
  info_corefile --core coredump.elf --core-format raw \
  .pio/build/artoo_esp32/firmware.elf

# 4. After analysing, clear it so the NEXT crash is captured.
curl -s -X POST http://artoo.local/api/coredump/erase
```

The decode prints the panic reason, the crashed task, registers, and per-task
backtraces. Endpoints: see [api.md](api.md) (System and OTA).

### Decode gotchas (these cost real time)

- **`--chip esp32` is a GLOBAL option** — it goes BEFORE the `info_corefile`
  subcommand, not after. Wrong order: `esp-coredump: error: unrecognized
  arguments: --chip ...`.
- **`--core-format raw`** — the bytes from `/api/coredump` are the raw
  coredump-partition image (not a host ELF), so pass `raw`, not the default.
- **Use the modern GDB, not the old toolchain one.** esp-coredump shells out to
  `xtensa-esp32-elf-gdb`. The one in `toolchain-xtensa-esp32/` is python2.7-linked
  and dies on a modern host with `error while loading shared libraries:
  libpython2.7.so.1.0` → esp-coredump then reports a confusing `BrokenPipeError`
  in `pygdbmi` (NOT a Python-3 / pygdbmi bug — gdb just never started). The
  working one is `tool-xtensa-esp-elf-gdb/bin/xtensa-esp32-elf-gdb` (esp-gdb 16.3,
  no python2.7 dep) — put its dir first on `PATH` as shown above.
- **The `firmware.elf` MUST be the exact crash-time build** (same git hash as
  `GET /api/status` firmwareVersion / the committed `data/fw-version.json`).
  A mismatch shows as a GDB/TCB evaluation error in `print_crashed_task_info`
  (symbols/addresses don't resolve). Keep the elf for each deployed version, or
  `git checkout` that commit and rebuild.

If you cannot run GDB at all, `/api/profiler` (profiler build) reports
`lastFail.bt` (raw PCs), which you can decode statically. See
[Decoding a `lastFail` backtrace](#decoding-a-lastfail-backtrace): the PCs need
their top two bits replaced before `addr2line` will resolve them.

If `/api/coredump/status` returns `{"present":false}` after a crash: either the
crash predates the coredump partition (issue #8), or the reset
was not a PANIC (`GET /api/status` → `resetReason`: `POWERON`/`SW`/`EXT` = clean
reset, not a crash). A clean reset has no coredump.

---

## 2. Suspected heap exhaustion / OOM

Symptom: PANIC under load, or OTA failing mid-transfer, or sluggish HTTP. Root
class on this board is **internal-heap exhaustion** → failed allocation →
(exceptions-disabled) `abort()` -> PANIC. See issue
[#8](https://github.com/mattiasbrandt/protoR2/issues/8).

### Quick read (any build, over HTTP)

```bash
curl -s http://artoo.local/api/status | grep -oE '"(heapFree|heapMin|heapLargest8bit|sseClients|tcpAcceptRejectHeap|tcpAcceptRejectRate|resetReason)":[^,}]*'
```
- `heapMin` is the low-water mark since boot on a shipping build. A floor below
  ~10-20 KB is unsafe. **On a profiler build it is not:** see
  [Deep read](#deep-read-profiler-build).
- `heapLargest8bit` is the number that matters: the largest allocatable DRAM
  block. Healthy rest is ~20 KB on a fresh boot and ~12-14 KB after any heavy
  connection churn (a bounded one-time warm-up, not a leak). The admission
  floors sit at 7.5-9 KB; sustained readings near them mean requests are
  being shed.
- `heapFree`, `heapMin` and `heapLargestBlock` are the Internal Data Heap
  (IRAM and the ESP32-P4's PSRAM left out), the same reading on every door.
  Figures recorded before #381 read a pool that counts artoo's ~41 KB of IRAM,
  so they are not comparable with today's.
- `tcpAcceptRejectHeap`/`tcpAcceptRejectRate` climbing during normal use =
  the accept guards are shedding; check what is generating connection churn.

### The quick read returns nothing at all — go to serial

Under deep heap pressure the quick read above stops answering: `curl` gets no
body, no JSON, nothing. That is not the controller being dead. **The serial
Console keeps answering below the floor where HTTP stops**, and
`system.status.health` still gives you the heap numbers.

```bash
python3 tools/console_client.py --port /dev/ttyUSB0 --send system.status.health
# or sit at the Console interactively, with the port resolved for you:
make console
```

```text
< id=9 type=begin operation=system.status.health
< id=9 type=field name=heapFree value=...
< id=9 type=field name=heapLargestBlock value=...
< id=9 type=field name=heapLargest8bit value=1076
< id=9 type=field name=allocBlocks value=...
< id=9 type=field name=httpSocketsOpen value=...
< id=9 type=field name=sseClients value=...
< id=9 type=end status=ok outcome=completed
```

> **`heapLargest8bit` on that record is the number admission sheds by** — the
> Buffer Reading, the same key and the same value as on `/api/status`
> (`captureHealthSnapshot()`, `src/web/api_status_serializers.cpp`, reading
> through `include/heap_reading.h`). `heapLargestBlock` beside it is the
> Internal Data Heap, the droid's own RAM. On artoo, which has no PSRAM, the
> two read about the same; on the ESP32-P4 the Buffer Reading counts PSRAM
> and can be megabytes larger, so a low `heapLargestBlock` there is internal
> RAM running out while admission still sees room. Records taken before
> #381 had only `heapLargestBlock`, and it held the 8-bit pool.

`system.status.health` answers with seventeen fields — estop, the two SBUS
flags, web control, the WiFi and filesystem flags, `heapFree`, `heapMin`,
`heapLargestBlock`, `heapLargest8bit`, `allocBlocks`, `httpSocketsOpen`,
`sseClients`, `wifiRssi`, `uptimeMs` and `resetReason`.

`allocBlocks`, `httpSocketsOpen` and `sseClients` tell apart what holds the
heap after a load has ended (#467), read once idle, once under the load and
once after the client has closed:

- `httpSocketsOpen` still high after the close: sessions the server never saw
  end are holding it.
- Sockets back to idle but `allocBlocks` still raised: something other than
  the sockets holds the memory.
- Both back at their idle readings: the hold existed only under the load.

The admission refusal and Core 1 counters below are **not** among them and
have no Console operation today: read them from `/api/status` once HTTP
answers again.

Why HTTP goes dark while serial does not:

- **Connection admission sheds first, at `PA_ACCEPT_MIN_LARGEST_FREE_BLOCK`
  (8500).** It runs in the socket-accept callback, before any HTTP parsing,
  so the connection is closed before the request layer ever sees which path
  was asked for (`src/web/web_admission_psychic.cpp`,
  `admissionOpenCallback()`).
- **`/api/status` has a lower floor of its own — and it never gets to use
  it.** `webPathIsDiagnostic()` exempts `/api/status`, `/api/profiler`,
  `/api/coredump` and the event stream down to
  `PA_ADMISSION_MIN_LARGEST_FREE_BLOCK_DIAG` (7500) instead of the ordinary
  9000, but that test is a *request*-layer test. When the accept guard is the
  one refusing, the exemption is never reached.
- **Serial is behind none of it.** The Console task owns the serial port and
  needs no network, no socket and no connection admission, so the only
  resource it depends on is the one the log ring and its own static buffers
  already hold.

Which layer refused is the fastest way to tell this case apart from a crash or
a WiFi fault. Read the counters from `/api/status` once the board is back:

- `tcpAcceptRejectHeap` climbing with `refusedHeapFloorDiag` still **0** is
  this case exactly: connections shed at accept, so nothing was classified as
  diagnostic.
- `refusedHeapFloor`/`refusedHeapFloorDiag` climbing instead means requests
  were reaching the request layer and being refused there — a shallower
  pressure, and `/api/status` may well still answer.

When the heap is driven below all three floors (accept 8500, ordinary request
9000, diagnostic 7500), `/api/status` can return nothing at all while
`system.status.health` still answers in full over serial, and the droid
recovers without a reset once the load stops. Core 1 is untouched throughout
(`failsafeCount` and `queueOverflowCount` stay 0).

Attach safely first — see [Console interactive
session](#console-interactive-session) below and
[console.md](console.md#attach-a-serial-terminal); on the artoo-esp32 that
means unseating the controller.

### Watching memory through a test run: `make bench-auto`

To see what a run of tests does to the heap, do not poll `/api/status` with
`curl` in a loop. **Each `curl` opens and closes a socket**, and that is two
pressures of its own:

- connection churn is the heap pressure ADR 0023 measured;
- the admission guard walks the heap to refresh its cached sample on an
  accept once the sample interval has passed (`src/web/web_admission.cpp`).

A `curl` once a second drove `heapMin` far lower, with more failed
allocations, than one keep-alive connection over the same run (#355).

`make bench-auto` (`tools/bench_auto.py`, [console-client.md](console-client.md))
runs a bench session's automated half and polls once a second over **one**
keep-alive connection. It charges each counter move to the step it happened in
and flags failed allocations, heap-floor refusals, resets and a Buffer Reading
below the admission floor. On a profiler build it also records `lastFail` at
each step's end.

```bash
make bench-auto BENCH_ROWS=tools/bench_rows/artoo_esp32.txt HTTP_BASE=http://10.0.0.22 IMAGE=artoo
```

**The 1 Hz samples will not show the dip itself.** The dips last well under a
second, so a sample can sit far above the `heapMin` the same step reached.
Read `failedAllocs` and `heapMin` as counters that moved inside a step, not as a
series.

### Deep read (profiler build)

Flash `artoo_esp32_profiler`: the product image plus `PA_HEAP_PROFILE=1`, logging
at Debug (`PA_LOG_LEVEL=4`). Its `PA_AUDIO_DRIVER=AUDIO_CHIRP` names only the
factory-default sound module (ADR 0042), so a board that already has a sound
member keeps it. `GET /api/profiler` adds:
- per-task stack high-water marks
- a failed-allocation **counter + `lastFail`**: size, caps, and a backtrace of raw
  PCs; see [below](#decoding-a-lastfail-backtrace)
- mode-scoped low-water snapshots
- largest block and fragmentation

Two things make this build different from the one you ship, so use it to learn
**what** fails, never **how much**:

- **Debug logging** sends more over the live-log stream, so more WiFi TX, so
  more heap pressure than a shipping build under the same load.
- **`heapMin` is a window, not a boot-long mark.** The profiler keeps an IDF
  local-minimum monitor open all the time
  (`heap_caps_monitor_local_minimum_free_size_start`, `src/web/api_profiler.cpp`),
  and while one is open every minimum reading, `/api/status` `heapMin` included,
  is that window's (`esp_heap_caps.h`). A new window opens on every dome, RC,
  audio or live-update stream connect and disconnect
  (`src/tasks/safety.cpp`, `src/web/api_profiler.cpp`), so in
  practice on nearly every page load. `heapMin` can go **up** between two
  readings.

```bash
curl -s http://artoo.local/api/profiler | grep -oE '"(heapFree|heapMin|heapLargest|fragRatio|failedAllocs)":[0-9.]*'
curl -s http://artoo.local/api/profiler | grep -oE '"lastFail":\{[^]]*\]\}'   # size/caps + bt PCs
```

#### Decoding a `lastFail` backtrace

The hook stores raw Xtensa return addresses, whose top two bits hold the call
window size, e.g. `0x801bbc38`. `addr2line` resolves none of them as they are
(`?? ??:0`). Replace the top two bits with `0x40000000`, as IDF's own panic
handler does (`esp_cpu_process_stack_pc`), and use the **profiler build's** ELF,
from the same commit as the board:

```bash
~/.platformio/packages/toolchain-xtensa-esp-elf/bin/xtensa-esp32-elf-addr2line -pfiaC \
  -e .pio/build/artoo_esp32_profiler/firmware.elf \
  $(python3 -c "import sys; print(' '.join(hex((int(p,16)&0x3fffffff)|0x40000000) for p in sys.argv[1:]))" \
    0x800826f0 0x801bbc38 0x801b9a30)
```

(Command substitution rather than a variable: zsh does not word-split an
unquoted `$VAR`, so a variable holding the list reaches `addr2line` as a single
argument.)

The first two frames are always the hook's own (`heap_caps_alloc_failed`,
`heap_caps_malloc`). The frame after them is the caller that failed. Frames
inside the WiFi blob name a function but no file (`esf_buf_alloc_dynamic at ??:?`).

#### Failed allocations in a page-load burst: the WiFi driver's packet buffers

Seen on artoo (#355): `failedAllocs` climbs during
page loads, yet nothing visibly breaks. Every decoded `lastFail` was the WiFi
driver's own dynamic packet buffer:

| Direction | Size, caps | Decoded path |
|---|---|---|
| RX | 1,696 B, `0x1800` | `esf_buf_alloc_dynamic` <- `esf_buf_alloc` <- `ppTask` |
| TX | 1,622 B, `0x80c` | `esf_buf_alloc_dynamic` <- `ieee80211_alloc_tx_buf` <- `esp_wifi_internal_tx` <- `low_level_output` (`wlanif.c`) |

The driver allocates these per packet from the same internal heap as everything
else (`CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER`, up to 32 TX and 32 RX), so a burst of
page-load traffic drains it for a moment. A failed TX buffer hands lwIP a memory
error and TCP resends, which is why no page fails. The admission guard does not
see these allocations: they are not web-handler memory.

The artoo configuration that bounds the burst is #436, and its rationale is in
`platformio.ini` under `[artoo_envelope]`.

> **Heap-hook safety (learned the hard way, #8):** the alloc-failed hook runs IN
> the failing allocation's context, on that task's stack. It must be
> **allocation-free** — an earlier version logged via `Print::printf`, which
> mallocs; under heap exhaustion that malloc also failed and re-entered the hook,
> recursing until a task stack overflowed (decoded from a coredump: a 64-byte
> mDNS alloc on the lwIP `tiT` task — `tiT` was the victim, not the cause). The
> hook now only counts + captures raw PCs behind a reentrancy guard; the handler
> formats them. Same rule for any future heap/ISR hook: no malloc, no
> `Print::printf`, no `String`.

Method (from issue #8 / Codex review): **remove project-owned heap pressure and
attribute before tuning system/WiFi buffers.** Use the failed-alloc backtrace to
identify the *failing* caller, and the per-task/mode evidence to find the
*consumer*. `CONFIG_HEAP_TASK_TRACKING` is an attribution tool (has overhead),
not a final-margin measurement.

### Per-run sequence evidence

For a misbehaving body-owned `DM:*` run, `GET /api/seq/last-run` gives the TX
stream, cleanup emitted, net-open/touched ring masks, inferred effect scopes,
outcome+reason, retained-TX truncation, and body-local queue-full/retry counts.
It does not sample the dome controller's `/api/health.cmd_queue.queue_full_count`;
compare that value separately when diagnosing remote dome ingress drops.

---

## 3. Flashing constraint (READ before collecting USB evidence)

**On the Artoo PCB, the seated controller cannot be USB-flashed or have flash
memory read by esptool.** GPIO15 is `PIN_SBUS1_RX`, a strapping pin; the SBUS receiver fights
download-mode strapping and the PCB loads the EN/GPIO0 auto-reset circuit, so
esptool reports *"Download mode detected, but no sync reply / TX path seems
down"*. USB serial monitoring is a separate read path
and remains available as described below.

- **Seated → use OTA** (`make ota OTA_IP=...`) and **HTTP** for all evidence
  (`/api/coredump`, `/api/profiler`, `/api/logs`, `/api/status`). This is the
  normal path and why the coredump/profiler evidence is exposed over HTTP.
- **USB flash → unseat the ESP32**, then
  `make flash UPLOAD_PORT=/dev/ttyUSB0`, then reseat. The sound module is not a
  build choice: pick it on Configuration; it takes
  effect at the next start.
  A partition-table change (e.g. the
  coredump partition) needs this full USB flash + `uploadfs`; OTA does not rewrite
  the partition table.

### OTA fails with `[ERROR]: No response from device` (host firewall)

Applies to **both boards** — nothing in this path is board-dependent.

The board is not the problem. `espota.py` prints `Waiting for device...` and then
blocks on `sock.accept()` on a **TCP** listener it opens on the *host*, with a
hardcoded 10 s timeout (`--timeout`/`OTA_TIMEOUT` do not extend this specific
wait — that flag covers the invitation/result timeout, and
`tools/ota_upload.py --transfer-timeout` patches a *different* hardcoded 10 s,
the per-chunk transfer one). The device receives the OTA invitation, accepts
it, and tries to connect back to that host port — `ArduinoOTA error: 2
update=0 No Error` followed by `error: 4 update=12 Aborted` in the board's own
log means the device could not open the TCP connection *back*, i.e.
`OTA_CONNECT_ERROR`. On a host with a default-deny inbound firewall (e.g.
`ufw` with `DEFAULT_INPUT_POLICY="DROP"`), that inbound connection is silently
dropped, and by default espota chooses a **random** host port each run, so
there is no single rule to add ahead of time.

Fix: `make ota`, the OTA path of `make uploadfs`, and the interactive wizard
(bare `make`) pin that host port to a fixed value -
`OTA_HOST_PORT`, default **32320** — via `tools/ota_upload.py --host-port`.
Allow it once on your host:

```bash
sudo ufw allow from 10.0.0.0/24 to any port 32320 proto tcp   # match your LAN CIDR
```

Override the port with `OTA_HOST_PORT=<port>` (CLI or `user.mk`, see
`user.mk.example`) only if 32320 is already taken on your machine — otherwise
firewall the default instead of moving it, so the rule above keeps working.

### The image's IDF app descriptor version is NOT the firmware version

Applies to **both boards**.

Every image carries **two** version strings, and they disagree by design:

| String | Source | Reported by |
| --- | --- | --- |
| `PA_FIRMWARE_VERSION` | `tools/extract_version.py`, at project build time | `/api/status` `firmwareVersion`, `data/fw-version.json` |
| ESP-IDF app descriptor | baked into `libesp_app_format.a` in the **framework-libs pool**, at *framework-lib compile* time | `esptool image_info`, `esp_app_get_description()`, OTA tooling that inspects the descriptor |

Two consequences, both of which have cost time:

- **The descriptor names whichever commit the tree was on when the framework
  libs were last recompiled**, not the commit being flashed. Those recompiles
  are rare (only a `custom_sdkconfig` change forces one), so it goes stale and
  stays stale.
- **The descriptor is always `-dirty`.** ESP-IDF derives it from a raw
  `git describe --dirty`. `data/fw-version.json` and `data/fs-version.json` are
  tracked, rewritten by every build, and their committed content is hundreds of
  commits stale, so the tree is never clean at build time.
  `tools/extract_version.py` excludes exactly those two files for exactly
  this reason; IDF has no such exclusion and cannot be told about one.

**Trust `/api/status` `firmwareVersion` (or `data/fw-version.json`). Do not read
provenance out of the app descriptor.** Nothing in `src/`, `include/` or
`bench/` reads it — grep for `esp_app_get_description` / `esp_app_desc`
returns zero hits — so it is inert for the firmware and misleads only humans and
external tooling.

To make the descriptor name the current commit you must force a framework-lib
rebuild, which runs `check_reinstall_frwrk()` ->
`pm.install(...)` -> `call_compile_libs()` in the platform's
`builder/frameworks/arduino.py`. That path **re-extracts pristine libs before
recompiling them**, so an interrupted run leaves stock lwIP settings behind a
stamp claiming they were rebuilt. Hold the build lock, let it finish, and verify
with `make check-envelope BUILD_ENV=<env>` afterwards. It removes the staleness
but **not** the `-dirty` suffix.

Removing `-dirty` needs a repo-wide decision that has not been taken: either
untrack the two version stamps (they are tracked on purpose, so CI can
regenerate them on `main` without a firmware build) or feed IDF a generated
`version.txt`. Both change behaviour beyond this file and need their own
verification run.

### Serial monitor caveat

> [!IMPORTANT]
> Attaching a host terminal does **not** reset the artoo-esp32 -- with one
> exception, which resets every single time (32 unseated open/close trials on a
> CP2102 bridge).

**The transport.** The artoo-esp32 brings the controller's UART0 out through an
on-board CP2102 USB-UART bridge, so the host sees `/dev/ttyUSB*` at 115200 8N1.
Every trial below ran over that link with the controller **unseated** -- the
ESP32 out of the PCB; the seated arm is addressed at the end of this section.

**Safe: use any of these.** Five trials each, zero resets.

| Attach method | resets |
|---|---|
| `tools/console_client.py` (default POSIX `O_NOCTTY`/termios backend) | 0/5 |
| `pio device monitor` | 0/5 |
| `picocom` | 0/5 |
| `cat` after `stty -F <port> -hupcl` | 0/5 |
| `cat` after `stty -F <port> hupcl` | 0/5 |

**Unsafe: `tools/console_client.py --pyserial`.** 7/7 resets, and 2 of those 7 also
left the board **stranded off the network** -- silent on serial and absent from
WiFi, because it came up in the ROM download stub instead of the application.

Why, from the source rather than from inference: `open_pyserial_port()` sets
`dtr = False` and `rts = False` *before* `Serial.open()`, and pyserial's
`serialposix.Serial.open()` then calls `_update_dtr_state()` and
`_update_rts_state()` as two **separate** ioctls after the open. DTR and RTS are
therefore driven low one after the other rather than together, and DTR is left
low across the transition. Every other method above raises and lowers both lines
together, and `TIOCMGET` shows both asserted after open and still asserted after
close.

> [!NOTE]
> That paragraph describes what the **host driver** does to DTR/RTS. The EN and
> GPIO0 transitions at the chip were **not** captured: there is no logic analyser
> or scope on this bench, so the board-side auto-reset behaviour remains
> `UNKNOWN`. Nothing here should be read as a waveform measurement. Verification
> step if an instrument is acquired: a 4-channel capture at >= 1 MS/s on DTR, RTS,
> EN and GPIO0 across a port open with each client above.

**Recovering a stranded board.** Deassert DTR (so GPIO0 is high and the chip boots
the application, not the download stub), then pulse RTS to cycle EN:

```python
import serial, time
s = serial.Serial('/dev/ttyUSB0', 115200)
s.dtr = False        # GPIO0 high -> boot the app image
s.rts = True         # EN low  -> hold in reset
time.sleep(0.2)
s.rts = False        # EN high -> boot
s.close()
```

A successful recovery prints `rst:0x1 (POWERON_RESET),boot:0x13 (SPI_FAST_FLASH_BOOT)`.
If it prints a `DOWNLOAD_BOOT` mode instead, DTR was still asserted.

**The rule:** pick any safe method above, and **never change DTR or RTS after the
port is open**. A deliberate post-open toggle resets the board every time -- that
is how the matrix above was proven able to detect a reset at all, rather than
merely never firing.

**Anchoring a reset.** Two independent anchors, because a missed serial capture
looks identical to "no reset": the ROM boot banner (`rst:0x...`) in the serial
stream, **and** `resetReason` + `uptimeMs` from `/api/status` over HTTP either
side of the attach. The HTTP anchor does not travel over the serial path.
`resetReason` distinguishes causes: `PANIC` = real crash; `POWERON`/`EXT` =
external/serial reset.

**A third anchor, and the only one that lives entirely on the serial path: the
Console's Request ID.** The counter is a firmware global initialised to 1 at
boot (`g_nextRequestId`, `src/console/console_module.cpp`) and shared by both
adapters, so it can skip numbers while someone is using the dashboard but it
restarts only when the firmware restarts. Detach, attach again, send one
command: an id that carries on from where the last session stopped is proof
the board stayed up, with no HTTP call and no boot-banner capture needed.

USB serial *read* works seated (RX only); only flashing needs the blocked
TX/bootloader path (GPIO15/SBUS strapping). **The seated arm of this matrix was
not run** -- seated measurement is not available on this bench -- so every row
above is an unseated result.

### Console interactive session

The Controller Console ([console-protocol.md](console-protocol.md)) is
bidirectional and needs a raw-mode terminal (section 8): Tab and cursor bytes
must reach the firmware unedited, and local echo must be off (the firmware
echoes). Three clients are supported below, all built on attach methods
measured 0/5 resets in the matrix above; use whichever is already on your
machine.

> [!IMPORTANT]
> This section proves only what the host side of each client does --
> `open()` ordering, DTR/RTS flags, default local-echo state -- read from each
> tool's own source (pyserial's `miniterm.py`, PlatformIO's
> `device/monitor/command.py`, picocom 3.1's `picocom.c`). Whether the
> underlying open resets the artoo-esp32 is the attach matrix's measured
> result above, not re-measured per client here; nothing below is a new
> board-reset trial.

**`python3 tools/console_client.py --interactive`** -- this repo's own tool,
nothing extra to install. Extends the exact open the read-only default uses
(still no DTR/RTS touch, still `O_NOCTTY`) with a write path and a raw local
terminal. Its other two modes, the scripted directives and the exit codes are
in [console-client.md](console-client.md); `make console` is the same thing
with the port resolved for you.

```
python3 tools/console_client.py --interactive
```

- **Ctrl-C exits the session locally**, matching the convention already
  documented for every supported Console terminal below and in
  [console.md](console.md#attach-a-serial-terminal): "that is your terminal
  program's own default key, not something the firmware does". The firmware
  never acts on an inbound Ctrl-C byte (console-protocol.md section 8 says it
  "never attempts to close a terminal it does not own"), so this tool
  consumes Ctrl-C itself rather than sending it -- it is never forwarded to
  the port.
- `--interactive --pyserial` together is refused with an error: `--pyserial`
  is the unsafe backend measured 7/7 above, and is never valid for a client an
  operator is told is safe.

**`pio device monitor -e artoo_esp32`** -- already configured for this
project: the `artoo_esp32` env in `platformio.ini` ships `monitor_raw = yes`
(its comment names the same reason -- the Console's VT100 backspace sequences
need raw passthrough), so no `--raw` flag is needed here. Always pass
`-e artoo_esp32` explicitly rather than relying on environment autodetection.
Ctrl-C exits by default (`device/monitor/command.py`'s `--exit-char` default
is `3`, i.e. Ctrl-C) -- this is the tool [console.md](console.md) already
describes.
**Never pass `--dtr` or `--rts`.** Read from `device_monitor.py`/
`miniterm.py`: those flags are forwarded straight to pyserial's
`serial_instance.dtr`/`.rts` *before* `.open()` -- the identical ordering that
makes `console_client.py --pyserial` unsafe above. Left unset (the default),
neither line is touched at open, matching the matrix's measured `pio device
monitor` row.
- **Do not press Ctrl-T Ctrl-R or Ctrl-T Ctrl-D while attached.** Those are
  miniterm's own live RTS-toggle and DTR-toggle keys (Ctrl-T is its menu key,
  read from `miniterm.py`'s `handle_menu_key()`).

**`picocom -b 115200 -q --imap "" --omap "" <port>`** -- the exact invocation
measured 0/5 in the attach matrix. Read from picocom 3.1 source (the version
in Arch's `extra` repo at time of writing; the exact version on the #214
bench is not recorded, so re-check this against `picocom --help`/`man
picocom` if the installed version differs): local echo defaults off (matches
the Console's requirement -- do not add `--echo`), and DTR/RTS are only
actively driven at open when `--lower-rts`/`--raise-rts`/`--lower-dtr`/
`--raise-dtr` are given, none of which appear above, so the port opens with
both lines untouched exactly as measured.
- **Ctrl-C does *not* exit picocom** -- unlike the two clients above, picocom
  only binds its escape-prefixed key combinations (below); a bare Ctrl-C is
  forwarded to the port as ordinary data. **Ctrl-A Ctrl-X exits cleanly.**
- **Do not press Ctrl-A Ctrl-T, Ctrl-A Ctrl-G, or Ctrl-A Ctrl-P while
  attached.** Picocom's own live DTR-toggle, RTS-toggle and DTR-pulse keys
  (Ctrl-A is its escape key, read from `picocom.c`'s `KEY_TOG_DTR`/
  `KEY_TOG_RTS`/`KEY_PULSE`).

Whichever client is used, the shared rule from the matrix above still holds:
**never change DTR or RTS after the port is open.**

### Serial log integrity caveat

Treat USB serial as a convenience stream, not the only diagnostic record. The
project-owned `PA_LOG_*` path writes each line **into the log ring** — the one
`/api/logs`, the SSE console and `system.status.logs` all read — and the
Console task copies it from there to the serial port (ADR 0039). The ring is
the record; serial is a view of it. Prefer `/api/logs`, `/api/status`,
`/api/profiler`, and `/api/coredump` for evidence that must survive USB
monitor resets or ambiguous serial captures — except when HTTP itself is the
thing that has stopped answering, which is [its own case
above](#the-quick-read-returns-nothing-at-all--go-to-serial).

Normal repo builds leave `CORE_DEBUG_LEVEL` unset and call
`Serial.setDebugOutput(false)` during setup, so Arduino core `log_*` output is
compiled out or detached from UART0. If a focused debug build enables
`CORE_DEBUG_LEVEL` or re-enables Arduino/IDF serial debug output, treat framework
serial logs as best-effort unless that build also deliberately funnels the
framework log path through the project sink. Boot ROM and panic output can still
write below the application logging layer.

This caveat was checked against the pinned pioarduino platform `55.03.313`
(arduino-esp32 `3.3.13`). Re-check Arduino core `log_printf` locking and
`HardwareSerial` debug-output behavior when changing the platform/framework pin.

**A few framework log lines read `lu` or `zu` where a number belongs
(artoo-esp32 only).** The artoo-esp32 firmware is built with the smaller
newlib "nano" printf (the Framework Envelope in `platformio.ini`, #430). It
formats everything this firmware's own log lines use, floats included, but not
a size or 64-bit length modifier, so a handful of third-party error lines print
the letters instead of the value. They are rare error paths, and none of them
can crash: no text argument follows the number in any of them. Found by
scanning the image's read-only strings:

| Where it comes from | The line | What you see |
|---|---|---|
| WiFi driver (wpa_supplicant) | `CCMP replay detected: A1=... A2=... PN=%llu, RSC=%llu seq=%u` | `PN=lu, RSC=lu` and a wrong `seq` |
| Web server (PsychicHttp) | `Unable to allocate %zu bytes to send chunk` | `Unable to allocate zu bytes` |
| Web server (PsychicHttp) | `Request body too large : %zu bytes` | `Request body too large : zu bytes` |
| C++ runtime (libstdc++) | `__pos (which is %zu) > this->size() (which is %zu)` and `... > __size ...` | `zu` for both numbers; this is an out-of-range assertion's text |

The ESP32-P4 firmware keeps the full printf and prints these normally.

---

## 4. Estop-clear dome resync (expected ring "park" — not a crash)

Clearing estop (`POST /api/estop/clear`) makes the body **resync the dome to a
known safe state**. You will hear the dome **ring panels "park" (close)**,
even if they were already closed. This is by design, not a reboot or crash.

On the estop-clear edge, `src/tasks/sequence_dispatcher.cpp` emits, over
protoR2link:

```
@0T1  @0P1  *ST00                  # logic, PSI and holo reset (immediate, non-servo)
:CL01 :CL02 :CL03 :CL04 :CL07 :CL11 :CL13   # staggered ring close, 500 ms apart
```

Clearing the estop sends no `#PAWU`. The body sends `#PAWU`/`#PASL` only on a
fresh dome connect or a sleep-mode change (`src/dome_link_arbiter.cpp`).

Why: after an estop the dome's panel state is **unknown**, so the body assumes
closed and resyncs to a safe state (same pattern as the dome-reconnect resync,
ADR 0004 dec. 8). It is **brownout-safe by design** — individual staggered
closes only, **never a group `:CL00`/`:CL15`** (a group close drives every ring
servo at once and browns out a loaded ring, a hardware finding). Pies
are never auto-closed on resync.

Verify it was the resync and not a fault: dome `/api/health` `reset_reason` stays
`POWERON`, `coredump_present=false`, and the dome RX log shows the inbound
`@0T1`/`@0P1`/`*ST00`/`:CLnn` above with **no** group close. The dome has no
internal panel-home/park handler — panel servos move only on actual inbound
`:OP`/`:CL`/`:OF`/`:SM`/DM commands (confirmed on body and dome).

---

## 5. Can't reach the controller over WiFi at all

Not a crash — see [wifi-provisioning.md](wifi-provisioning.md) instead. Saved
WiFi Client Mode settings that no longer work (wrong password, network
unreachable) do **not** auto-fall-back to an AP; that would hide the real
problem. Use the documented **Network Recovery Mode** local gesture (3 rapid
power cycles) to temporarily re-open WiFi Provisioning and fix the saved
settings without erasing them.

Check the network itself as well:

- **WPA3-only WiFi networks are not supported; use WPA2 or WPA2/WPA3 mixed
  mode.** A WPA3-only access point refuses the controller, and the symptom
  looks the same as a wrong password: the join never completes. Mixed mode
  (the common home-router default) works.

---

## 6. Controller Console: command typed but nothing (useful) happened

Full guide: [console.md](console.md). Two specific symptoms:

### A long command on serial comes back as `line-too-long`

The serial Console's input line holds **62 bytes** — far shorter than the
dashboard's 255-byte limit. Past that point extra keystrokes stop appearing,
and pressing Enter throws the whole line away with
`invalid reason=line-too-long` rather than running the part that fit. That is
deliberate: a command shortened halfway through a value is not the command you
typed, so it never runs. Backspacing back under the limit does not help — the
characters that were dropped were never stored, so the line is still refused.

Retype the command in the dashboard's Console command box, where the limit is
255 bytes, or keep serial commands short.

### An action answers `blocked reason=blocked-by-state` or `unavailable reason=temporarily-unavailable`

- `blocked reason=blocked-by-state` on an action almost always means **Web
  control** is off - turn it on on the Foot Drive page, `POST /api/web-control/enable`,
  or the Console command `system.action.enable-web-control` (works from
  serial, needs no network, and needs no Web control of its own), then
  retry. `system.action.estop` always answers this way, on purpose; use
  STOP, which is on every page, or `POST /api/estop` instead.
- `outcome=queue-full` means the part of the firmware that would run the
  command is busy right now (its queue is momentarily full) — the command
  was not accepted; wait a moment and try again.
- `unavailable reason=temporarily-unavailable` on an action, despite the
  name, is not the same as busy: today it means the action has nothing to
  do (a sound action drawing from a category with no tracks configured is
  the current example) — retrying won't help until the underlying
  configuration is fixed.

## 7. Re-measuring the web-server envelope (live measurement tools)

These are the only way to re-measure the ADR 0017 (browser load) and ADR 0024
(response deadline) numbers against a live controller. Each one's `--help` is
the full reference; `--controller` / `--host` default to `10.0.0.22`, and
evidence lands under `tasks/evidence/webload/` (`static_asset_probe.py` writes
only its `--json`).

- `tools/webload_baseline_run.py` -- the ADR 0017 browser-load run: power
  cycle, ping/status/serial sampling, browser captures, cooldown, outcome.
  `python3 tools/webload_baseline_run.py --stage preflight` (then `identity`,
  `build`, `full`; the `build` stage OTA-flashes `--build-env`, and `full`
  waits for a physical power cycle). `--page <name>` picks the page.
  - `tools/webload_browser_capture.js` / `tools/webload_multitab_capture.js`
    -- the single-tab and multi-tab browser collectors; `--stage full` runs
    both, they are not run by hand.
  - `tools/webload_page_profiles.js` -- what each page loads and when it
    counts as up; `node tools/webload_page_profiles.js --list` names the pages.
- `tools/webload_sse_stall.py` -- one SSE client that stops reading while
  `/api/status` is polled beside it.
  `python3 tools/webload_sse_stall.py --run-id <id> --recv-buffer-bytes 2048`.
- `tools/response_deadline_probe.py` -- proves the response-phase deadline
  drops a stalled response and frees its slot.
  `python3 tools/response_deadline_probe.py` (`--deadline-ms` if the build
  overrides `PA_RESPONSE_DEADLINE_MS`).
- `tools/response_deadline_calibrate.py` -- the controller's own
  `responseMaxMs` across every GET route, static asset and a page-shaped
  load, to set that deadline from evidence.
  `python3 tools/response_deadline_calibrate.py`.
- `tools/static_asset_probe.py` -- byte-exact raw-socket fetch of the served
  files against the staged image (`.pio/build/<env>/fsdata_gz` must exist).
  `python3 tools/static_asset_probe.py --host <ip> --json report.json`.
- `tools/live_run_runtime.py` -- not run directly: the shared library behind
  `webload_baseline_run.py`, `webload_sse_stall.py` and
  `response_deadline_probe.py` (NDJSON/JSON writers, stop arbiter, sampling
  loop).

## References

- API: [api.md](api.md) — `/api/coredump*`, `/api/profiler`, `/api/status`, `/api/logs`, `/api/seq/last-run`.
- Controller Console: [console.md](console.md), [console-protocol.md](console-protocol.md),
  [console-client.md](console-client.md) (`tools/console_client.py`).
- WiFi setup, mode switching, recovery: [wifi-provisioning.md](wifi-provisioning.md) (ADR 0015).
- Heap root-cause + fixes: GitHub issue [#8](https://github.com/mattiasbrandt/protoR2/issues/8).
- In-PCB USB flash limitation: [section 3](#3-flashing-constraint-read-before-collecting-usb-evidence) above.
- ESP-IDF coredump guide: <https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/core_dump.html>
