# Failsafe System

protoR2 tracks five Failsafe Layers for drive control. Each one can hold the
droid out of drive on its own, and the droid stays out of drive until every
active layer has cleared (`include/failsafe_gate.h`). The design goal is
simple: loss of control input, stalled firmware, or an operator stop must all
converge on zero drive output.

The two radio layers (1 and 2) are SBUS layers: they apply only while drive is
read from an SBUS receiver. With no Radio Controller fitted (`not_fitted`) they
stand down and the feet are held by the web drive timeout and the Latching
Estop, so a web-only droid can drive. With a PWM receiver (`standard_pwm`) they
also stand down: a lost or stale PWM signal zeroes the RC drive command
(`src/tasks/rc_input.cpp`), but it sets no layer and there is no boot lock.

## Table of Contents

- [Layer 1 - SBUS receiver hardware failsafe](#layer-1---sbus-receiver-hardware-failsafe)
- [Layer 2 - SBUS software watchdog](#layer-2---sbus-software-watchdog)
- [Layer 3 - Web drive command timeout](#layer-3---web-drive-command-timeout)
- [Layer 4 - Watchdog reset](#layer-4---watchdog-reset)
- [Layer 5 - Latching estop](#layer-5---latching-estop)
- [Smooth Drive never eases a stop](#smooth-drive-never-eases-a-stop)
- [Foot Drive backstop - hoverboard UART timeout](#foot-drive-backstop---hoverboard-uart-timeout)
- [Dome Rotation stop rules](#dome-rotation-stop-rules)
- [Boot safety defaults](#boot-safety-defaults)
- [Implementation notes](#implementation-notes)

## Layer 1 - SBUS receiver hardware failsafe

- Source: RC receiver firmware
- Implementation: `src/tasks/rc_input.cpp`
- Trigger: decoded SBUS frame reports `failsafe=true`
- Result: `driveSpeed=0`, `driveSteer=0`, `sbusHwFailsafe=true`,
  `failsafeSource=FS_SBUS_HW`

This is the fastest RC-side safety path. If the receiver itself detects radio
loss, protoR2 immediately zeros drive output on the next decoded frame.

Diagnostics surfaces also report the current SBUS hardware-failsafe
bit per source in `GET /api/rc` and `event: rc`.

## Layer 2 - SBUS software watchdog

- Source: body firmware timeout
- Implementation: `src/tasks/rc_input.cpp`
- Trigger: no valid drive-receiver frame for more than the `sbusTimeoutMs`
  Setting (`rc.sbusTimeoutMs`, 50-1000 ms, default `SBUS_TIMEOUT_MS = 200 ms`)
- Result: `sbusSignalLost=true`, `driveSpeed=0`, `driveSteer=0`,
  `failsafeSource=FS_SBUS_TIMEOUT`

This protects against missing frames, unplugged receivers, and decode failures
even if the RC receiver does not assert its own failsafe flag.

`lost_frame` is tracked separately from the software watchdog:

- consecutive or intermittent lost-frame events increment the per-source
  diagnostics counters (`lostFrames` in `GET /api/rc`)
- a single `lost_frame` bit does not, by itself, trigger a drive failsafe
- the actual failsafe transition still depends on the watchdog timeout or the
  receiver-reported hardware failsafe bit

The drive watchdog follows the receiver that carries drive: SBUS #1, or SBUS #2
when the drive channels are routed to it (`include/rc_input_step.h`). A
separate dome-spin receiver has its own watchdog: losing it records
`FS_SBUS2_TIMEOUT` and stops the dome while drive continues
(`src/tasks/rc_input.cpp`). That is not a drive
layer.

## Layer 3 - Web drive command timeout

- Source: body firmware timeout
- Implementation: `src/drive_arbiter.cpp` detects it; `src/tasks/drive.cpp`
  syncs it into the failsafe gate once per 50 Hz tick
- Trigger: last drive command came from `SRC_WEB_API` and is older than the
  `webDriveTimeoutMs` Setting (`drive.webDriveTimeoutMs`, 100-5000 ms, default
  `WEB_DRIVE_TIMEOUT_MS = 500`)
- Result: `webDriveExpired=true`, `driveSpeed=0`, `driveSteer=0`,
  `failsafeSource=FS_WEB_TIMEOUT`
- Cleared by: any newer drive command. A browser drive command renews it; an RC
  radio command ends it, so the radio drives again within one 50 Hz drive tick
  of sending a frame (the tick the frame arrives still reads the gate layer the
  previous tick set). On a tie the radio counts as newer. With a live radio
  this layer is not raised, since the radio's frames are newer; the feet still
  stop as described under "Who drives the feet" below.
- Foot Kill Line: this layer does not drop it while a SyRen 10 shares the
  Sabertooth's drive wire as the dome. The zero frames already stop the feet,
  and on that line the timeout would only hold the dome stopped until the
  browser drove again.

Web control is intentionally dead-man style. A client must keep refreshing the
command; silence is treated as a stop condition. The hold belongs to the
browser's own command: once the RC radio has sent anything newer, a stale browser
command no longer raises this layer. Releasing a pressed direction button sends an
ordinary zero browser command; with Smooth Drive on, the Drive page goes on
sending it for the longer of the Time to stop and the Time to full turn, so
this timeout does not cut the slow-down short (see [Smooth Drive never eases a stop](#smooth-drive-never-eases-a-stop)). The pad's stop button, and turning browser
control off from the page, the manual command or the Console, send a commanded
stop instead: a zero marked to take effect at once, never eased. Either kind
starts the timeout like any other browser command. A lost standard PWM signal
and having no valid drive source at all are commanded stops too; the radio-loss
layers, this timeout and the estop raise the failsafe flag, which is immediate
already.

### Who drives the feet

A radio with its sticks centered still sends a zero drive command on every
frame. "Centered" means the radio's speed and steer are both zero after the
deadband, and the command is not a commanded stop. The first matching row
decides:

| Radio | Browser | The feet follow |
|---|---|---|
| A stick is moved | anything, a browser stop included | the radio, at once |
| Lost: any failsafe layer, or the lost standard PWM signal | anything | nobody: zero |
| Sticks centered | its last command came before a stick last moved | nobody: an ordinary zero |
| Sticks centered | a commanded stop, web control on or off | nobody: zero, applied at once |
| Sticks centered | web control on, command fresh | the browser |
| Sticks centered | web control on, command timed out | nobody: zero, applied at once |
| Sticks centered | web control off | the newest command |
| None, or its last command is stale | command fresh | the browser |

- A browser that goes quiet while it was driving stops the feet on the tick its
  timeout expires, at once and never eased, though this layer is not raised:
  the radio is live. That stop lasts until a stick moves, the browser drives
  again, or web control is turned off; after that, centering the stick is an
  ordinary zero again.
- Moving a stick ends the browser's last command: over centered sticks only a
  browser command sent after the stick last moved drives, or holds as a stop.
  A browser that dies while driving cannot drive on once the operator has
  moved and centered the stick. A pad button still held sends again within
  50 ms.
- A browser stop never stops the radio: turning web control off while a stick
  is moved leaves the radio driving with no zero in between.
- Turning web control off from a centered radio sends a commanded stop, and it
  holds until the web timeout; the radio's centered frames do not turn it into
  an ordinary zero.

## Layer 4 - Watchdog reset

- Source: the chip's watchdogs (task watchdog, interrupt watchdog, or RTC watchdog)
- Implementation: five tasks subscribe to the task watchdog: DriveTask,
  ServoTask, RCInputTask, SequenceDispatcherTask and DomeRotationTask (the last three
  when they are created). The boot decision is `src/failsafe_boot_twdt.cpp`,
  called from `src/main.cpp`
- Trigger: a subscribed task stops reaching `esp_task_wdt_reset()` within
  `WATCHDOG_TIMEOUT_S` (3 s), or any other watchdog reset (interrupt WDT,
  RTC WDT, super WDT) that defeats the panic handler
- Result: ESP32 resets; next boot detects any watchdog reset reason
  (`ESP_RST_TASK_WDT`, `ESP_RST_INT_WDT`, or `ESP_RST_WDT`), sets
  `estop=true`, and records `failsafeSource=FS_WATCHDOG_RESET`. See ADR 0031.

This covers firmware hangs in the real-time drive loop and other watchdog
failures. The robot does not resume movement automatically after a watchdog
reboot. All watchdog reset types arm estop - not only the task watchdog -
because a watchdog firing indicates the firmware was in a crash state; the
distinction between which watchdog fired is less important than knowing that
something was wrong.

## Layer 5 - Latching estop

- Source: the operator
- Implementation: `src/failsafe_gate.cpp` (`failsafeClearEstop()` is the only
  path that clears it)
- Trigger: `POST /api/estop`, STOP in the web interface, `POST /api/manual-command`
  with `command=estop`, or an RC trigger bound to estop
- Result: `estop=true`, `failsafeSource=FS_ESTOP_CMD`
- Cleared by: releasing STOP in the web interface, `POST /api/estop/clear`,
  `POST /api/manual-command` with `command=clear_estop`, or the Console's
  `system.action.estop-clear`

Emergency stop is separate from the automatic timeouts above. `estop` does not
auto-clear when RC or web input returns. This prevents accidental restart after
a serious safety event.

## Smooth Drive never eases a stop

Smooth Drive ramps speed and steering between what the radio or the browser
asks for and what the feet are sent (the Drive Shaper,
`include/drive_shaper.h`). It ramps only ordinary driving: a stick let go, a
direction button released, a stick moved further.

- Never ramped: the estop, every failsafe layer, having no valid drive source,
  a browser that went quiet with web control on, and every commanded stop (the pad's stop button,
  web control turned off, the lost standard PWM signal). Each gives zero on the
  same drive frame.
- After any of those, driving starts again from zero, never from the speed the
  droid had before the stop.
- Over VESC UART, the feet held at zero while the droid looks for or waits for
  an ESC restart the ramps from zero once the hold ends.
- A lower speed limit, such as a slower preset picked while driving, applies on
  the next frame; it is never ramped down to.
- A drive frame still goes out every 20 ms, ramping or not, and the speed and
  steer the Drive page and `/api/status` show are the ramped ones, the values
  actually sent.
- With all three Smooth Drive times at 0, the steering limit at 100 % and the
  response curve at 0, which is how a droid comes after an update, the feet
  are sent exactly what was asked for.

## Foot Drive backstop - hoverboard UART timeout

This is not a Failsafe Layer the firmware tracks. It belongs to one Foot Drive,
the hoverboard with hacked firmware, and runs outside protoR2:

- Source: hoverboard motor controller firmware
- Trigger: hoverboard stops receiving valid UART frames for 800 ms (EFeru
  firmware) or 500 ms (RoboDurden firmware)
- Result: until then the wheels keep turning on the last frame; then EFeru
  coasts and RoboDurden soft-brakes, independently of the Body Controller

protoR2 supports it by following the zero-frame rule: it never goes silent
intentionally. Even when stopped, it keeps transmitting zero commands.

## Dome Rotation stop rules

Dome Rotation is not a Failsafe Layer: the five layers hold drive. These are
the rules that keep the dome from turning on its own:

- **Neutral, never released.** Every stop puts the neutral pulse on the wire.
  The pulse is never switched off: a signal line left floating reads to the
  ESC as a lost receiver, not as a stop.
- **0.5 s silence stop.** A turn with no duration lasts only while its sender
  keeps sending: after 0.5 s with no new command the dome goes to neutral.
- **Estop.** While the estop is latched the dome is held at neutral, and every
  turn sent during it is thrown away, so clearing the estop never starts the
  dome by itself. The Dome Bearing is forgotten.
- **Sleep Mode.** The same as the estop: neutral, every queued turn thrown
  away, the Dome Bearing forgotten.
- **Lost radio, with the SyRen.** On FireBeetle 2, with the SyRen 10 as the
  dome on the Sabertooth's wire, lost radio contact is treated as the estop
  (boot before the first frame too, when drive comes from a receiver), and
  returning contact starts nothing.
- **30 s cap on timed turns.** A timed turn from a sender (a Dome Controller
  line, a sequence step) is cut to 30 s and the cut is logged. A turn to a
  Dome Bearing is exempt: the droid plans it from its own calibration, and half
  a turn can take longer than 30 s.

## Boot safety defaults

The system boots with conservative defaults:

- when the receiver mode reads drive from SBUS and the drive channel is
  switched on, the SBUS watchdog layer is set at boot (`sbusSignalLost = true`)
  and clears after valid drive-receiver traffic is seen
  (`src/tasks/rc_input_step.cpp`); with a PWM receiver, or no Radio Controller
  fitted, there is no radio layer to set
- watchdog-reset reboot sets `estop = true`
- the persisted Settings (`speedLimitMax`, `sbusTimeoutMs`,
  `webDriveTimeoutMs`) are loaded into the config cache before tasks start;
  tasks read them as a `ConfigSnapshot` through `configCacheRead()`

## Implementation notes

Pins per Body Controller (`include/config.h`, full list in
[pin_map.md](pin_map.md)):

| Signal | Artoo PCB (artoo-esp32) | FireBeetle 2 (firebeetle2) |
|---|---|---|
| Drive SBUS (SBUS #1, RMT decoder) | GPIO 15 | GPIO 28 |
| Dome SBUS (SBUS #2, RMT decoder, `dual_sbus`) | GPIO 13 | GPIO 29 |
| Foot Drive UART1 TX / RX | GPIO 16 / 17 | GPIO 20 / 21 |

- Standard PWM: CH1-CH6 can be used directly when `standard_pwm` mode is selected
- SBUS digital channels CH17 and CH18 are captured for diagnostics/mapping and can
  be bound to trigger-style actions through the persisted RC mapping profile
- `SafetyMonitorTask` is observer-only; it logs failsafe transitions but does
  not command the motors directly

## Real-Time / Core Pinning Contract

protoR2 runs on dual-core processors (ESP32 classic or ESP32-P4). Real-time
drive control and SBUS input processing are pinned to Core 1 to avoid
contention with WiFi, web API, and housekeeping tasks.

Stack sizes differ per chip and move with the code: they live in
`tools/task_stack_recipes.json`, with the measured call chain each one is sized
from, generated into `include/task_stack_figures.h` (ADR 0040).

**Core 1 (Real-Time Control Loop - 50 Hz drive frame rate):**
- All tasks in this section must not allocate memory after startup.
- Priorities are relative within Core 1; lower priority tasks yield to higher.

| Task | Priority | Role |
|------|----------|------|
| **DriveTask** | 5 | 50 Hz Foot Drive frame transmission + TWDT reset. Core-critical. Must complete within its 20 ms period, or the hoverboard keeps acting on its last frame. |
| **RCInputTask** | 5 | RC poll (SBUS or PWM). Decodes frames and routes to failsafe/arbiter. Core-critical. Not created when the receiver mode reads no input (`elrs`, `not_fitted`). |
| **ServoTask** | 4 | 50 Hz servo PWM updates for the servo Outputs. Processes its queue without blocking. It never writes the Dome ESC's channel. |
| **DomeRotationTask** | 4 | 50 Hz Dome Rotation: the only writer of the Dome ESC's pulse, through the Dome Rotation backend. Applies the speed limit and the dome rules under [Dome Rotation stop rules](#dome-rotation-stop-rules). Not created when Dome Rotation is off at boot. |
| **DomeLinkTask** | 3 | protoR2link to the Dome Controller over UART2, including the protoR2link Arbiter (UART slip ring vs WiFi fallback). Non-blocking I/O. |

**Core 0 (Housekeeping, Web, OTA):**
- Non-real-time tasks that handle WiFi, HTTP, SSE, OTA, audio, and logging.
- May allocate and free memory per-request.
- Do not block Core 1 RT loops.

| Task | Priority | Role |
|------|----------|------|
| **Pca9685Task** | 6 | Sends PCA9685 servo frames over I2C, so a release is never queued behind a page load. Created only when the PCA9685 is this boot's body servo controller and answers. Not on the task watchdog. |
| **AudioTask** | 3 | Commands to the sound module. On artoo-esp32 TX is a software bit-bang (blocking ~6 ms per command); on firebeetle2 the module has its own hardware UART. Kept off Core 1 to avoid timing interaction with DriveTask/ServoTask. Not created when audio is off at boot. |
| **SequenceDispatcherTask** | 3 | Body-side DM:* coordinator. Routes to queues without holding Core 1 (ADR 0004). |
| **AuxLedTask** | 2 | WS2812B effects. Independent of Core 1. Not created when its init fails. |
| **SafetyMonitorTask** | 2 | Audit loop. Logs failsafe transitions and heap diagnostics. Observer only. |
| **Console** | 2 | Controller Console serial adapter (ADR 0036). Needs no network. |
| **ReactionTask** | 2 | Fires the Reactions bound to the droid's own conditions (ADR 0053). Reads the resolved drive output from `RobotState`; adds nothing to DriveTask and is not on the task watchdog. |
| **HostedRecovery** | 2 | ESP32-P4 only: recovers the link to the WiFi Module. |
| **WebEvents** | 1 | SSE event-stream manager. Broadcasts status to connected clients. |
| **ArduinoOTA** | 1 | OTA firmware/filesystem updates. Started from the WiFi event callback. |

**Pinning Mechanism Validity on ESP32-P4:**
- Dual-core verified: `SOC_CPU_CORES_NUM = 2U` (components/soc/esp32p4/include/soc/soc_caps.h)
- `xTaskCreatePinnedToCore()` signature and semantics identical on P4 RISC-V
  (components/freertos/esp_additions/include/freertos/idf_additions.h)
- `CONFIG_FREERTOS_UNICORE` not set (dual-core SMP enabled by default)
- Core IDs (0, 1) are valid on both classic ESP32 and ESP32-P4 RISC-V
- TWDT configuration (`esp_task_wdt_config_t`) unchanged on P4 (components/esp_system/include/esp_task_wdt.h)

**What Breaks If A Task Moves:**
- Move **DriveTask** off Core 1: WiFi ISRs on Core 0 may preempt the 50 Hz loop, causing frame continuity loss. Safety invariant violated.
- Move **RCInputTask** off Core 1: RC input processing and failsafe response add unpredictable latency; SBUS watchdog may fire spuriously. RC control becomes unreliable.
- Move **DomeLinkTask** off Core 1 and into Core 0: UART2 bidirectional traffic competes with SSE broadcasts and web handlers; transport arbiter decisions may stall. Dome synchronization degrades.
- Move **AudioTask** to Core 1: on artoo-esp32, 6 ms blocking bit-bang TX stalls drive frames and RC input at 50 Hz. A single audio command can miss an entire drive frame cycle. Safety invariant violated.
- Move **WebEvents** to Core 1: SSE broadcasts and JSON serialization consume Core 1 CPU, competing with real-time loops.

**Chip-Independence:**
All task placement is **chip-independent**. The Core 0/1 split and priority ordering
transfer unchanged from classic ESP32 to ESP32-P4 and other dual-core variants. The
mechanism (`xTaskCreatePinnedToCore`) is part of the FreeRTOS SMP API, not
board-specific hardware.
