# Flipsky Mini V6 MK5 Foot Drive Spec Sheet

> [!WARNING]
> **Built from the spec. Not yet run on a droid.** protoR2's support is written
> from the VESC 6.02 firmware source, re-read at 7.00; the operator owns no
> Flipsky Mini V6 MK5, and nothing has run on hardware.

The **Flipsky Mini V6 MK5** (GLOSSARY.md) is a brushless motor
controller built on Benjamin Vedder's open VESC 6 design: a field-oriented
controller with a motor model the builder has to teach it, one per motor. A host
reaches it either over the **VESC UART** binary packet protocol or by **R/C servo
pulse** (PPM); this sheet documents both.

Research date 2026-09-10, corrected 2026-12-05 after comparing firmware tags
5.02, 6.00 and 6.02 (#310 gap research). Every packet byte, scaling factor,
default and pin in this document was read from the VESC firmware source, from
the VESC 6 hardware definitions in Vedder's tree, from the vendor's product
data, or from library source. Claims that could not be sourced are marked
`UNKNOWN` with the artefact or bench test that would settle them. Every claim
about how a real motor behaves is *expected, unverified*.

**Re-read at `release_7_00`** (2026-12-30), the latest stable release. Line
citations below are at `release_6_02` unless they say otherwise. At 7.00 the
following read the same: `app_ppm.c` for the duty control types, deadband,
ramp, lost pulse and multiple ESCs; the timeout and kill switch in `timeout.c`;
every default this sheet quotes from `appconf_default.h` and `l_max_duty` in
`mcconf_default.h`; the five kill switch modes; the command ids; the
`COMM_GET_VALUES` reply; ADC2's pin mode; both hwconfs' `HW_NAME`s; and VESC
Tool's labels in `res/config/7.00` for every setting named here. What differs:
`APPCONF_SIGNATURE` and `MCCONF_SIGNATURE` (`confgenerator.h:11-12`), both
configurations' layouts (Section 7.7), the Balance app is gone from
`app_to_use` (Section 8.3), CAN Mode gains "UAVCAN and VESC", and `timeout.c`
adds a kill set from firmware as well as from the pin.

> [!CAUTION]
> **Two findings shape any integration.**
>
> 1. **The hobby does not use the serial protocol.** Every astromech build that
>    runs a Flipsky today does it as an **R/C servo PWM input**, one pin per foot,
>    mixed in software -- verified by reading six projects (Section 10). None
>    speaks VESC UART to a droid's feet.
> 2. **A starved VESC coasts.** The motor timeout is 1000 ms by default and its
>    timeout brake current is **0.0 A**, so the failure mode is a freewheeling
>    motor, not a stopped one. Unlike the Sabertooth 2x25 V2's command 14, **no
>    serial command sets it on its own**: the timeout lives in the app config,
>    which a host can only rewrite wholesale. protoR2 reads it and warns, and
>    never writes it. Section 7 is the whole story.

## 1. Scope

Covers the VESC binary packet protocol, its CRC, the command set relevant to a
drive path, the telemetry reply, the motor timeout and kill-switch mechanisms,
the R/C PPM input as the other way in, the Flipsky V6 family's electrical
limits and connectors, the host libraries, and what the astromech hobby actually
does. How a builder sets it up and wires it for protoR2 is the
[Flipsky Mini V6 MK5 guide](../flipsky-vesc-guide.md).

Does not cover: CAN bus (a second transport for the same command set, relevant
only if two ESCs are chained -- noted where it changes an answer), motor
detection and FOC tuning (a builder activity performed in VESC Tool, not
something firmware does), LispBM packages, the bootloader and firmware upload
commands, or the IMU/balance features (except where `APP_BALANCE` starts the
serial port, Section 8.3).

### 1.1 What protoR2 supports (#531)

- **Firmware:** VESC **7.00**, the latest stable release (2026-05-15), is the
  one protoR2 recommends (operator, 2026-12-30, #624). The ESC is listed with
  6.02 (Section 2).
- **Product:** the Flipsky Mini V6 MK5 only, listed with firmware **6.02**, hardware name
  `60_MK5`: the Trampa VESC 6 hwconf (`hwconf/trampa/vesc6/`) built with
  `HW60_IS_MK5`. The Mini FSESC6.7 PRO (firmware 5.2: no kill switch, no status
  bit) and the Dual FSESC6.7 Plus (two MCUs on internal CAN) are out of scope,
  as are the other V6 models in Section 2.
- **Board:** firebeetle2 only.
- **Both protocols:** R/C PWM, and VESC UART with the second ESC reached by
  `COMM_FORWARD_CAN`. Both command **duty** (#532).
- **Picking it:** the builder picks this Foot Drive in the Component Picker at
  runtime. The hoverboard stays the default. Which of the two protocols it is
  driven over is a Setting read at boot, R/C PWM unless changed (#544).
- **The second ESC over UART:** ESC 1 is the left foot on the drive UART and
  ESC 2 the right, behind it on CAN. ESC 2's CAN id is found at start with
  `COMM_PING_CAN` unless a Setting names it. A reply with no id is asked
  again for about 10 s from the first ping, since ESC 2 may start after
  ESC 1; no id after that, or more than one at any time, refuses to drive and
  logs why (#544, #545). With ESC 2's id known, both feet stay at zero until
  both ESCs answer a telemetry read, and go back to zero when either has not
  answered for 600 ms: one foot never drives alone (#555).
- **Mixing:** below the drive seam, in the Foot Mixer both drivers share (#534).
- **ESC timeout:** protoR2 reads `timeout_msec` and `timeout_brake_current` and
  warns on the 1000 ms / 0 A defaults. It never writes the ESC's config (#536).
- **Kill-switch line:** optional, on GPIO52, kill-when-low on each ESC's ADC2
  (#533). It conflicts with the battery-sense fallback.

## 2. Products Covered

Flipsky's V6 series, read from `flipsky.net/collections/v6-series/products.json`
on 2026-09-10. Prices are USD, all seven were `available: true`:

| Product | Price | Hardware | Ships with | Note |
| --- | --- | --- | --- | --- |
| **Mini V6 MK5 with power button** | 67.00 | `VESC_6_MK5` | firmware **6.02** | Phase filter, smart power button. Listed 2023-11-28. **The one protoR2 supports** |
| **Mini FSESC6.7 PRO 70A** | 57.00 | VESC 6.6 | firmware **5.2** | No phase filter, no button. Listed 2023-11-18 |
| Mini FSESC6.8 60V 100A | 76.00 | VESC 6 | `UNKNOWN` | Higher current, outside "Mini V6" naming |
| Mini V6.8 PLUS 60V 150A | 113.00 | VESC 6 | `UNKNOWN` | |
| FSESC 6.7 PRO (full size) | 107.00 | VESC 6 | `UNKNOWN` | Anti-spark switch; not a "Mini" |
| Dual FSESC6.7 Plus | 153.00 | VESC 6 | `UNKNOWN` | Two motors on one board, but **two MCUs on internal CAN** (Section 8.1) |
| IP68 Mini FSESC6.8 Plus 150A | 123.00 | VESC 6 | `UNKNOWN` | Waterproof, for efoil |

> [!IMPORTANT]
> **"Mini V6" names two different products.**
> The literal *Mini V6* today is the **Flipsky Mini V6 MK5**; the part builders
> have called a "mini V6" for years is the **Mini FSESC6.7 PRO**. They differ in
> ways that reach firmware: only the Flipsky Mini V6 MK5 has the phase-filter
> circuit, they ship different firmware, and the vendor names their hardware
> `60_MK5` and `60` (Section 6.4). The framing is the same on both; the safety
> features are not, because of the firmware they ship (below). protoR2 supports
> the Flipsky Mini V6 MK5 only (Section 1.1).

> [!WARNING]
> **Flipsky tells 6.7 PRO owners not to update the firmware.** From that
> product's own page: *"It is recommended to keep firmware 5.2 from factory ship,
> the new firmware upgrade may damage the ESC."* A 6.7 PRO in the field therefore
> runs 5.2, and the kill switch (Section 7.4) and telemetry status bit 21
> (Section 6.3) need **firmware >= 5.03**: neither exists on it. The Flipsky
> Mini V6 MK5 ships 6.02 and has both. This is why the 6.7 PRO is out of scope.
>
> This is Flipsky's statement about the 6.7 PRO, not the MK5. Flipsky's
> comparison blog says only that the MK5 "has been flashed the latest firmware
> 6.02", with no warning against updating it. The MK5's own product page could
> not be read on 2026-12-30 (HTTP 429), so whether it says anything about
> updating is `UNKNOWN`.

## 3. Sources Checked

| Source | URL or path | Extraction notes |
| --- | --- | --- |
| VESC firmware `comm/packet.c` | https://github.com/vedderb/bldc/blob/master/comm/packet.c | **The framing, definitively.** Start byte doubles as header length; CRC16 over payload only; stop byte 3; the shift-and-retry resynchroniser |
| VESC firmware `util/crc.c` | .../util/crc.c | CRC-16/CCITT table, polynomial `0x1021`, init 0, no final XOR |
| VESC firmware `comm/commands.c` | .../comm/commands.c | Every command handler. **Which commands reset the timeout** (485-535, 700-702, 1212-1216); the `COMM_GET_VALUES` field order and scalings (384-480) |
| VESC firmware `datatypes.h` | .../datatypes.h | `COMM_PACKET_ID` (938+), `mc_fault_code` (145+), `app_use` (601-612), `KILL_SW_MODE` (899-910) |
| VESC firmware `timeout.c` / `.h` | .../timeout.c | **The safety story.** Defaults, the 10 ms timeout thread, what it does on expiry, the independent 12 ms IWDG |
| VESC firmware `applications/appconf_default.h` | .../applications/appconf_default.h | `APPCONF_TIMEOUT_MSEC 1000`, `APPCONF_TIMEOUT_BRAKE_CURRENT 0.0`, `APPCONF_APP_TO_USE APP_UART`, `APPCONF_UART_BAUDRATE 115200`, the PPM block |
| VESC firmware `applications/app.c` | .../applications/app.c | **Which app starts which UART port** (101-130). The finding in Section 8.3 |
| VESC firmware `applications/app_uartcomm.c` | .../applications/app_uartcomm.c | `BAUDRATE 115200`; three named UART ports |
| VESC firmware `applications/app_ppm.c` | .../applications/app_ppm.c | Safe start, the PPM path's own timeout handling |
| **Flipsky hardware definition** | .../hwconf/flipsky_official/flipsky_v6/ | `HW_NAME`, `V_REG 3.3`, USART3 on PB10/PB11, servo capture on PB6, `HW_LIM_VIN 6.0, 57.0`. **Vedder's tree carries Flipsky's own board files** |
| Flipsky V6 collection data | https://flipsky.net/collections/v6-series/products.json | Product names, prices, stock, publish dates, full spec bodies. Read as JSON rather than scraped |
| Flipsky Mini V6 MK5 wiring diagram | product image, read visually | **The COMM connector pinout** -- the one fact no text source carries |
| Flipsky Mini FSESC6.7 PRO wiring diagram | product image, read visually | The 6.7 PRO's different COMM pin 1 |
| `SolidGeek/VescUart` | https://github.com/SolidGeek/VescUart | The library everybody uses. Four defects in Section 9 |
| Padawan360 Flipsky fork | https://github.com/Imperiallandm/Padawan360_mega_maestro_DYSV5W, read locally | **The only astromech Flipsky implementation found.** R/C PWM, `mixHubDrive()`, the calibration mode |
| `Imperiallandm/motorpolecounter` | https://github.com/Imperiallandm/motorpolecounter | A sketch whose whole purpose is counting hub-motor poles "so you can then enter the correct value in your VESC software" |
| Astromech project clones | Reeltwo, PenumbraShadowMD, Shadow-RC, padawan360, ShadowMD | Cloned and grepped locally. **All five: zero hits for vesc, flipsky, brushless or hub motor** |
| R2-D2 Astromech Simulator | https://github.com/mikeeddington-lgtm/r2d2-astromech-simulator, read locally | Models the Flipsky foot drive as a catalogue row with its own wire settings |

Two web research passes were run alongside this and their findings were checked
against the sources above before use. Three of their claims did not survive:

- *"Default motor timeout 500 ms"* -- the firmware says **1000 ms**
  (`appconf_default.h:27-28`).
- *"VESC firmware has a bug where serial buffers over 64 bytes get truncated"* --
  the firmware buffers `PACKET_MAX_PL_LEN + 8` = **520 bytes**
  (`packet.h:27-31`). The 64-byte limit is `SERIAL_RX_BUFFER_SIZE` on AVR
  Arduinos, a host-side constraint that does not apply to an ESP32.
- *"The UART port remains available regardless of the selected app"* -- true only
  of the **permanent NRF port**, not of the COMM header a builder would wire to
  (Section 8.3).

## 4. Electrical

### 4.1 The board

From the vendor spec bodies (both Mini models are identical here) and
`hw_flipsky_60_core.h`. The firmware rows read the same in the Trampa VESC 6
hwconf the Flipsky Mini V6 MK5 ships (`hw_60_core.h` at `release_6_02`):

| Parameter | Value | Source |
| --- | --- | --- |
| Input voltage | **14 - 60 V** nominal, 4-13S; vendor says *"safe for 4S to 12S, voltage spikes may not exceed 60V"* | vendor |
| Firmware input limits | `HW_LIM_VIN 6.0, 57.0` | `hw_flipsky_60_core.h:434` |
| Continuous current | 70 A | vendor |
| Burst current | 200 A | vendor |
| Absolute current fault | `MCCONF_L_MAX_ABS_CURRENT 150.0` A | `hw_flipsky_60_core.h:415` |
| Max ERPM | 150 000 | vendor |
| BEC / 5 V out | **5 V at 1 A** | vendor |
| Logic rail | **3.3 V** (`V_REG 3.3`) | `hw_flipsky_60_core.h:188` |
| Size | 67 x 39 x 18.7 mm including heatsink | vendor, confirmed on the dimensioned photo |
| Weight | 130 g | vendor |
| Motor and power wire | 12 AWG | vendor |
| MCU | STM32F4, DRV8301 gate driver, 3 shunts | `hw_flipsky_60_core.h:35-37` |

> [!IMPORTANT]
> **A 12 V droid cannot use this part.** 14 V is the vendor's floor and 4S is the
> minimum cell count. The astromech norm is a 12 V or 24 V brushed drive
> (Printed Droid's foot-motor page names MY6812 scooter motors at 12 V or 24 V),
> so choosing a VESC is choosing the pack as well: 6S or 7S lithium, or a 24 V
> SLA pair. A Sabertooth 2x25, by contrast, starts at 6 V.

### 4.2 Logic level -- and why this one is easy

The VESC's serial pins are 3.3 V, because the whole board runs on a 3.3 V rail
(`V_REG 3.3`). An ESP32 or ESP32-P4 UART connects **directly, both directions,
with no level shifting**.

The one warning that exists points the other way, at 5 V hosts:

> "Do not connect a 5 V UART directly without a level shifter, as this will
> damage the hardware." -- VESC project UART documentation

So the electrical risk for a 3.3 V host such as an ESP32 is nil, and for an
Arduino Mega host it is real. Ground must be common, as always.

### 4.3 Connectors

Read from the vendor's own wiring drawings. Pin order is as printed, top to
bottom on the drawing.

**COMM connector, Flipsky Mini V6 MK5 -- 8 pins:**

| Pin | Label | Note |
| --- | --- | --- |
| 1 | `SWITCH` | Power button line; Flipsky Mini V6 MK5 only |
| 2 | `ADC2` | |
| 3 | `TX/SCL` | **USART3 TX, PB10** |
| 4 | `RX/SDA` | **USART3 RX, PB11** |
| 5 | `ADC1` | |
| 6 | `GND` | |
| 7 | `3.3V` | |
| 8 | `5V` | The 1 A BEC |

A host's UART connects crossed: its RX to `TX/SCL`, its TX to `RX/SDA`, and
its ground to `GND`.

**COMM connector, Mini FSESC6.7 PRO -- 8 pins:** identical except pin 1 is
`ADC3` rather than `SWITCH`.

Other headers on both: **CAN** (`CAL`, `CAH`, `5V`), **SENSE** (`H3`, `H2`, `H1`,
`TMP`, `5V` -- hall sensors and motor thermistor), **SWD** (`3.3V`, `CLK`, `GND`,
`DIO`, `NRST`), and **USB**.

> [!NOTE]
> **The `TX/SCL` and `RX/SDA` labels are not decoration.** PB10 and PB11 are
> shared between USART3 and I2C2 (`HW_I2C_SCL_PIN 10`, `HW_I2C_SDA_PIN 11`), and
> the firmware calls `hw_stop_i2c()` immediately before starting the COMM header
> UART (`app.c:112-113`). **A VESC cannot have both an I2C accessory and serial
> control.** For a host using serial control alone that costs nothing; for a
> builder who fitted an IMU for balance features, it is a straight conflict.

**PPM input:** the firmware captures servo pulses on **PB6, TIM4 channel 1**
(`hw_flipsky_60_core.h:259-266`; the same in the Trampa `hw_60_core.h`). Which
physical pin exposes it is `UNKNOWN`: the two vendor drawings show the receiver
harness (`GND`, `5V`, `SIN`) plugging into different connectors, and neither
COMM pin list names a signal input.
Settled by a continuity check from each connector pin to PB6, or by driving a
servo pulse into a candidate pin and watching VESC Tool's decoded PPM display.

## 5. The packet protocol

Read from `comm/packet.c`. This is the whole framing; there is nothing else.

```
  <start> <length...> <payload...> <crc-hi> <crc-lo> <0x03>
```

**The start byte is also the header length.** `packet.c` reads
`data_start = buffer[0]` and uses it directly as the payload offset:

| Start | Payload length | Header bytes | Used when |
| --- | --- | --- | --- |
| `0x02` | one byte | 2 | length 1 - 255 |
| `0x03` | two bytes, big-endian | 3 | length 256 - 65535 |
| `0x04` | three bytes, big-endian | 4 | length above 65535 |

Rules the firmware enforces, each a rejection path a host must not trip:

- A zero-length packet is invalid.
- A packet **must use the shortest header that fits**. A 16-bit header carrying a
  length below 255 is rejected outright, as is a 24-bit header below 65535.
- Payload above `PACKET_MAX_PL_LEN` (512) is rejected.
- The last byte must be `0x03`.
- The CRC must match, or the packet is dropped silently -- **there is no NAK**.

**CRC-16/CCITT over the payload only**, not over the header or the stop byte.
Table-driven in `util/crc.c`, polynomial `0x1021`, initial value 0, no final XOR,
transmitted **big-endian** (`crc >> 8` then `crc & 0xFF`).

**The receiver resynchronises by itself.** `packet_process_byte()` retries
`try_decode_packet()` at successive offsets, advancing one byte at a time on a
structural failure. A host does not have to frame perfectly for the ESC to
recover, and the ESC's own buffer is 520 bytes -- neither of which is true of
the popular host library (Section 9).

## 6. Commands and telemetry

Command ids from `datatypes.h:938+`; behaviour from `commands.c`. The payload's
first byte is the command id; multi-byte integers are **big-endian**.

### 6.1 The five ways to command a motor

| Command | Id | Payload | Scaling | Result |
| --- | --- | --- | --- | --- |
| `COMM_SET_DUTY` | 5 | `int32` | value / **100000** | duty cycle, -1.0 to 1.0 |
| `COMM_SET_CURRENT` | 6 | `int32` | value / **1000** | motor current in amps |
| `COMM_SET_CURRENT_BRAKE` | 7 | `int32` | value / **1000** | braking current in amps |
| `COMM_SET_RPM` | 8 | `int32` | value as-is | closed-loop electrical RPM |
| `COMM_SET_POS` | 9 | `int32` | value / **1000000** | position in degrees |
| `COMM_SET_HANDBRAKE` | 10 | `float32` | scale 1e3 | holding current at standstill |
| `COMM_SET_CURRENT_REL` | **84** | `float32` | scale 1e5 | current as a fraction of the configured max |

The first eight ids have been stable since the protocol was written;
`COMM_SET_CURRENT_REL` at 84 was appended later, so on firmware older than 5.2
take its id from that tree's own `datatypes.h` rather than from this table.

**Which one a droid should use is a real choice, not a detail.** Duty cycle is
open loop and behaves like a throttle; current control is torque control and
will happily spin a lifted wheel to its ERPM limit; RPM control is closed loop
and needs the motor model to be right. The hobby's PPM path (Section 8) uses
whatever `PPM_CTRL_TYPE` the builder set, which defaults to `PPM_CTRL_TYPE_NONE`
-- that is, nothing at all until configured.

### 6.2 Keeping the motor alive

| Command | Id | Payload | Note |
| --- | --- | --- | --- |
| `COMM_ALIVE` | 30 | none | Resets the timeout and nothing else. **Three bytes plus framing** |

### 6.3 Telemetry

`COMM_GET_VALUES` (id 4) returns every field; `COMM_GET_VALUES_SELECTIVE`
(id 50) takes a `uint32` bitmask and returns only the requested fields, echoing
the mask first. Fields in mask-bit order, with the scaling each is encoded at
(`commands.c:396-478`):

| Bit | Field | Encoding |
| --- | --- | --- |
| 0 | FET temperature | `float16`, scale 1e1 |
| 1 | Motor temperature | `float16`, scale 1e1 |
| 2 | Average motor current | `float32`, scale 1e2 |
| 3 | Average input current | `float32`, scale 1e2 |
| 4, 5 | Average `id`, `iq` | `float32`, scale 1e2 |
| 6 | Duty cycle now | `float16`, scale 1e3 |
| 7 | RPM | `float32`, scale 1e0 |
| 8 | **Input voltage** | `float16`, scale 1e1 |
| 9 - 12 | Amp hours, charged; watt hours, charged | `float32`, scale 1e4 |
| 13, 14 | Tachometer, absolute tachometer | `int32` |
| 15 | **Fault code** | one byte, `mc_fault_code` |
| 16 | PID position | `float32`, scale 1e6 |
| 17 | Controller id | one byte |
| 18 | Three MOSFET temperatures | three `float16`, scale 1e1 |
| 19, 20 | Average `vd`, `vq` | `float32`, scale 1e3 |
| 21 | **Status byte** | bit 0 = timeout active, bit 1 = kill switch active. **Firmware >= 5.03** |

Two consequences:

**Bit 21 is the field that matters most.** The ESC will tell you it has timed
out, and will tell you its kill switch is asserted. It needs **firmware >=
5.03**: at 5.02 the selective mask stops at bit 20, so a 6.7 PRO on its factory
5.2 cannot report either. A Sabertooth, whose bus is write-only, cannot say
anything at all about its own safety state.

**Bits 2, 3, 4, 5, 19 and 20 are destructive reads.** They call
`mc_interface_read_reset_avg_*()`, which resets the averaging accumulator. Two
consumers polling the same ESC corrupt each other's numbers. A selective mask
that omits them is the correct default for a status page.

### 6.4 Identification

`COMM_FW_VERSION` (id 0) replies with firmware major, firmware minor, the
**`HW_NAME` string, NUL-terminated**, then the 12-byte STM32 UUID
(`commands.c:231-243`). Vedder's tree has two candidate sources:

| hwconf | Flipsky Mini V6 MK5 (`HW60_IS_MK5`) | Original VESC 6 (`HW60_IS_MK1`) |
| --- | --- | --- |
| Trampa VESC 6, `hwconf/trampa/vesc6/hw_60_core.h` | `"60_MK5"` | `"60"` |
| Flipsky's own, `hwconf/flipsky_official/flipsky_v6/hw_flipsky_60_core.h` | `"Flipsky_60_MK5"` | `"Flipsky_60"` |

The vendor names its hardware `60_MK5` and `60` in its spec body and its
comparison blog, which matches the Trampa VESC 6 target, not the Flipsky one.
protoR2 takes `60_MK5` on the Trampa VESC 6 hwconf as the supported target
(Section 1.1). A shipped unit has not been read; until one is, do not match on
the exact string. Both hwconfs carry the same names at `release_7_00`.

**How VESC Tool picks firmware for it** (`vedderb/vesc_tool`, branch
`release_7_00`, `pages/pagefirmware.cpp`). The firmware page shows the
hardware name the connected ESC reported (`:189-190`). It splits each
firmware folder's name at `_o_` and lists the folder only when one part equals
that hardware name, case ignored; it lists them all when the ESC reported none
(`:251-262`). Before it uploads, it
warns that an upload clears all the ESC's settings when one firmware matched
(`:626-632`), and that firmware for the wrong hardware version will damage the
hardware when more than one is listed (`:633-638`). Which folder names the
firmware bundle holds was not read: the firmware files are not in the
repository's tree.

## 7. Safety

> [!CAUTION]
> This section is the reason the sheet exists. Read it before writing a host
> implementation.

### 7.1 The motor timeout stops nothing

`timeout.c` runs a 10 ms thread. When `chVTTimeElapsedSinceX(last_update_time)`
exceeds `timeout_msec`, it unlocks the motor interface and calls
`mc_interface_set_brake_current(timeout_brake_current)` on both motor threads.

The two numbers that decide what that means:

| Setting | Firmware default | Source |
| --- | --- | --- |
| `timeout_msec` | **1000 ms** | `appconf_default.h:27-28` |
| `timeout_brake_current` | **0.0 A** | `appconf_default.h:30-31` |

A brake current of zero is not a brake. The motor is released and the droid
freewheels -- **one full second after the host stops talking**, and then
indefinitely. On a slope, or with any momentum, that is a runaway.

This is the opposite of an armed Sabertooth 2x25 V2, whose serial timeout stops
the motors.

`timeout_msec` of 0 disables the timeout entirely, which is worse again.

### 7.2 Telemetry does not feed the watchdog

Only these reset the timeout, verified by reading every `timeout_reset()` call
site in `commands.c`:

`COMM_SET_DUTY`, `COMM_SET_CURRENT`, `COMM_SET_CURRENT_BRAKE`, `COMM_SET_RPM`,
`COMM_SET_POS`, `COMM_SET_HANDBRAKE`, `COMM_SET_CURRENT_REL`, `COMM_ALIVE`, and
`COMM_SET_DETECT` in one branch.

`COMM_GET_VALUES` does not. A status page polling telemetry at 1 Hz keeps no
motor alive, and a host that stops sending setpoints has one second before the
ESC lets go.

### 7.3 No serial command sets the timeout on its own

There is **no `COMM_SET_TIMEOUT`**. `timeout_msec` and `timeout_brake_current`
live in `app_configuration`, a serialised blob whose layout changes between
firmware versions, carries a signature, and holds every other app setting with
it. Two commands write it, both whole:

| Command | Firmware | Effect |
| --- | --- | --- |
| `COMM_SET_APPCONF` (id 16) | all | Rewrites the app config and stores it in flash |
| `COMM_SET_APPCONF_NO_STORE` | **6.00 and later** | Rewrites it for this boot only: applies the timeout at once and writes no flash |

So on the Flipsky Mini V6 MK5's 6.02 or 7.00 a host *could* read the app config, edit
the two fields and write it back for one boot. A blob from another firmware
version is refused. On a 6.7 PRO's 5.2 only the flash-writing command exists.

A Sabertooth 2x25 V2 arms its timeout over the wire with command 14, in four
bytes; the VESC has no equivalent single command. **protoR2 never writes the
ESC's config** (#536). Its UART driver reads `timeout_msec` and
`timeout_brake_current` with `COMM_GET_APPCONF` and warns when they are still
the 1000 ms / 0 A defaults; the timeout stays the builder's setting in VESC
Tool. The PWM path cannot read either.

### 7.4 The kill switch

`KILL_SW_MODE` (`datatypes.h:899-910`) lets the ESC watch a pin itself and stop
on it, independently of the serial link. It needs **firmware >= 5.03** (the
firmware CHANGELOG adds kill-switch support under 5.03), so a 6.7 PRO on 5.2 has
none. The table is `master`'s ten modes; `release_6_02`, which the Flipsky Mini
V6 MK5 ships, has only the first five: disabled, PPM low and high, ADC2 low and
high (`datatypes.h:915-921` at that tag), and so does `release_7_00`
(`datatypes.h:894-900`). ADC2 low, the one protoR2 uses, is in
both:

| Mode | Watches |
| --- | --- |
| `KILL_SW_MODE_DISABLED` | nothing -- the default |
| `..._PPM_LOW` / `..._PPM_HIGH` | the PPM input pin (PB6) |
| `..._ADC2_LOW` / `..._ADC2_HIGH` | ADC2, threshold 1.65 V |
| `..._ADC3_LOW` / `..._ADC3_HIGH` | ADC3, threshold 1.65 V |
| `..._SWDIO_LOW` / `..._SWDIO_HIGH` | PA13 |
| `..._SWCLK_LOW` / `..._SWCLK_HIGH` | PA14 |

When asserted, the timeout thread applies the brake current *and* calls
`mc_interface_ignore_input_both(20)`, so commands arriving over serial are
ignored rather than merely overridden. It is reported back on status bit 21.
The timeout thread reads the pin every 10 ms and applies the brake current
directly, so the PPM app's ramp (Section 8.2) does not delay it. The brake
current is `timeout_brake_current`, the same as Section 7.1's: at its 0 A
default a kill releases the motor rather than braking it (`timeout.c:193-232`,
`release_6_02`).

**ADC2 is COMM pin 2** (Section 4.3), `PA6` on the MCU. The firmware sets that
pin to analog input with no pull either way (`hw_60_core.c:137`,
`hw_60_core.h:245-246`, `release_6_02`). Whether the board fits a resistor of
its own on it is `UNKNOWN`: no schematic was read. Left floating, ADC2 can sit
either side of the 1.65 V threshold, so a floating ADC2 may not read as a kill.
*Expected, unverified.*

**This is a hardware estop the ESC enforces and host firmware cannot defeat.**
It costs a GPIO and one VESC Tool setting per ESC. It is also, notably, the
only VESC safety mechanism that does not depend on the serial link being
healthy. protoR2's optional kill-switch line is one GPIO52 wire to both ESCs, in
kill-when-low mode on ADC2 (#533, Section 1.1).

### 7.5 Faults are reported, not just latched

`mc_fault_code` (`datatypes.h:145-174`) has 29 values, among them
`FAULT_CODE_OVER_VOLTAGE`, `UNDER_VOLTAGE`, `DRV`, `ABS_OVER_CURRENT`,
`OVER_TEMP_FET`, `OVER_TEMP_MOTOR`, `MCU_UNDER_VOLTAGE`,
`BOOTING_FROM_WATCHDOG_RESET` and `UNBALANCED_CURRENTS`. Bit 15 of the telemetry
reply carries the current one.

`FAULT_CODE_BOOTING_FROM_WATCHDOG_RESET` deserves a note: the ESC tells you it
rebooted from its own watchdog, which a host can treat the way it treats a
watchdog reset of its own.

### 7.6 The ESC's independent watchdog

Separate from all of the above, `timeout_init()` arms the STM32 IWDG with a
reload of 140 at prescaler 4 -- **a 12 ms window** (33 ms worst case at the
slowest LSI). It is fed only if the monitored motor, CAN and timer threads all
report progress. A wedged VESC resets itself in well under a tenth of a second.
Nothing a host does affects this, and a host cannot rely on it either: a reset
ESC comes back with its outputs off and its serial app restarting.

### 7.7 After a firmware update

When one firmware matched, VESC Tool warns that an upload clears all the
ESC's settings and the configuration has to be done again (Section 6.4).

At start the firmware reads its stored app and motor configurations back and
checks each one's CRC. If the read or the check fails, it loads the defaults,
and sets the app configuration's CAN baud and `controller_id` from its backup
data (`conf_general.c:335-367` and `:436-466`, `release_7_00`). The CRC is taken
over the whole structure at the running firmware's size (`app.c:225-235`).
Both structures changed between 6.02 and 7.00: the app configuration drops the
Balance app's settings (`datatypes.h:965` at `release_6_02`), the motor
configuration gains new limits such as `l_in_current_map_start`, and both
signatures differ (`confgenerator.h:11-12`). So a 6.02 configuration is read
back against a different layout, and coming back at defaults is the expected
result: *expected, unverified*, nothing has been updated on hardware.

**When the CAN id and baud are kept.** 7.00 takes them from its backup data
only when that data carries a CAN init flag; otherwise it falls back to the
default baud, `CAN_BAUD_500K`, and an id derived from the chip's UUID
(`conf_general.c:136-143`, `release_7_00`; `HW_DEFAULT_ID`, `hwconf/hw.h:566-568`).
6.02's backup data has no CAN fields and no such flag: odometer, runtime and
hardware config only (`datatypes.h:1449-1459`, `release_6_02`). So an ESC
updated from 6.02 comes back with the default baud and a UUID-derived id. They
are kept on a later update from 6.06.6 or newer, which is what the CHANGELOG's
"Persistent CAN ID and CAN Baud across firmware updates" means (`CHANGELOG.md`,
6.06.6). *Expected, unverified.*

## 8. Two ways in: VESC UART and R/C PPM

The two are different control interfaces with different costs, and Section 10
shows the hobby uses the second.

### 8.1 VESC UART

Full binary protocol, 115200 baud by default (`app_uartcomm.c:32`,
`appconf_default.h:223-224`), 8N1. Bidirectional: commands in, telemetry out.
One wire pair per ESC, or one pair to the first ESC and `COMM_FORWARD_CAN`
(id 34) to reach the second over CAN. protoR2 uses the second (#535). A
forwarded setpoint resets the second ESC's timeout too (`comm_can.c`, 5.02 and
6.00).

The Dual FSESC6.7 Plus is not a way round this: it is two MCUs joined by
internal CAN (vendor listing), so it buys nothing over two ESCs on a CAN
cable, and one user report says its master ran a command on itself instead of forwarding it
(https://vesc-project.com/node/4850, no replies). It is out of scope.

**What it buys:** per-wheel setpoints in real units, battery voltage, motor and
FET temperature, RPM, fault codes, and (firmware >= 5.03) the ESC's own timeout
and kill-switch state. A Sabertooth reports nothing, and a hoverboard
controller on hacked firmware reports no fault codes or safety state.

**What it costs:** a UART per ESC (or CAN), a request/response discipline on a
real-time loop, and a builder who has configured the app in VESC Tool.

**`COMM_SET_DUTY` sets the duty itself.** The motor's maximum duty,
`l_max_duty` (default 0.95, `mcconf_default.h:81`), only caps it
(`mcpwm_foc.c:2912, 3937, 4013`, `release_6_02`). The PPM app instead scales its
whole input range to it (Section 8.2).

**The CAN bus**, defaults from `appconf_default.h` at `release_6_02`:

| Setting | Default | Source |
| --- | --- | --- |
| `controller_id` | -1, derived from the chip's UUID | `:24-25` |
| `can_mode` | `CAN_MODE_VESC` | `:33-34` |
| `can_baud_rate` | `CAN_BAUD_500K` | `:54-55` |

Each ESC on one bus needs its own `controller_id`, and both the same baud and
mode. A CAN bus is terminated at both ends with 120 ohm (TI, *Controller Area
Network Physical Layer Requirements*, SLLA270, "Line Terminations"), so a
correctly terminated pair reads about **60 ohm** across `CAL` and `CAH` with
the power off. Whether the Flipsky Mini V6 MK5 carries a terminator of its own
is `UNKNOWN`.

### 8.2 R/C PPM

The ESC decodes standard servo pulses on PB6. Defaults from
`appconf_default.h:86-129`:

| Setting | Default |
| --- | --- |
| `PPM_CTRL_TYPE` | `PPM_CTRL_TYPE_NONE` -- **disabled until configured** |
| Pulse start / centre / end | 1.0 / 1.5 / 2.0 ms |
| Hysteresis (`hyst`, the deadband) | 0.15 |
| Median filter | on |
| **Safe start** | **on** |
| Ramp time up / down (`ramp_time_pos` / `ramp_time_neg`) | 0.4 s / 0.2 s |
| PID max ERPM | 15000 |
| **Multiple ESCs over CAN** (`multi_esc`) | **on** (`:125-126`) |

Safe start is worth naming: `app_ppm.c:334-399` refuses to drive the motor until
it has seen `MIN_PULSES_WITHOUT_POWER` consecutive idle pulses after startup, a
timeout or a fault. A droid whose transmitter is already at throttle when the
ESC powers up does not lurch.

The PPM path applies the **same** `timeout_get_brake_current()` on pulse loss
(`app_ppm.c:169-183`), so Section 7.1's finding applies identically: losing the
signal releases the motor unless a brake current was configured.

What `app_ppm.c` (`release_6_02`) does with a pulse, in this order:

- **Deadband** (`:189`, `utils_deadband()` in `util/utils_math.c:59`). An input
  inside it reads as zero. The rest is stretched to start from zero, so with
  the 0.15 default an input of 20 % comes out as (0.20 - 0.15) / 0.85, about
  5.9 %. With 0.03 it comes out as 17.5 %.
- **Ramp** (`:195-211`). The output steps towards the input: over
  `ramp_time_pos` for a full step while the input's size grows, over
  `ramp_time_neg` while it shrinks. **Neutral is an input like any other**, so
  a stop sent as the neutral pulse ramps down over `ramp_time_neg` too. A ramp
  time of 0.01 s or less turns that ramp off.
- **Duty** (`:335`). In duty control, full input is `l_max_duty` (default 0.95,
  Section 8.1), so a lower `l_max_duty` lowers top speed and keeps the whole
  input range.
- **Multiple ESCs over CAN** (`:467-478`). With `multi_esc` on, an ESC in duty
  control sends its own duty to every ESC it has heard on CAN lately. Two ESCs
  that each take their own pulse, joined by a CAN cable, therefore each command
  the other's motor as well.
- **Lost pulse** (`:169-183`). The timeout's brake current is applied at once,
  with no ramp, and with `multi_esc` on it is sent to the ESCs on CAN too.

**What it buys:** one GPIO per foot, a standard servo pulse any MCU's PWM
peripheral generates, no protocol, no round trips, and the mixing stays in the
host's software.

**What it costs:** everything in Section 6.3. No telemetry, no fault codes, no
identification, no way to know the ESC is even connected.

### 8.3 They are not freely combinable

`app.c` (`release_6_02`) starts the COMM header UART for four `app_use`
values, one of them only conditionally. `release_7_00` has no `APP_BALANCE`
(`datatypes.h:598-610`, `app.c`), so there it is the first three:

| `app_to_use` | COMM header UART started? |
| --- | --- |
| `APP_UART` | yes |
| `APP_PPM_UART` | yes, **and** PPM |
| `APP_ADC_UART` | yes, and ADC |
| `APP_BALANCE` | yes, **only when the IMU is the internal one** |
| `APP_PPM`, `APP_ADC`, `APP_NUNCHUK`, `APP_NRF`, `APP_CUSTOM`, `APP_PAS`, `APP_ADC_PAS`, `APP_NONE` | **no** |

So:

- A builder who set the app to `APP_PPM` -- the natural thing to do when
  commanding by servo pulse -- has **no serial port at all**. A host cannot read
  telemetry, identify the board, or detect its presence.
- `APP_PPM_UART` gives both, but PPM writes a setpoint on every one of its own
  iterations, so **PPM wins**: serial setpoints are overwritten rather than
  merged. Useful for telemetry beside a PPM drive; useless for control.
- The `permanent_uart_enabled` setting that stays on regardless
  (`appconf_default.h:60-61`) applies to `UART_PORT_BUILTIN` --
  **the NRF/Bluetooth module port**, on PC11/PC12 (`app.c:167-170`,
  `hw_flipsky_60_core.h:247-255`), not the COMM header.

**The choice of control interface therefore reaches the builder's VESC Tool
settings**: serial control needs `APP_UART` (or `APP_PPM_UART` /
`APP_ADC_UART`) set there, alongside the baud rate.

## 9. Libraries

### 9.1 `SolidGeek/VescUart` -- the one everybody uses

Version 1.0.1. Its packing, its CRC and its scalings are correct and match the
firmware exactly (duty x100000, current x1000, RPM as-is). Its receive path is
not safe to build a drive loop on, for four separate reasons, all read in source
this session.

**Defect 1 -- it blocks, by spinning.** `receiveUartMessage()` is
`while (millis() < timeout && messageRead == false)` around a
`while (serialPort->available())`, with a default `_TIMEOUT` of **100 ms**
(`VescUart.h:52`). Every getter -- `getVescValues()`, `getFWversion()` -- is a
busy-wait of up to 100 ms with no yield: one unanswered read spans five periods
of a 50 Hz control loop.

**Defect 2 -- the timeout wraps.** `uint32_t timeout = millis() + _TIMEOUT;`
compared with `millis() < timeout`. In the 100 ms before `millis()` rolls over
at 49.7 days, `timeout` wraps to a small value and the loop exits immediately,
so every read fails until the rollover completes. A droid left powered does hit
this.

**Defect 3 -- it writes past the end of its buffer.** `messageReceived[256]`,
and `endMessage = messageReceived[1] + 5`, which reaches **260**. The bounds
check `if (counter >= sizeof(messageReceived)) break;` runs *after*
`messageReceived[counter++] = serialPort->read()` and only breaks the inner
loop, so the outer loop re-enters and writes indices 256, 257, 258, 259 -- and
then `messageReceived[endMessage] = 0` writes 260. Reachable from any reply
longer than 251 payload bytes, or from a desynchronised stream. `COMM_GET_VALUES`
at about 75 bytes never triggers it; `COMM_GET_MCCONF` would.

**Defect 4 -- it cannot read a long packet and does not resynchronise.** Start
byte `3` is an unimplemented `// ToDo`: it prints a message and leaves
`endMessage` at its initial 256 and `lenPayload` at 0, so the parser desyncs. An
unrecognised start byte prints "Unvalid start bit" and keeps appending. The
firmware's own decoder shifts one byte and retries (Section 5); this one does
not.

A fifth, cosmetic: `packSendPayload()` uses `if (lenPay <= 256)` to choose the
one-byte length header, so a 256-byte payload writes a length byte of 0 -- which
the firmware rejects as `len < 1`. The library never builds one, so it is an
off-by-one waiting for a caller rather than a live bug.

**Verdict:** correct as a specification of the wire format, unusable as-is in a
real-time drive path. Its send path is fine and is worth copying; its receive
path should be rewritten as a byte-at-a-time state machine fed from a
non-blocking drain, mirroring `packet_process_byte()`.

### 9.2 Others

| Library | URL | Note |
| --- | --- | --- |
| `gitcnd/VescUartLite` | https://github.com/gitcnd/VescUartLite | **Not adoptable** (read in full at `2a94446`, #310). Polled `serialEvent()` on a hard-wired `Serial`, not interrupt-driven; a 70-byte ring read as if contiguous, so a `COMM_GET_VALUES` reply (~75 B) reads past its end; an `unsigned char` length state that wraps at 253-255; start byte 2 only, no resync; `hw_name[4]` truncates `60_MK5` |
| `LiamBindle/PyVESC` | https://github.com/LiamBindle/PyVESC | Python. Useful as a second reading of the protocol, not as an implementation |
| `RollingGecko/VescUartControl` | https://github.com/RollingGecko/VescUartControl | The ancestor of `SolidGeek/VescUart` |

None of the libraries read here offers a non-blocking receive path ready to use
in a real-time loop. The framing is about 40 lines and the CRC is one 256-entry
table, so a receive state machine is a small job.

## 10. How the hobby actually uses these (non-normative)

### 10.1 The negative result, recorded so nobody repeats the search

Five astromech controller projects were cloned and grepped for `vesc`,
`flipsky`, `brushless` and `hub motor`, plus the local ShadowMD checkout:

| Project | Foot drive it supports | VESC hits |
| --- | --- | --- |
| `dankraus/padawan360` | Sabertooth, serial | **none** |
| `reeltwo/Reeltwo` | `SabertoothDriver.h`, `CytronSmartDriveDuoDriver.h`, `TB9051FTGMotorCarrier.h` | **none** |
| `reeltwo/PenumbraShadowMD` | Sabertooth | **none** |
| `ProtocolCosplay/Shadow-RC` | Sabertooth | **none** |
| `RealNobser/ShadowMD` | Sabertooth | **none** |
| MarcDuino | lights and sound only; no foot drive | n/a |

**No mainstream astromech controller speaks VESC UART, and none has a brushless
foot drive at all.** The hobby's foot controllers are Sabertooth-shaped.

### 10.2 The one implementation that exists, read in full

`Imperiallandm/Padawan360_mega_maestro_DYSV5W`, on disk locally, header comment
*"edits by STeven Sloan to accomodate the Flipsky esc's and brushless hub
motors"*. It commands them as **servo PWM**, and it is worth reading because it is
the only evidence of what a Flipsky droid actually does:

- `#define FOOT_CONTROLLER 1  //0 = Sabertooth Serial or 1 = individual ESC for
  PWM (HUB) motors` -- one compile-time switch, the whole selection mechanism.
- `Servo leftFootSignal; Servo rightFootSignal;` on pins **44 and 45**, marked
  `(R/C mode)`.
- `mixHubDrive(stickX, stickY, maxDriveSpeed)` mixes to two per-wheel servo
  angles: 90 is stop, 180 full forward, 0 full reverse. The comment credits
  *"KnightShade's SHADOW code with contributions for PWM Motor Controllers by
  JoyMonkey/Paul Murphy and Brad/BHD"* -- so the mixing is the SHADOW lineage's,
  not new.
- Software ramping (`RAMPING` per iteration toward the stick value) and a
  deadzone with a `RampingDeadzoneDelay` before it writes 90.
- `stopFeet()` writes 90 to both. That is the entire failsafe.
- **A calibration mode**: holding L1+L2+R1+R2 at drive speed 3 calls
  `mixHubDrive(..., CalibrationSpeed)` with `CalibrationSpeed = 127`, which maps
  to the servo endpoints, so the ESC can learn its throttle range. The
  repository's README describes the ritual, and its own header calls the whole
  path *"Experimental Hub Drive Code. Use at your own risk and test operation
  fully before going out in public."*

Its companion, `Imperiallandm/motorpolecounter`, exists solely to count a hub
motor's poles *"so you can then enter the correct value in your VESC software"*
-- which is the clearest single statement of what a VESC costs a builder that
the hobby has produced.

### 10.3 What the simulator already models

The R2-D2 Astromech Simulator carries the Flipsky answer as one catalogue row
holding its own wire settings (`src/js/config/hardware.js:242-243`):

> `{id:'flipsky', label:'Flipsky FSESC + hub motors', sim:'full', note:'Brushless
> hub motors, one ESC each, R/C-mode PWM on pins 44 and 45, mixed in software.
> FOOT_CONTROLLER 1.'}`

with `buildFootPWM(b)` as a one-word predicate every consumer asks, and a wiring
sheet that draws two PWM rows rather than one serial row
(`src/js/app/wiring.js:99-105`).

### 10.4 Why builders go brushless, and what bites them

Reasons, from build logs and the ODrive-for-astromech thread: no brush wear,
better power-to-weight in a foot shell, and -- the practical one -- gearbox
motors shear teeth under a heavy droid, so hub motors solve a mechanical failure
rather than an electrical one.

Costs: motor detection and FOC tuning in VESC Tool, cogging at the creeping
speeds a droid actually uses in a crowd, and pole counts a builder has to
measure. Documented builds run 4-inch hub motors on an 18 V tool pack, and Q85
e-bike hub motors modified for R2 feet.

> [!NOTE]
> **Even the one filmed build is not of this product.** The R2 brushless build
> series uses a **Flipsky FSESC 4.20**, an older and lower-specified controller,
> not a V6. Two sources confirm it: the videos' descriptions and the builder's
> parts list. It runs an 18 V tool pack with R/C PWM tank mixing and wired Hall
> sensors. Combined with Section 10.1, that leaves **zero** documented astromech
> builds of a Flipsky V6.

## 11. Setting it up for protoR2 (#545)

How a builder sets it up and wires it for protoR2 is the
[Flipsky Mini V6 MK5 guide](../flipsky-vesc-guide.md).

## 12. Quick Reference

- Field: Framing. Value: `<start> <len> <payload> <crc-hi> <crc-lo> 0x03`.
- Field: Start byte. Value: **2** for payload 1-255, **3** for 256-65535, **4** above. The start byte is also the header length in bytes.
- Field: Shortest-header rule. Value: a 16-bit length below 255, or a 24-bit length below 65535, is **rejected**.
- Field: CRC. Value: **CRC-16/CCITT, polynomial `0x1021`, init 0, no final XOR, over the payload only, transmitted big-endian**.
- Field: Max payload. Value: `PACKET_MAX_PL_LEN` = **512**; receive buffer 520.
- Field: Error signalling. Value: **none**. A bad packet is dropped silently; there is no NAK.
- Field: Baud. Value: **115200**, 8N1, configurable in VESC Tool.
- Field: Logic level. Value: **3.3 V both directions**. Direct ESP32 connection; a 5 V host needs a level shifter.
- Field: COMM connector, Flipsky Mini V6 MK5. Value: `SWITCH, ADC2, TX/SCL, RX/SDA, ADC1, GND, 3.3V, 5V`.
- Field: COMM connector, Mini FSESC6.7 PRO. Value: `ADC3, ADC2, TX/SCL, RX/SDA, ADC1, GND, 3.3V, 5V`.
- Field: Serial pins. Value: **USART3, PB10 TX, PB11 RX** -- shared with I2C2, which the firmware stops before starting the UART.
- Field: PPM capture pin. Value: **PB6, TIM4 channel 1**. Which connector pin exposes it: **UNKNOWN**.
- Field: BEC. Value: 5 V at 1 A.
- Field: Input voltage. Value: **14-60 V, 4-13S**; vendor advises 4S-12S.
- Field: `COMM_SET_DUTY`. Value: id **5**, `int32`, value / 100000.
- Field: `COMM_SET_CURRENT`. Value: id **6**, `int32`, value / 1000 amps.
- Field: `COMM_SET_RPM`. Value: id **8**, `int32`, electrical RPM.
- Field: `COMM_ALIVE`. Value: id **30**, no payload, resets the timeout.
- Field: `COMM_GET_VALUES`. Value: id **4**; selective variant id **50** takes a `uint32` mask and echoes it.
- Field: `COMM_FW_VERSION`. Value: id **0**; replies major, minor, `HW_NAME` NUL-terminated, 12-byte UUID.
- Field: `HW_NAME`. Value: **`60_MK5`** for the Flipsky Mini V6 MK5 on the Trampa VESC 6 hwconf (`60` for the original VESC 6); Flipsky's own hwconf builds `Flipsky_60_MK5`. A shipped unit has not been read.
- Field: Telemetry status bit. Value: mask **bit 21**; bit 0 = timeout active, bit 1 = kill switch active. **Firmware >= 5.03**.
- Field: Destructive telemetry fields. Value: mask bits **2, 3, 4, 5, 19, 20** reset their averaging accumulators on read.
- Field: Motor timeout. Value: **1000 ms** default. No command sets it on its own; `COMM_SET_APPCONF_NO_STORE` (6.00+) rewrites the whole app config for one boot. protoR2 reads it and warns, never writes.
- Field: Timeout brake current. Value: **0.0 A** default -- the motor is **released**, not braked.
- Field: Commands that reset the timeout. Value: the seven `COMM_SET_*` motor commands and `COMM_ALIVE`. **`COMM_GET_VALUES` does not.**
- Field: Kill switch. Value: `KILL_SW_MODE`; on `release_6_02` and `release_7_00` five modes, on the PPM or ADC2 pin (`master` adds ADC3, SWDIO and SWCLK); **disabled by default**; **firmware >= 5.03**.
- Field: ESC independent watchdog. Value: STM32 IWDG, **12 ms** window, fed by thread progress.
- Field: App required for serial control. Value: **`APP_UART`**, `APP_PPM_UART` or `APP_ADC_UART` (`APP_BALANCE` also starts it with the internal IMU). With `APP_PPM` the COMM header UART is **not started**.
- Field: PPM defaults. Value: control type **`NONE`** (disabled), 1.0/1.5/2.0 ms, safe start **on**, ramp 0.4 s up / 0.2 s down.

## 13. Open Items

1. **What does a shipped Flipsky Mini V6 MK5 report as `HW_NAME`, and what app,
   timeout and brake current is it pre-configured for?** The vendor names it
   `60_MK5` (Section 6.4); no unit has been read. Settled by `COMM_FW_VERSION`
   and `COMM_GET_APPCONF` on a real board -- which is also the cheapest possible
   first test, and needs an ESC this project does not own.
2. **Which COMM pin carries PB6 (PPM)?** The two vendor drawings disagree
   (Section 4.3). Settled by continuity from the connector to the MCU pin, or by
   injecting a servo pulse and watching VESC Tool's decoded PPM.
3. **What `timeout_brake_current` is safe for a droid?** Setting it non-zero
   turns a starved ESC from coasting into braking, which is what a droid wants --
   but it is a builder-side VESC Tool setting, and a wrong value brakes hard.
   `UNKNOWN` what value to recommend: none was found in Vedder's, ROS or eskate
   sources. *Expected, unverified:* the timeout applies brake current, never a
   handbrake, and regenerative braking fades towards zero torque at standstill,
   so a timed-out droid on a slope still creeps; only the host's zero-frame
   stream holds it.
4. ~~**Does `gitcnd/VescUartLite` repeat the buffer defect?**~~ Closed: read in
   full, not adoptable (Section 9.2). The framing is written in-house.
5. **Hub motor and pack figures for a droid.** No astromech source states current
   draw, pole count or KV for a specific R2 build. `motorpolecounter` exists
   because builders measure poles themselves. An astromech.net brushless thread
   or a build log would settle it.

## 14. Sources

**Normative (primary): VESC firmware source**

- Repository: https://github.com/vedderb/bldc
- `comm/packet.c`, `comm/packet.h` -- framing, CRC placement, resynchronisation
- `comm/commands.c` -- every command handler, telemetry layout, timeout resets
- `util/crc.c` -- the CRC-16 table and polynomial
- `util/buffer.c` -- the scaled integer encodings
- `datatypes.h` -- `COMM_PACKET_ID`, `mc_fault_code`, `app_use`, `KILL_SW_MODE`
- `timeout.c`, `timeout.h` -- the motor timeout, the kill switch, the IWDG
- `applications/app.c` -- which app starts which UART port
- `applications/appconf_default.h` -- every default quoted in this sheet
- `applications/app_uartcomm.c`, `applications/app_ppm.c`
- `hwconf/flipsky_official/flipsky_v6/hw_flipsky_60_core.h` -- **Flipsky's own
  board definition, in Vedder's tree**
- `hwconf/trampa/vesc6/hw_60_core.h`, `hw_60_mk5.h` at `release_6_02` -- the
  Trampa VESC 6 hwconf, `HW_NAME "60_MK5"`; `hw_60_core.c` -- ADC2's pin mode
- `motor/mcconf_default.h`, `motor/mcpwm_foc.c` -- `l_max_duty` and where it caps
  the duty
- `util/utils_math.c` -- `utils_deadband()`
- `comm/comm_can.c` -- forwarded setpoints reset the receiving ESC's timeout
- `CHANGELOG` -- kill-switch support added in 5.03
- Firmware tags compared: `5.02`, `6.00`, `release_6_02` (#310 gap research,
  2026-12-05), and `release_7_00` (2026-12-30)
- `conf_general.c`, `applications/app.c`, `confgenerator.h` at `release_7_00`
  -- what a stored configuration that fails its check falls back to

**Normative (primary): vendor**

- Flipsky V6 series: https://flipsky.net/collections/v6-series
- Flipsky Mini V6 MK5:
  https://flipsky.net/products/flipsky-mini-v6-mk5-with-power-button-base-on-vesc_6_mk5-with-aluminum-anodized-heat-sink
- Mini FSESC6.7 PRO 70A: https://flipsky.net/products/mini-fsesc6-7-pro-70a
- Flipsky's comparison of the two (hardware names `60` and `60_MK5`):
  https://flipsky.net/blogs/vesc-tool/difference-among-flipsky-mini-v6-7-pro-and-mini-v6-mk5
- Dual FSESC6.7 Plus user report: https://vesc-project.com/node/4850
- Product data read as JSON:
  https://flipsky.net/collections/v6-series/products.json
- VESC Tool and firmware downloads: https://vesc-project.com/
- VESC Tool's parameter files for 6.02 and 7.00, the label (`longName`) of each
  setting: https://github.com/vedderb/vesc_tool/tree/master/res/config/7.00
- VESC Tool's firmware page at branch `release_7_00`, how it lists firmware for
  the connected hardware and what it warns before an upload:
  https://github.com/vedderb/vesc_tool/blob/release_7_00/pages/pagefirmware.cpp
- TI, *Controller Area Network Physical Layer Requirements* (SLLA270), CAN
  termination: https://www.ti.com/lit/an/slla270/slla270.pdf

**Library source**

- https://github.com/SolidGeek/VescUart (read in full)
- https://github.com/gitcnd/VescUartLite (read in full at `2a94446`)
- https://github.com/LiamBindle/PyVESC
- https://github.com/RollingGecko/VescUartControl

**Ecosystem survey (primary source, non-normative)**

- https://github.com/Imperiallandm/Padawan360_mega_maestro_DYSV5W -- the only
  astromech Flipsky implementation found, read locally
- https://github.com/Imperiallandm/motorpolecounter
- https://github.com/dankraus/padawan360
- https://github.com/reeltwo/Reeltwo
- https://github.com/reeltwo/PenumbraShadowMD
- https://github.com/ProtocolCosplay/Shadow-RC
- https://github.com/RealNobser/ShadowMD
- https://github.com/mikeeddington-lgtm/r2d2-astromech-simulator -- the R2-D2
  Astromech Simulator, read locally

**Builder documentation**

- Printed Droid, foot motors: https://www.printed-droid.com/kb/foot-motor/
- Printed Droid, control systems:
  https://www.printed-droid.com/kb/control-systems-overview/
- Q85 hub motor conversion: https://r2djp.co.uk/2022/07/02/budget-q85-drive/
- "Brushless HUB Motors and ESC Setup - R2D2 Full Build", parts 4a and 4b:
  https://www.youtube.com/watch?v=L8AFCddUKxU and
  https://www.youtube.com/watch?v=9ywOSxZ97Vo
