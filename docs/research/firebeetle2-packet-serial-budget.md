# firebeetle2 pin and UART budget for a shared Sabertooth/SyRen packet-serial wire

Research for #559 (map #558). Sources: the repo at `origin/main` 56916924. Every
claim cites the file that owns it. Claims about real-controller behaviour come
from `docs/spec-sheets/sabertooth-syren-packet-serial.md` and stay *expected,
unverified*: nobody here owns the hardware.

## Answer

1. **The TX pin is GPIO20, UART1 (`UART_PORT_DRIVE`).** No new GPIO and no new
   UART controller. It displaces the other Foot Drive members (hoverboard,
   Flipsky Mini V6 MK5) only in the sense that one member is bound per boot. It
   displaces no RC channel.
2. **There is no free GPIO for S2.** But GPIO52 (`PIN_FOOT_KILL`) is idle
   whenever the Flipsky Mini V6 MK5 is not the bound Foot Drive member, and its
   polarity is already S2's (low = stop). Reusing that line as the S2 estop is
   the only option that costs no pin.
3. **Dome Rotation today is an RC pulse on GPIO48 (LEDC) to a Dome ESC
   (ISDT ESC70).** A dome-side seam already exists: `include/dome_rotation_backend.h`
   (#504), shaped like `include/drive_backend.h` and naming the SyRen as its
   expected second row. What it lacks is a way to reach UART1, which DriveTask owns.

## 1. UART controllers and the TX pin

| Controller | Owner on firebeetle2 | Pins | Source |
| --- | --- | --- | --- |
| UART0 | IDF console | 37/38 | `include/config.h:245`, `docs/pin_map.md:389-390` |
| UART1 | Foot Drive (`UART_PORT_DRIVE`) | TX 20 / RX 21 | `include/config.h:257,268-269` |
| UART2 | Dome link, permanently | 22/23 | `include/config.h:258,274-275` |
| UART3 | Audio module | 34/36 | `include/config.h:259,285-286` |
| UART4 | unclaimed (bench only) | none | `include/config.h:249` |

- The comment at `include/config.h:262-265` already names "a Sabertooth/Cytron-class
  motor driver" as something that "could be wired here instead", per ADR 0029's
  2026-08-26 amendment (`docs/adr/0029-board-capability-gates.md:127`).
- Packet serial is one-direction: host TX to every S1, host RX unconnected, up to
  8 devices on one line, Sabertooth and SyRen together
  (`docs/spec-sheets/sabertooth-syren-packet-serial.md:430-447`). So the wire is
  GPIO20 alone; GPIO21 carries nothing.
- Both existing backends already open UART1 on these pins in their `begin()`:
  `src/drivers/drive_backend_hoverboard.cpp:68`,
  `src/drivers/drive_backend_flipsky_vesc_uart.cpp:282`. The R/C variant of the
  Flipsky drives GPIO20/21 from LEDC channels 6/7 instead
  (`include/config.h:72-76`, `src/drivers/ledc_pwm.cpp:70`). A packet-serial
  `begin()` follows the same `DriveBackend::begin(HardwareSerial&)` contract
  (`include/drive_backend.h:149-155`).
- **What it displaces.** The Foot Drive member is chosen at reboot, one at a time
  (ADR 0027, ADR 0042, quoted at `include/config.h:77-79`). A Sabertooth member
  is a third choice on the same lane, not a new lane. RC channels sit on 28-33
  (`include/config.h:292-297`) and are untouched.
- **UART4 does not help.** It is a free controller, but the GPIO matrix needs a
  free pin to route it to, and there is none (section 2).
- **Bus time.** At the hobby's 9600 baud, feet (2 packets) plus dome (1) take
  12.5 ms of a 20 ms tick; at 38400, 3.13 ms
  (`docs/spec-sheets/sabertooth-syren-packet-serial.md:449-460`). Inference: the
  baud is a budget decision for the map, not a pin one.

## 2. GPIO budget and the S2 estop

- The DFR1237 routes 21 GPIOs the firmware may use:
  `4, 5, 7, 8, 20-23, 28-34, 36, 48-52` (`include/config.h:349-351`). The 20
  production inventory rows (`include/firebeetle_required_pins.inc:19-40`) plus
  `PIN_FOOT_KILL` (`include/config.h:329`) take all 21. The build fails on a
  duplicate claim (`include/config.h:368-389`).
- The remaining header pins are reserved: 37/38 are UART0, 35 is boot-mode
  strapping (`docs/pin_map.md:386-392`). "Reassignment permutes, it does not
  create" (`docs/pin_map.md:324-328`).
- **GPIO52** is driven only while the Flipsky Mini V6 MK5 is the bound Foot
  Drive member; otherwise nothing drives it (`include/foot_kill_line.h:43-44,71-72`,
  `docs/pin_map.md:392`). With a Sabertooth bound, GPIO52 is idle.
- S2 in packet serial is active-low, pulled high internally, and all S2 inputs
  may be tied together (`docs/spec-sheets/sabertooth-syren-packet-serial.md:390-403`).
  The Foot Kill Line is already low until the drive path is up, while the
  Latching Estop is latched and while contact is lost (`docs/pin_map.md:376`).
  Inference: the same line, driven when the Sabertooth member is bound, stops the
  feet **and** the dome in hardware. The policy in `foot_kill_line.h` names the
  Flipsky only; extending it is a decision for the map, not a fact here.
- Caveats carried over: GPIO52 is on the unmeasured VDD_IO_6 LDO rail and is
  also the battery-sense fallback reservation (`docs/pin_map.md:395-396`). The
  Flipsky line wants a pull-down at the ESC end (`docs/pin_map.md:376`); S2 has
  its own internal pull-up, so a pull-down there would hold the controllers in
  estop until the firmware drives high. Inference, unverified: which resistor a
  builder fits decides whether a reset reads as a stop.

## 3. Dome Rotation today, and the seam

- `DomeRotationTask` writes an RC pulse to `LEDC_CH_DOME` on `PIN_DOME_ESC`
  = GPIO48 (`include/config.h:314`,
  `src/drivers/dome_rotation_backend_rc_pwm.cpp:31-44`). The one profile row is
  the ISDT ESC70 (`include/dome_rotation_backend.h:73-79`).
- The seam is `include/dome_rotation_backend.h` (#504). It keeps the silence stop,
  estop, Sleep Mode, speed limit and turn plan above the line
  (`include/dome_rotation_backend.h:7-19`), reports output as a share so a
  packet backend can feed the Dome Bearing (`:21-24`), and already names
  "#309's SyRen 10 on packet serial" as its next row, with an autobaud start-up
  rule and its own stop (`:67-71`).
- **The gap.** The seam's functions take no `HardwareSerial` and are
  "Dome Rotation task only" (`include/dome_rotation_backend.h:96-110`). UART1 is
  owned by DriveTask (`src/tasks/drive.cpp:5-6,40`), and `send()` must only be
  called from the task that owns the lane (`include/drive_backend.h:157-162`).
  Both tasks run on Core 1 (`src/main.cpp:573,588`). A SyRen on the shared wire
  therefore needs one writer for UART1: either DriveTask sends the dome packet
  handed to it by DomeRotationTask, or the lane gets a lock. That is a decision
  for the map; neither exists today.
- With a SyRen bound, GPIO48 stays an inventory row and is simply unused; it is
  not freed for anything else without editing the inventory.

## Open for the map

- Who writes the dome packet on UART1 (DriveTask relay versus a shared-lane lock).
- Whether the Foot Kill Line becomes the S2 line for the Sabertooth member, and
  which pull resistor the builder guide names.
- The baud, given the bus-time table.

## Corroborating sources

- **#537 (the Flipsky Mini V6 MK5 pin budget) reached the same constraints.**
  Pins, not peripherals, are the limit. GPIO52 was the only free GPIO. UART4 is
  unclaimed but has no free pin pair. The first ESC goes on UART1 at GPIO20/21,
  which replacing the hoverboard frees. The packet-serial wire takes that same
  lane. Since #537, GPIO52 has gone to the Foot Kill Line, so nothing is free now.
- **`docs/spec-sheets/flipsky-vesc-foot-drive.md:75-76`:** the kill line is
  optional, on GPIO52, kill-when-low, and conflicts with the battery-sense
  fallback. S2 inherits the same pin and the same conflict if it reuses that line.
- **`docs/topology.md:70-73,82`:** the SyRen 10 is the Roadmap member for Dome
  Rotation, next to the Tested ISDT ESC70 on LEDC PWM. The Sabertooth 2x25 is the
  Roadmap member for Foot Drive, behind the pluggable Foot Drive interface.
- **#504 (closed) built the seam.** Slice S3a (merged `b80e221d`) put the 0.5 s
  silence stop, estop and Sleep Mode neutral, S2's discard, the 30 s cap, the
  speed limit and the Dome Bearing above the seam. It moved the pulse-to-share
  step below it "so ... a packet-serial product (#309) can feed it without
  pulses". It also left a place for the packet-serial row without writing it. The
  seam's measured stack chain led to the P4 Dome Rotation stack stepping
  4608 -> 5120 B, so a SyRen row that adds a call should re-walk the chain.
- **`docs/spec-sheets/isdt-esc70-dome-esc.md` §10.1 (line 615) and §11 (line
  660):** the community's usual dome controller is a SyRen 10 on packet serial,
  and these sections cover how it differs from the ESC70. The ESC70's two-second
  neutral rule is the start-up rule of today's row (§3, line 118). A SyRen row
  brings its own start-up rule (autobaud) instead.
