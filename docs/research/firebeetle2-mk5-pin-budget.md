# firebeetle2 pin and peripheral budget for the Flipsky Mini V6 MK5

Research for #537 (map #531). Date 2026-12-05. **Candidates and conflicts only:
nothing here chooses a pin.** The decisions belong to #533 (kill switch), #535
(second ESC: CAN forwarding or TWAI) and the map's slicing.

Sources read this session, all in-repo unless stated:

- `include/config.h` (firebeetle2 block, lines 216-358; UART guards 365-411)
- `include/firebeetle_required_pins.inc` (the 20-pin production inventory)
- `docs/pin_map.md` ("FireBeetle 2: GPIO Assignment Summary", "GPIO Budget and Exposed Pin Constraints")
- `docs/spec-sheets/firebeetle2-esp32-p4-spec-sheet.md` ("GPIO Suitability", "Exposed GPIO table", "UART Lane Plan", "Peripheral Remapping Cheat Sheet")
- `docs/spec-sheets/flipsky-vesc-foot-drive.md` (7.4 kill switch, 8.1 VESC UART, 8.2 R/C PPM)
- `include/drive_backend.h`, `docs/adr/0029-board-capability-gates.md` (amendment 2026-08-26)
- `src/drivers/ledc_pwm.cpp`, `include/ledc_pwm.h`, `bench/p4_rt_bench.cpp`
- ESP-IDF `soc_caps.h` and `gpio_sig_map.h` for esp32p4 in the installed
  `framework-arduinoespressif32-libs` (the `esp32p4` and `esp32p4_es` copies agree on every LEDC and TWAI line)

## Summary

| Need | Free today without moving anything | Candidates if something moves | Main conflict |
|---|---|---|---|
| Two PWM outputs (R/C PPM) | GPIO pins: only GPIO52. LEDC: channels 6 and 7, and timers 1-3 | GPIO20/21, freed when the MK5 replaces the hoverboard | GPIO52 alone is one pin, not two; LDO caution |
| VESC UART | UART4 controller is unclaimed | Not needed: the MK5 replaces the hoverboard and takes UART1 on GPIO20/21 | A second UART (one per ESC) needs a pin pair that does not exist free |
| TWAI pair | Controller: yes (3 on the P4). Pin pair: **none** (one free GPIO) | GPIO20/21 if TWAI replaces the UART; GPIO30/31 or 32/33 in SBUS modes | Displaces RC CH3-CH6 in Standard PWM mode, or the drive UART |
| Kill switch (1-2 GPIO) | GPIO52 | GPIO30-33 in SBUS modes; shared single line for both ESCs | GPIO52 is also the ADC battery fallback and the bench harness's pin |
| Backend replaced | `hoverboard` (the only firebeetle2 backend) | - | ADR 0029: replace, never append |

## 1. The GPIO budget as it stands

The DFR1237 exposes 24 GPIO: 4, 5, 7, 8, 20-23, 28-38, 48-52 (pin_map.md,
"GPIO Budget"). `kFirebeetleRoutedPins` in `config.h` lists 21 of them (it
leaves out 35, 37, 38). The production inventory claims 20:

| GPIO | Use |
|---|---|
| 4, 5, 51 | ARM3/ARM4/ARM5 servo outputs (LED-strip capable) |
| 49, 50 | ARM1/ARM2 servo outputs |
| 48 | Dome rotation ESC (LEDC) |
| 7, 8 | I2C SDA/SCL |
| 20, 21 | UART1 drive backend TX/RX (hoverboard) |
| 22, 23 | UART2 dome link TX/RX |
| 28, 29 | SBUS1/SBUS2 (RC CH1/CH2) |
| 30, 31, 32, 33 | RC CH3-CH6 |
| 34, 36 | UART3 audio TX/RX |

Remaining: 35 (boot strap, BOOT button: avoid), 37/38 (UART0 console: keep),
and **GPIO52, the sole free GPIO** (P2, ADC2_CHANNEL3, `VDD_IO_6` LDO caution).
pin_map.md's own warning: *"Reassignment permutes, it does not create."*

Any new production pin must also be added to `firebeetle_required_pins.inc`,
whose static_asserts require it to be in `kFirebeetleRoutedPins` and unique.
GPIO52 passes both; 35/37/38 fail routing.

