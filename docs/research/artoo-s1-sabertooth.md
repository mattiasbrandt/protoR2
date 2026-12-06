# artoo-esp32: a Sabertooth on S1, a SyRen for the dome, an S2 e-stop line (#560)

Research for #560 (parent #558). Answered from the repo's source of truth on
`origin/main` at 56916924. Line numbers are against that commit. Nothing here was
measured on a board; every "UNKNOWN" names what would settle it.

Naming: on this page **PCB S1/S2/S3** are the Artoo Controller PCB's serial
headers, and **Sabertooth S1/S2** are the motor driver's screw terminals. They are
different things that share a name.

## Answer in short

1. **Yes, by pin and by trace, a Sabertooth can replace the hoverboard on PCB S1.**
   PCB S1 is UART1, TX GPIO 16 / RX GPIO 17 (`include/config.h:14`,
   `include/config.h:164`, `include/config.h:171-172`, `docs/pin_map.md:78`).
   Packet serial needs only the host's TX on Sabertooth S1, and the host's RX is
   not connected (`docs/spec-sheets/sabertooth-syren-packet-serial.md:434-438`).
   The trace that "locks" PCB S1 to hoverboard is a GPIO-to-header trace, not a
   protocol: nothing on the PCB is hoverboard-specific in the repo's record.
   Electrical compatibility of a 3.3 V TX with the Sabertooth's S1 input is
   **UNKNOWN** (see below).
2. **The SyRen shares that same wire.** Both products take packet serial on one
   TX line, up to 8 devices selected by address (`sabertooth-syren...md:434-447`),
   hobby convention Sabertooth 128 / SyRen 129 (`sabertooth-syren...md:558-559`).
   So the SyRen connects to PCB S1's TX (GPIO 16), in parallel with the
   Sabertooth. There is no other free hardware UART TX on this board
   (`docs/pin_map.md:87-93`): UART2 is the dome link on PCB S3 and its TX is
   committed there; PCB S2's TX is a software bit-bang (`include/config.h:166`,
   `docs/pin_map.md:160`). A SyRen on the shared wire costs no pin. Dropping the
   ISDT ESC70 on GPIO 25 (`include/config.h:219`) for it is the operator's choice,
   not a wiring constraint.
3. **A shared Sabertooth-S2 e-stop line has no dedicated pin.** The PCB has no
   header for it in the repo's record. The only GPIOs with a header and no
   firmware role are CH3-CH6, and only in SBUS modes:
   GPIO 2, 4, 12, 27 (`docs/pin_map.md:183-190`, `include/config.h:196-199`).
   In Standard PWM mode all six are RC inputs and there is **no** free pin.
   Candidate, if SBUS is used: **GPIO 27 (CH6) or GPIO 4 (CH4)**. GPIO 2 and 12
   are classic-ESP32 boot strapping pins (Espressif ESP32 datasheet; not recorded
   in this repo for artoo-esp32 -- verify before choosing), and an e-stop line must
   not be driven low at boot (that e-stops both drivers, `sabertooth-syren...md:408-413`).
   Wiring would be: all Sabertooth/SyRen S2 terminals tied together
   (`sabertooth-syren...md:394-398`) to that CH header's IO pin.

## What ADR 0029 and ADR 0042 actually rule

- ADR 0029 (2026-08-26 amendment) sets artoo-esp32's drive set to `{hoverboard}`
  because "its PCB traces exactly one UART to hoverboard (S1), with no spare UART
  to wire anything else" (`docs/adr/0029-board-capability-gates.md:123-126`), and
  rules "replace, never append" (`0029:130-134`).
