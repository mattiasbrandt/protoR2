# Flipsky Mini V6 MK5 Guide

How to set up and wire two **Flipsky Mini V6 MK5** ESCs as protoR2's Foot
Drive, one per foot, from the first wire to a wheels-up test. It is Supported,
not Tested: built from the VESC firmware source, not yet run on a droid, and
on FireBeetle 2 only. protoR2 recommends VESC **7.00**, the latest stable
release; the ESC is listed with 6.02. Every line here about what an ESC or a
motor itself does is *expected, unverified*, and values marked *untested* are
where to begin, not settled numbers.

The facts and their sources are in the
[Flipsky Mini V6 MK5 spec sheet](spec-sheets/flipsky-vesc-foot-drive.md).

**Test reports** go on the pinned issue
[#554](https://github.com/mattiasbrandt/protoR2/issues/554). A report from a
running droid is what moves this product from Supported to Tested.

## How it connects

- Pick the Flipsky Mini V6 MK5 as the Foot Drive, then how it is wired: R/C
  PWM, one servo pulse per foot, or VESC UART, a serial wire to ESC 1 and a CAN
  cable from ESC 1 to ESC 2. R/C PWM is the default. The droid boots the way
  you pick.
- ESC 1 is the left foot, ESC 2 the right. Swap and reverse the feet with the
  Foot Drive's Settings on Configuration, not by re-crimping motor phases.
- Every ESC is set up in VESC Tool, one at a time, over its own USB. protoR2
  never writes an ESC's configuration (spec sheet 7.3).
- Over VESC UART, protoR2 reads back each ESC's timeout and timeout brake
  current, and warns while the brake current is still 0 A (spec sheet 7.3).
  Over R/C PWM it reads nothing back at all.

## VESC Tool, step by step

Settings are named by their VESC Tool label, with the firmware name beside it.
The labels come from VESC Tool's own 7.00 parameter files.

1. **Update both ESCs to VESC 7.00** first, with the firmware made for that
   exact board. VESC Tool lists only the firmware for the hardware name the
   ESC reports. If it lists more than one, check that the one you pick names
   the hardware the ESC reports: VESC Tool warns that firmware for the wrong
   hardware damages it. When the ESC reports no name, VESC Tool lists them
   all, so do not pick by guess (spec sheet 6.4). Which name a shipped unit
   reports has not been read.
2. **Expect every setting back at its default,** the VESC ID and the CAN baud
   included (spec sheet 7.7). Do every step below after the update.
3. **Motor detection and FOC tuning**, per motor, wheels off the ground, with
   the battery cells set first (builder notes). Without it the ESC cannot run
   the motor at all (spec sheet 1).
4. **The app,** for R/C PWM or VESC UART, below.
5. **The smoothness values**, below.
6. **The timeout and brake current**, and **Kill Switch Mode** when the Foot
   Drive kill line is fitted, both below.
7. **Write each configuration, then read it back** from the ESC and check every
   value from steps 4 to 6 before driving. Copy ESC 1 to ESC 2 only as below.
8. **A wheels-up test.** Wheels off the ground, drive slowly both ways, check
   each foot turns the way the stick says, then press the estop and watch how
   both feet stop. With the Foot Drive kill line fitted, run its reset check
   too (The Foot Drive kill line, below).

### Copying ESC 1 to ESC 2

- It works only if both motors' phase and Hall wires are connected in the same
  order. If they are not, run motor detection on ESC 2 as well.
- Save ESC 1's motor and app configurations to a file and load them into ESC 2.
- After a copy, change only the VESC ID (`controller_id`), and Invert Motor
  Direction (`m_invert_direction`, off by default) if you reverse feet in VESC
  Tool rather than in protoR2. Reverse a foot in one place only, and protoR2's
  Foot Drive Settings are the place this guide uses.

## R/C PWM

- **APP to Use** (`app_to_use`): PPM. The firmware default is UART, which
  ignores the pulse. What a shipped unit is set to is `UNKNOWN` (spec sheet
  13, item 1).
- **Control Type** (`ctrl_type`): Duty Cycle, not Duty Cycle No Reverse.
  protoR2 commands duty, forward and reverse. The default is Off (spec sheet
  8.2).
- **Pulselength Start / Center / End** (`pulse_start`, `pulse_center`,
  `pulse_end`): 1.0 / 1.5 / 2.0 ms, the defaults. protoR2 sends exactly these:
  1.5 ms is stop, 1.0 and 2.0 ms are full reverse and full forward. Leave them,
  or calibrate to them.
- **Safe Start** (`safe_start`): Regular, the default. protoR2 starts each
  foot on the stop pulse, so the ESC sees its idle pulses first.
- **Multiple ESCs Over CAN** (`multi_esc`): off on both ESCs, or leave the CAN
  cable out. It is on by default, and then each ESC sends its own duty to every
  ESC it hears on CAN: two ESCs on their own pulses fight the steering (spec
  sheet 8.2).
- **The signal pin:** which ESC pin takes the pulse is `UNKNOWN` (spec sheet
  4.3, 13 item 2).

## VESC UART

- **APP to Use** (`app_to_use`): UART on **both** ESCs, the firmware default.
  An app that reads its own pins sends setpoints of its own, and PPM wins over
  serial (spec sheet 8.3).
- **Baudrate** (`app_uart_baudrate`): 115200, the default and what protoR2
  opens.
- **Wiring:** ESC 1's COMM `TX` to the board's Foot Drive RX, `RX` to its TX,
  and `GND` to its ground. 3.3 V both ways, no level shifter (spec sheet 4.2,
  4.3).
- **CAN** (spec sheet 8.1):
  - Give each ESC its own **VESC ID** (`controller_id`) by hand, so both are
    known. The default derives one from the chip, and an update from 6.02
    puts it back to that (spec sheet 7.7): set it again after the update, and
    match ESC 2's id in protoR2 if you set one there.
  - Leave **CAN Baud Rate** (`can_baud_rate`, 500K) and **CAN Mode**
    (`can_mode`, VESC) at their defaults on both.
  - Measure across `CAL` and `CAH` with the power off: a bus terminated at both
    ends reads about 60 ohm. Whether the ESC carries its own terminator is
    `UNKNOWN`, so measure before fitting one.
- **ESC 2's id in protoR2:** left empty, the droid asks ESC 1 for the ESCs on
  its CAN bus at start, for about 10 s. None found, or more than one, and it
  refuses to drive and logs why. If ESC 2 is not found, check its power and the
  CAN cable, then power both ESCs off and on and restart the droid. Setting
  ESC 2's id to its `controller_id` skips the search. A wrong id there drives
  neither foot: both stay stopped until ESC 2 answers at that id.
- **Pole pairs.** Over VESC UART the droid turns each ESC's RPM into wheel speed
  with the Foot Drive's pole pairs Setting. Count the motor's poles and enter
  half of them. Wrong, and wheel speed reads wrong; nothing else changes.

## Smooth driving

Read at VESC `release_7_00` (spec sheet 8.1, 8.2). The advice is *untested*.

| VESC Tool label | Firmware name | Default | Advice |
|---|---|---|---|
| Positive / Negative Ramping Time | `ramp_time_pos`, `ramp_time_neg` | 0.4 s / 0.2 s | One ramp only. About 1.0 s / 0.5 s where nothing else ramps |
| Input Deadband | `hyst` | 15 % | About 3 %: the Slow preset sends at most 20 % |
| Maximum Duty Cycle | `l_max_duty` | 95 % | For example 40 %: it keeps the full input range |
| Multiple ESCs Over CAN | `multi_esc` | on | Off on both ESCs on R/C PWM, or leave the CAN cable out |

protoR2 reads none of these four back, over either connection. Check them in
VESC Tool.

- **Ramps add up.** A ramp in the radio and one in the ESC stack. Keep one.
- **The ESC's ramp works on R/C PWM only.** Duty sent over VESC UART gets no
  ramp from the ESC.
- **The ramp also slows a stop.** The droid stops a foot on R/C PWM with the
  stop pulse, and the ESC ramps down to it over the negative ramping time. Fit
  the Foot Drive kill line when the ESC keeps a ramp of its own, with a Timeout
  Brake Current set (spec sheet 7.4, below).
- **Deadband.** VESC Tool shows it as a percentage. Input inside it is zero,
  and the rest is stretched to start from zero: the Slow preset's 20 % comes
  out as about 6 % at the 15 % default, and about 17.5 % at 3 %.
- **Maximum duty.** On R/C PWM, full input is the maximum duty, so lowering it
  lowers top speed and keeps the whole stick range. Over VESC UART the droid
  sends the duty itself, and the maximum duty only caps it.

## Timeout and brake current

- **Timeout** (`timeout_msec`): about 250 ms, *untested*. The default is
  1000 ms.
- **Timeout Brake Current** (`timeout_brake_current`): a modest non-zero value,
  *untested*. The default 0 A releases the motor, so a starved ESC coasts (spec
  sheet 7.1). The amps to start at are `UNKNOWN` (spec sheet 13, item 3). Too
  much, and a dropped link stops the droid hard.
- **The brake fades at standstill.** A timed-out droid on a slope still creeps;
  it does not hold.

## The Foot Drive kill line (optional)

FireBeetle 2's Foot Drive kill line, to each ESC's ADC2.

- **Recommended when the ESC keeps a ramp of its own, with a Timeout Brake
  Current set.** A stop sent as the stop pulse ramps down; the Foot Drive kill
  line does not, once a brake current is set. At the default 0 A a kill lets the motors
  coast, which can take longer than the ramp (spec sheet 7.4).
- **On each ESC:** **Kill Switch Mode** (`kill_sw_mode`): ADC2 Low. It is
  Disabled by default. The threshold is 1.65 V.
- **Wire:** one wire from the board's Foot Drive kill line to both ESCs' ADC2,
  COMM pin 2, and a ground between them. The line is high only while driving is
  allowed; low stops both ESCs whatever the serial link or the pulse says.
- **How hard it stops** is the Timeout Brake Current. At 0 A a kill releases the
  motors rather than braking them (spec sheet 7.4).
- **Fit a pull-down** from the kill wire to GND near the ESCs. 10 kohm is
  *untested*. Without it the wire floats while the board resets or before it
  starts, and a floating ADC2 may not read as a kill (spec sheet 7.4). Check it:
  wire connected, board held in reset, the ESC reports a kill.
- Over VESC UART each foot's kill state shows on the Dashboard. It is on while
  the estop is latched, by design.
- The Foot Drive kill line and battery sense both want GPIO52: a build has one
  or the other ([pin map](pin_map.md)).

## What to report on #554

- Each ESC's firmware version.
- Every value you set on this page, on both ESCs.
- How the stop felt on estop, with and without the Foot Drive kill line if you
  tried both.

## Builder notes: hub motors on Flipsky VESCs

**This is builder experience, not protocol truth.** The spec sheet wins on any
conflict. Nothing here has been run on a protoR2 droid.

**Source:** ["Drinks and Droids" tech talk](https://www.youtube.com/watch?v=4MVSbpHbn5E),
MrBaddeley's channel, November 2025, with Trevor Zaharichuk, Steve Sloan, Steve
Baudains and Stephane Beaulieu. Taken from auto-captions, so check the
timestamp before relying on a number. They use Flipsky 4.20 and 6.7 ESCs over
R/C PWM, **not the Mini V6 MK5**. Their Padawan360 and Arduino material is left
out on purpose.

Lines marked **[protoR2]** come from the spec sheet or the VESC source, not from
the talk.

### Aim

Smooth, slow and steady acceleration and steering. Not speed.

### Wiring

- **Two cables per motor:** three phase wires, and five Hall wires (5 V,
  ground, three signals). No temperature wire. (3:50, 12:46)
- **Hall 5 V and ground must be right.** The three signals can go in any order,
  because detection sorts them out. Orange to blue is normal. (13:47)
- **Phase wires can go in any order.** Wire both feet the same way and label
  them. Rerun detection if the order changes. (46:05)
- **Phase wires are thin,** about 18-20 AWG. Builders saw about 5-6 A at most.
  (39:41, 40:32)
- **ESC in the body or in the foot:** both work. (38:02)
- **Take 5 V from one ESC only.** Never join the 5 V outputs of two ESCs. Both
  need a shared ground. (47:35)
- **Fuse it:** about 10 A per ESC, or 30 A at the battery. 20 A per ESC was also
  suggested. (49:30-52:54)
- **Battery:** 18 V tool packs and 24 V work. 12 V does not. (43:14)
  **[protoR2]** The MK5 needs at least 14 V (spec sheet 4.1).
- **[protoR2]** Which MK5 connector pin takes the R/C pulse is still `UNKNOWN`
  (spec sheet 13, item 2).

### VESC Tool

1. **Battery power on first.** USB does not connect without it. (1:00:02)
2. **Set the battery cells correctly:** 5 for an 18 V pack, 6 for 24 V. A wrong
   count made detection fail. (1:14:13)
3. **Set motor poles.** Their 4-inch motor has 20. (5:59) **[protoR2]** Our
   Setting is pole *pairs*, so 10.
4. **Turn the motor temperature sensor off.** (1:12:16)
5. **Wheels off the ground, then run detection.** It must report **Hall
   sensors**. "Sensorless" means a wiring fault and bad cogging at low speed.
   (1:13:30)
6. **Input: PPM, control type: duty cycle.** It gave the best low-speed control.
   PID speed control was jerky. (1:21:03) **[protoR2]** Use this for R/C PWM.
   For VESC UART the app must be UART.
7. **Save the motor and app configs** and load them into the second ESC. Then
   invert one motor. (1:40:34) **[protoR2]** Only if both motors are wired in
   the same order, and reverse the foot in protoR2's Foot Drive Settings
   instead (Copying ESC 1 to ESC 2, above).

### Smooth driving, from the talk

- **Ramp time about 0.5-0.6 s.** Longer makes the droid hard to drive, and it
  keeps moving after the stick is released. (1:23:56)
- **Ramp in one place only.** Ramps in the radio, controller and ESC add up.
  (1:25:49)
- **Cap speed with maximum duty,** which keeps the full stick range. (1:33:42)
- **Turning adds speed to the outer wheel** and feels twitchy. Soften steering
  separately. (31:26)
- **At rest the motors brake lightly.** They do not hold the droid on a slope.
  (1:06:03, 1:30:36)

### Where protoR2 differs from the talk

- **We update the firmware.** The talk advises against it (1:01:07), for the
  4.20 and 6.7 ESCs they run. For the MK5 protoR2 recommends VESC 7.00 (VESC
  Tool, step by step, above).
- **Pulses stay at 1.0 / 1.5 / 2.0 ms.** Do not copy the false maximum pulse
  used to limit speed. (1:19:28)
- **The "500 ms failsafe" in the talk is not the signal timeout.** That is
  `timeout_msec`: 1000 ms by default, with 0 A of brake, so the droid
  **coasts** (spec sheet 7.1).
- **The ESC's ramp works on PPM input only.** Duty sent over VESC UART gets no
  such ramp (spec sheet 8.1, 8.2).
- **The ramp also delays a stop** sent as a neutral pulse. The Foot Drive kill
  line is not delayed, with a Timeout Brake Current set (spec sheet 7.4).
- **PPM deadband defaults to 15 %.** The Slow preset sends at most 20 %, so
  lower it. 3 % is an untested starting point.

### Do not assume

- 20 poles, wire colours or current draw for a different motor. Check each one.
- That 4.20 or 6.7 behaviour carries over to the MK5.
- That pushing an unpowered droid is harmless. The builders disagreed on it.
  (55:35-58:26)