## 2. Which backend each MK5 protocol replaces (ADR 0029)

firebeetle2 sets `PA_CAP_DRIVE_BACKEND_HOVERBOARD 1` (`config.h:79`), and
`drive_backend.h` has exactly one profile, hoverboard (`#error` otherwise). There
is no Sabertooth or other backend in the tree (`src/drivers/` holds only
`drive_backend_hoverboard.cpp`).

ADR 0029 (amended 2026-08-26): a board's drive set is mutually exclusive options
with one default; *"replace, never append"*, no two backends driving output in
one image.

- **MK5 R/C PPM replaces `hoverboard`.** It no longer needs UART1, so GPIO20/21
  and the UART1 controller become free.
- **MK5 VESC UART replaces `hoverboard`.** It takes `UART_PORT_DRIVE` (UART1) on
  GPIO20/21 as they are. No new controller and no new pins for the first ESC.

Either way the freed resource is the hoverboard's: GPIO20/21 and UART1.

## 3. Two PWM outputs (R/C PPM)

**LEDC.** ESP32-P4 has `SOC_LEDC_CHANNEL_NUM 8`, `SOC_LEDC_TIMER_NUM 4`,
`SOC_LEDC_TIMER_BIT_WIDTH 20` (`soc_caps.h:409-411`). The firmware uses
channels 0-5 (`LedcChannel`, `LEDC_CH_MAX = 6`, `ledc_pwm.h:89-96`), all on
**timer 0, low-speed mode, 50 Hz, 16-bit** (`ledc_pwm.cpp:28-30`).

- Free: **channels 6 and 7**; **timers 1, 2, 3**.
- A 50 Hz servo pulse matches timer 0, so the two foot channels could share it
  or take their own timer. Not chosen here.
- Cost in code: `LedcChannel`/`LEDC_CH_MAX`, `kChannelGpio[]` and the per-channel
  min/max tables in `ledc_pwm.h` grow by two. The dome ESC channel (`LEDC_CH_DOME`)
  is the existing precedent for an RC ESC on LEDC: it starts at neutral, not at
  duty 0 (`ledc_pwm.cpp` init comment).

**GPIO candidates.**

| Pair | Status | Notes |
|---|---|---|
| GPIO20 + GPIO21 | Free only after the hoverboard is replaced | P2, clean digital. Both are ADC1 (CH4/CH5), the only ADC1 the board reaches (spec sheet, "ADC1 is nearly exhausted") - unchanged from today, the UART already spends them |
| GPIO52 + one other | GPIO52 free today; no second free pin | LDO caution (`VDD_IO_6`, unmeasured under load, pin_map "Known Issue") |
| GPIO30-33 (any two) | In use as RC CH3-CH6 | Idle in Single/Dual SBUS, used in Standard PWM receiver mode (`rcInputMode`, pin_map "RC Receiver Wiring Modes") |

## 4. UART4

- Controller: the P4 has five HP UARTs (`SOC_UART_HP_NUM 5`). `config.h:234-238`:
  UART0 console, UART1 drive, UART2 dome, UART3 audio, **UART4 "unclaimed by the
  firmware (borrowed by bench/p4_rt_bench.cpp)"**. `UART_PORT_MAX = 4` on the P4,
  so a lane on UART4 passes the existing static_asserts.
- `bench/p4_rt_bench.cpp:78-81` uses `UART_NUM_4` with TX on GPIO52 and RX on
  GPIO51, in its own env (`firebeetle2_p4_rt_bench`), not the shipping image. It
  static_asserts that UART4 is none of the firmware's ports, so claiming UART4
  for a drive lane breaks that harness's build until it moves.
- **Pins: none free as a pair.** The spec sheet's recommended UART4 pins (GPIO31
  + 28/29/30) are all SBUS/RC today.