- ADR 0042's table repeats it: `artoo-esp32 | drive | {hoverboard} -- PCB traces
  one UART to S1, no spare | no` selector (`docs/adr/0042-...md:46`).
- The 2026-09-09 amendment moved the selector condition: a Component Member exists
  where **identity reports more than one selectable member**, not where the Gate set
  has more than one option (`0042:162-165`).

**Reading.** Both ADRs argue from "no spare UART". That argues against *appending*
a second controller, which ADR 0029 already forbids. It does not argue against a
Sabertooth *replacing* the hoverboard on the one UART -- the same shape ADR 0042
grants sound (three modules, one pin, a selector; `0042:47`). The repo records no
fact that makes PCB S1 hoverboard-only beyond that sentence. So ADR 0029's
`{hoverboard}` is a statement of what was decided, not of topology, and widening
it to `{hoverboard, sabertooth}` is the ADR 0029 amendment ADR 0042 anticipated
("widening a board's set later is an ADR 0029 amendment", `0042` Decision). That
is a decision for the operator, not made here.

Current gate state: `PA_CAP_DRIVE_BACKEND_HOVERBOARD 1`,
`PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC 0` on artoo-esp32 (`include/config.h:83-84`);
the comment at `include/config.h:169` still says "locked by PCB trace to
hoverboard".

## Firmware facts that bear on it

- Baud is per backend profile, not per board: `hoverboardBegin()` opens UART1 at
  `kHoverboardDriveProfile.baud` on `PIN_DRIVE_RX/TX`
  (`src/drivers/drive_backend_hoverboard.cpp:67-68`). Hoverboard runs 115200
  (`docs/pin_map.md:78`); packet serial runs 2400/9600/19200/38400
  (`sabertooth-syren...md:306`). A Sabertooth backend would open the same pins at
  its own rate.
- GPIO 17 (PCB S1 RX) goes unused with a Sabertooth: packet serial is one-way.
- Boot hazards on GPIO 16: a V1 driver (SyRen 10, Sabertooth 2x25 V1) autobauds on
  the first edge pattern, including host boot noise (`sabertooth-syren...md:329-338`),
  and the floating TX needs a 10k pull-down at the driver's S1
  (`sabertooth-syren...md:416-428`). Both are wiring notes for the build, not pin
  blockers.

## UNKNOWN

| Item | Why it matters | What settles it |
| --- | --- | --- |
| Sabertooth/SyRen S1 input threshold vs a 3.3 V TX | #308's "both are 3.3 V TTL" is not sourced; the spec sheet records no input logic level | DE manual input-level spec, or a scope on GPIO 16 into a powered driver |
| PCB S1 header pinout (signal order, whether it carries 5 V / GND, any series parts) | Decides whether a straight servo lead works and whether the 2x25 V2's 1 A BEC would back-feed | Read the board or the artoo.uk schematic; not in `docs/pin_map.md` |
| Strapping role of GPIO 2 / 12 on this board | Rules them in or out as the e-stop pin | Espressif ESP32 datasheet strapping table, recorded in `docs/pin_map.md` |
| Whether a CH header's power column is 3.3 V or 5 V on artoo-esp32 | The e-stop line only needs signal + GND, but a wrong lead could short | Read the PCB; `docs/pin_map.md` documents the field rails only for firebeetle2 |

## Corroborating sources (added at the coordinator's request)

- **#339 (the drive seam, closed)** already counted this board's spares: "Spares on
  the Artoo PCB | 4 (GPIO 2/4/12/27), only in SBUS modes", and the Sabertooth
  watchdog granularity as 100 ms. It matches answer 3 above. #339 also keeps the
  50 Hz continuity, speed cap, latching estop and failsafe gate in generic code no
  driver reaches, so a Sabertooth backend inherits them.
- **#304 (drive decoupling, closed)** applied ADR 0042 and repeated "artoo-esp32's
  drive set is forced to `{hoverboard}` by its PCB traces, so that board gets no
  drive member". It introduced the **Board Lane** (where a board routes a signal)
  beside the Gate (what it can be wired for). PCB S1 is a drive lane; nothing in
  #304 names a hoverboard-specific part on it.
- **#204 (drive backend defaults, closed)** is the origin of the "exactly one UART
  to hoverboard (S1), with no spare" sentence and names a Sabertooth/Cytron-class
  serial driver as the firebeetle2 candidate. Same argument, same gap: "no spare"
  rules out append, not replace.
- **#504 (Dome Rotation backend seam)** makes the ESC70 one Dome Rotation product
  among several, with SyRen 10 (#309) the planned other. Its glossary note matters
  here: a **SyRen in R/C mode is a Dome ESC** and takes the existing DOME header,
  GPIO 25 (`include/config.h:219`), with no serial at all; a SyRen on packet serial
  is Dome Rotation but not a Dome ESC, and on this board shares PCB S1's TX (answer
  2). So the SyRen has **two** places to connect on artoo-esp32, and the R/C one
  needs no new pin and no shared-wire addressing.
- **`docs/topology.md:72-74`** lists SyRen 10 (Dome Rotation) and Sabertooth 2x25
  (Foot Drive) as Roadmap; `docs/topology.md:82` repeats "Sabertooth is Roadmap".
- **`docs/spec-sheets/hoverboard-hacked-firmware-foot-drive.md:273-275,785-786`**:
  the hoverboard's USART2 is not 5 V tolerant and "an ESP32 is a 3.3 V part so
  either is safe" -- so PCB S1 drives 3.3 V logic today. Whether the Sabertooth's
  S1 input reads 3.3 V as high stays UNKNOWN (table above).
- **`tasks/research-r2d2-sim-2026-09-09-wiring.md:135,247`** (operator's local
  design source): the community sim wires the SyRen 10 on its own UART ("Serial2 @
  9600, address 128, setTimeout(950)") and the Sabertooth 2x25 on another
  ("Serial1 @ 9600, TX1 pin 18 -> S1") -- the Padawan360 pattern of separate lines,
  both at 128 (`sabertooth-syren...md:449-451`). artoo-esp32 cannot copy that: it
  has no second free hardware UART TX. On this board it is one shared line with
  the SyRen moved to 129, or the SyRen in R/C mode on GPIO 25.