- **Needed at all?** Only if the design runs one UART per ESC (#310's "two
  UARTs" option). The first ESC sits on UART1 once the hoverboard is replaced
  (section 2). With `COMM_FORWARD_CAN` (#535 option 1) the second ESC needs no
  host UART.

## 5. TWAI (CAN)

- Silicon: `SOC_TWAI_SUPPORTED 1`, `SOC_TWAI_CONTROLLER_NUM 3`
  (`soc_caps.h:39, 679`). TWAI0/1/2 TX and RX are GPIO-matrix signals
  (`gpio_sig_map.h:162-171`, `TWAIn_TX_PAD_OUT_IDX` / `TWAIn_RX_PAD_IN_IDX`), so
  any exposed GPIO can carry them. The spec sheet agrees ("TWAI/CAN | Yes, with
  external transceiver | Needs an RX/TX GPIO pair").
- No TWAI code exists in `src/` or `include/` today.
- **Free pair today: none.** GPIO52 is the only free GPIO.

Candidate pairs, each with what it displaces:

| Pair | Displaces | Notes |
|---|---|---|
| GPIO20 + GPIO21 | The drive UART | Only if TWAI addresses **both** ESCs and no host UART is used (the VESC UART protocol over CAN instead of serial). After the hoverboard is replaced these pins are the drive's |
| GPIO30 + GPIO31 | RC CH3 + CH4 | Usable in SBUS modes only; Standard PWM receiver mode needs them |
| GPIO32 + GPIO33 | RC CH5 + CH6 | Same as above; also the I3C pair, unused by protoR2 |
| GPIO52 + GPIO51 | ARM5 servo / LED strip output | Both LDO caution; removes a Servo Output |

A 3.3 V transceiver is required either way (spec sheet cheat sheet; MK5 CAN
header is `CAL`, `CAH`, `5V`, flipsky sheet "Other headers").

## 6. Kill switch (1-2 GPIO)

From the flipsky sheet 7.4: `KILL_SW_MODE` watches one ESC-side input (PPM pin
PB6, ADC2, ADC3, SWDIO or SWCLK, low or high), costs one GPIO per ESC or one
shared line, and works in PPM and UART mode alike.

| Candidate | Notes |
|---|---|
| GPIO52 | The sole free GPIO. LDO caution. pin_map names it the reserved ADC fallback for battery sense; `p4_rt_bench` drives it as UART4 TX |
| One shared line to both ESCs | Halves the cost to one GPIO; wiring and fault-isolation tradeoff is #533's |
| GPIO30-33 | SBUS modes only (see section 3) |
| GPIO20 or 21 | Only in a topology where neither UART nor PPM uses them (none of the sections above leaves one spare) |

ESC-side conflict: in **R/C PPM** mode the PPM pin is the command input, so
`KILL_SW_MODE_PPM_*` cannot be a separate kill line; ADC2/ADC3/SWDIO/SWCLK can.
In **VESC UART** mode the PPM pin is idle and can carry the kill line. Which ESC
connector pin exposes PB6 is `UNKNOWN` (flipsky sheet line 188).

## 7. Conflicts in one list

1. **One free GPIO.** Any MK5 shape that needs more than the hoverboard's
   GPIO20/21 plus GPIO52 must displace something.
2. **GPIO48-52 LDO caution** (Espressif variant header; unmeasured under load).
   GPIO52 is the only free pin and sits there.
3. **GPIO52 is already spoken for twice outside production:** battery-sense ADC
   fallback (pin_map) and `p4_rt_bench` UART4 TX.
4. **RC CH3-CH6 (GPIO30-33)** are free only while `rcInputMode` is an SBUS mode.
   Taking them makes Standard PWM receiver mode unavailable on that droid.
5. **UART4** is free as a controller but has no free pin pair, and claiming it
   breaks `p4_rt_bench`'s static_assert.
6. **TWAI on GPIO20/21** means no host UART to either ESC.
7. **ADC1**: GPIO20/21 are two of the four reachable ADC1 channels; any use of
   them, drive included, keeps them off analog.
8. **LEDC enum is fixed at 6**: two foot channels grow `LedcChannel` and its
   tables; channels and timers themselves are not scarce.
9. **Do not use** GPIO35 (boot strap), 37/38 (console), and do not burn
   `EFUSE_JTAG_SEL_ENABLE` / `EFUSE_UART_PRINT_CONTROL` (would make 34/36 live
   straps under audio).

## Not verified

- Nothing was run on a board. LEDC and TWAI counts come from the installed
  ESP-IDF headers, not from a build.
- Whether the Arduino core's LEDC wrapper (if used instead of the raw driver)
  reserves any channel is not checked; `ledc_pwm.cpp` uses `driver/ledc.h`
  directly.
