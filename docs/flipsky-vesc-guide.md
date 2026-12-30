# Flipsky Mini V6 MK5 Guide

How to set up and wire two **Flipsky Mini V6 MK5** ESCs as protoR2's Foot
Drive, one per foot, from the first wire to a wheels-up test. FireBeetle 2 only.
It is Supported, not Tested: nobody has run it on a droid yet, so what an ESC
or a motor does here is still to be confirmed. Values marked *untested* are
where to begin, not settled numbers.

The facts and their sources are in the
[Flipsky Mini V6 MK5 spec sheet](spec-sheets/flipsky-vesc-foot-drive.md),
which wins if the two disagree.

**Running it?** A report from a running droid is what moves this product from
Supported to Tested. See [What to report](#what-to-report).

## How it connects

- Pick the Flipsky Mini V6 MK5 as the Foot Drive, then how it is wired: R/C
  PWM, one servo signal per foot, or VESC UART, a serial wire to ESC 1. Over
  VESC UART, ESC 2 hangs off ESC 1 on CAN, a two-wire cable between them. R/C
  PWM is the default. Your choice applies from the next start.
- ESC 1 is the left foot, ESC 2 the right. Swap and reverse the feet with the
  Foot Drive's Settings on Configuration, not by swapping motor wires.
- Every ESC is set up in VESC Tool, one at a time, over its own USB. protoR2
  never changes an ESC's settings (spec sheet 7.3).
- Over VESC UART, protoR2 reads back each ESC's timeout and timeout brake
  current, and warns while the brake current is still 0 A (spec sheet 7.3).
  Over R/C PWM it reads nothing back.

## VESC Tool, step by step

Settings are named by their VESC Tool label, with the firmware name beside it.

1. **Update both ESCs** to the latest stable VESC firmware with VESC Tool,
   before the setup below: an update can reset the ESC's settings.
2. **Motor detection and FOC tuning**, per motor, wheels off the ground, with
   the battery cells set first ([builder notes](#vesc-tool)). Without it the
   ESC cannot run the motor at all (spec sheet 1).
3. **The app**, the input the ESC listens to: [R/C PWM](#rc-pwm) or
   [VESC UART](#vesc-uart).
4. **The [smoothness values](#smooth-driving).**
5. **The [timeout and brake current](#timeout-and-brake-current)**, and **Kill
   Switch Mode** when the
   [Foot Drive kill line](#the-foot-drive-kill-line-optional) is fitted.
6. **Write each configuration, then read it back** from the ESC and check every
   value from steps 3 to 5 before driving. Copy ESC 1 to ESC 2 only as
   [below](#copying-esc-1-to-esc-2).
7. **A wheels-up test.** Wheels off the ground, drive slowly both ways, check
   each foot turns the way the stick says, then press the estop and watch how
   both feet stop. With the Foot Drive kill line fitted, run its
   [reset check](#the-foot-drive-kill-line-optional) too.

### Copying ESC 1 to ESC 2

- It works only if both motors' phase and Hall wires are connected in the same
  order. If they are not, run motor detection on ESC 2 as well.
- Save ESC 1's motor and app configurations to a file and load them into ESC 2.
- After a copy, change only the VESC ID (`controller_id`), and Invert Motor
  Direction (`m_invert_direction`, off by default) if you reverse feet in VESC
  Tool rather than in protoR2. Reverse a foot in one place only, and protoR2's
  Foot Drive Settings are the place this guide uses.

## R/C PWM

- **APP to Use** (`app_to_use`): PPM, VESC Tool's name for a servo signal input.
  The firmware default is UART, which ignores the servo signal. What a shipped
  unit is set to is `UNKNOWN` (spec sheet 13, item 1).
- **Control Type** (`ctrl_type`): Duty Cycle, not Duty Cycle No Reverse. Duty
  is how much of the battery's voltage reaches the motor, as a percentage, and
  protoR2 commands it, forward and reverse. The default is Off (spec sheet 8.2).
- **Pulselength Start / Center / End** (`pulse_start`, `pulse_center`,
  `pulse_end`): 1.0 / 1.5 / 2.0 ms, the defaults. protoR2 sends exactly these:
  1.5 ms is the stop pulse, and 1.0 and 2.0 ms are full reverse and full
  forward. Leave them, or calibrate to them.
- **Safe Start** (`safe_start`): Regular, the default. protoR2 starts each
  foot on the stop pulse, so the ESC sees stop pulses first.
- **Multiple ESCs Over CAN** (`multi_esc`): off on both ESCs, or leave the CAN
  cable out. It is on by default, and then each ESC sends its own duty to every
  ESC it hears on CAN: two ESCs on their own servo signals fight the steering
  (spec sheet 8.2).
- **The signal pin:** which ESC pin takes the servo signal is `UNKNOWN` (spec
  sheet 4.3, 13 item 2).

## VESC UART

- **APP to Use** (`app_to_use`): UART on **both** ESCs, the firmware default.
  An app that reads its own pins sends commands of its own, and the servo
  signal wins over the serial wire (spec sheet 8.3).
- **Baudrate** (`app_uart_baudrate`): 115200, the default, which protoR2 uses.
- **Wiring:** the `TX` pin on ESC 1's COMM connector to the board's Foot Drive
  RX, `RX` to its TX, and `GND` to its ground. Both sides are 3.3 V, so no level
  shifter (spec sheet 4.2, 4.3).
- **CAN** (spec sheet 8.1):
  - Give each ESC its own **VESC ID** (`controller_id`) by hand. If ESC 2's id
    is set in protoR2, it must match.
  - Leave **CAN Baud Rate** (`can_baud_rate`, 500K) and **CAN Mode**
    (`can_mode`, VESC) at their defaults on both.
  - Measure across `CAL` and `CAH`, power off: with a 120 ohm resistor, a
    terminator, at each end of the cable it reads about 60 ohm. Whether the ESC
    has its own terminator is `UNKNOWN`, so measure before fitting one.
- **ESC 2's id in protoR2:** left empty, the droid asks ESC 1 at start which
  ESCs are on its CAN cable, for about 10 s. If it finds none, or more than
  one, it refuses to drive and logs why. If ESC 2 is not found, check its power
  and the CAN cable, then power both ESCs off and on and restart the droid.
  Setting ESC 2's id to its `controller_id` skips the search. With a wrong id
  there, neither foot drives: both stay stopped until ESC 2 answers at that id.
- **Pole pairs.** Over VESC UART the droid turns each ESC's RPM into wheel speed
  with the Foot Drive's pole pairs Setting. Count the motor's poles and enter
  half of them. A wrong value only makes the wheel speed read wrong.
- **Maximum duty.** Set the Foot Drive's Maximum duty Setting to the same
  number as **Maximum Duty Cycle** (`l_max_duty`) in VESC Tool. A speed preset
  then gives close to the same speed as on R/C PWM. Left at 100, the droid
  does not scale its duty. The ESC's own maximum still caps it, so the faster
  presets can all end up at the same top speed.

## Smooth driving

The advice is *untested* (spec sheet 8.1, 8.2).

| VESC Tool label | Firmware name | Default | Advice |
|---|---|---|---|
| Positive / Negative Ramping Time | `ramp_time_pos`, `ramp_time_neg` | 0.4 s / 0.2 s | 0 s / 0 s with Smooth Drive on. About 1.0 s / 0.5 s where nothing else ramps |
| Input Deadband | `hyst` | 15 % | About 3 %: the Slow preset sends at most 20 % |
| Maximum Duty Cycle | `l_max_duty` | 95 % | For example 40 %: it keeps the full input range |
| Multiple ESCs Over CAN | `multi_esc` | on | Off on both ESCs on R/C PWM, or leave the CAN cable out |

protoR2 reads none of these four back, over either connection. Check them in
VESC Tool.

- **Ramps add up.** Keep one: protoR2's Smooth Drive, the radio's or the
  ESC's. With Smooth Drive on, set both ESC ramping times to 0.
- **The ESC's ramp works on R/C PWM only.** Duty sent over VESC UART gets no
  ramp from the ESC.
- **The ramp also slows a stop:** the ESC ramps down to the stop pulse over the
  Negative Ramping Time. See
  [The Foot Drive kill line](#the-foot-drive-kill-line-optional).
- **Deadband.** VESC Tool shows it as a percentage. Stick input inside it
  counts as zero, and the rest is stretched to start from zero: the Slow
  preset's 20 % comes out as about 6 % at the 15 % default, and about 17.5 % at
  3 %.
- **Maximum duty.** On R/C PWM, full input is the maximum duty, so lowering it
  lowers top speed and keeps the whole stick range. Over VESC UART the droid
  sends the duty itself, so set the Foot Drive's Maximum duty Setting to the
  same number: the droid then scales its duty the same way
  ([VESC UART](#vesc-uart)).
- **The match is close, not exact.** On R/C PWM the deadband takes a little
  off. With both set to 40 %, full Turbo gives 24 % duty on both connections
  when the deadband is 0. R/C PWM gives about 23.5 % at 3 % and about 21 % at
  15 %.

## Timeout and brake current

The timeout is how long an ESC waits, after it stops hearing from the droid,
before acting on its own.

- **Timeout** (`timeout_msec`): about 250 ms, *untested*. The default is
  1000 ms.
- **Timeout Brake Current** (`timeout_brake_current`): a modest non-zero value,
  *untested*. At the default 0 A the motors run free and the droid rolls on:
  it coasts (spec sheet 7.1). The amps to start at are `UNKNOWN` (spec sheet
  13, item 3). Too much brake current stops the droid hard when the ESC stops
  hearing from it.
- **The brake fades at standstill.** A droid on a slope still creeps after the
  timeout; it does not hold.

## The Foot Drive kill line (optional)

FireBeetle 2's Foot Drive kill line, to each ESC's ADC2.

- **Recommended when the ESC keeps a ramp of its own, with a Timeout Brake
  Current set.** A stop pulse ramps down; the Foot Drive kill line does not.
  How hard it stops is the Timeout Brake Current: at the default 0 A a kill
  lets the motors coast, which can take longer than the ramp (spec sheet 7.4).
- **On each ESC:** **Kill Switch Mode** (`kill_sw_mode`): ADC2 Low. It is
  Disabled by default. The threshold is 1.65 V.
- **Wire:** one wire from the board's Foot Drive kill line to both ESCs' ADC2,
  COMM pin 2, and a ground between them. The line is high only while driving is
  allowed. Low stops both ESCs, whatever the serial wire or the servo signal
  says.
- **Fit a pull-down,** a resistor from the kill wire to GND near the ESCs.
  10 kohm is *untested*. Without it the wire has no fixed voltage while the
  board restarts or before it starts, and the ESC may not read that as a kill
  (spec sheet 7.4). Check it: with the wire connected, hold the board's reset
  button, and the ESC reports a kill.
- Over VESC UART each foot's kill state shows on the Dashboard. It is on while
  the estop is latched, by design.
- The Foot Drive kill line and battery sense both want GPIO52: you can fit one
  or the other ([pin map](pin_map.md)).

## What to report

- Each ESC's firmware version.
- Every value you set on this page, on both ESCs.
- How the stop felt on estop, with and without the Foot Drive kill line if you
  tried both.

Where to post it is at the foot of this page.

## Builder notes: hub motors on Flipsky VESCs

**Source:** a YouTube video of other builders,
["Drinks and Droids"](https://www.youtube.com/watch?v=4MVSbpHbn5E), on
MrBaddeley's channel, November 2025, with Trevor Zaharichuk, Steve Sloan, Steve
Baudains and Stephane Beaulieu. A time in brackets, such as (13:47), is the
place in that video. Taken from auto-captions, so check the video before
relying on a number.

**This is what those builders found, not a tested rule.** Nothing here has
been run on a protoR2 droid. The builders use other Flipsky ESCs over R/C PWM,
**not the Mini V6 MK5**, so check their numbers against yours. Their Padawan360
and Arduino material is left out on purpose. Hub motors sit inside the wheel.

Lines marked **[protoR2]** are protoR2's own notes, not from the video.

### Aim

Smooth, slow and steady acceleration and steering. Not speed.

### Wiring

- **Two cables per motor:** three phase wires, and five Hall sensor wires (5 V,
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
- **[protoR2]** Which MK5 connector pin takes the servo signal is still
  `UNKNOWN` (spec sheet 13, item 2).

### VESC Tool

1. **Battery power on first.** USB does not connect without it. (1:00:02)
2. **Set the battery cells correctly:** 5 for an 18 V pack, 6 for 24 V. A wrong
   count made detection fail. (1:14:13)
3. **Set motor poles.** Their 4-inch motor has 20. (5:59) **[protoR2]** Our
   Setting is pole *pairs*, so 10.
4. **Turn the motor temperature sensor off.** (1:12:16)
5. **Wheels off the ground, then run detection.** It must report **Hall
   sensors**. "Sensorless" means a wiring fault, and the motor runs jerkily at
   low speed. (1:13:30)
6. **Input: PPM, control type: duty cycle.** It gave the best low-speed control.
   Speed-holding control (PID speed control) was jerky. (1:21:03)
   **[protoR2]** Use this for R/C PWM. For VESC UART the app must be UART.
7. **Save the motor and app configs** and load them into the second ESC. Then
   invert one motor. (1:40:34) **[protoR2]** Only if both motors are wired in
   the same order, and reverse the foot in protoR2's Foot Drive Settings
   instead ([Copying ESC 1 to ESC 2](#copying-esc-1-to-esc-2)).

### Smooth driving: what the builders found

- **Ramp time about 0.5-0.6 s.** Longer makes the droid hard to drive, and it
  keeps moving after the stick is released. (1:23:56)
- **Ramp in one place only.** Ramps in the radio, controller and ESC add up.
  (1:25:49)
- **Cap speed with maximum duty,** which keeps the full stick range. (1:33:42)
- **Turning adds speed to the outer wheel** and feels twitchy. Soften steering
  separately. (31:26)
- **At rest the motors brake lightly.** They do not hold the droid on a slope.
  (1:06:03, 1:30:36)

### Where protoR2 differs from the video

- **Update the firmware.** The video says not to (1:01:07); for protoR2, do
  update it.
- **The pulses stay at 1.0 / 1.5 / 2.0 ms.** Do not copy the false maximum
  pulse the builders set to limit speed. (1:19:28)
- **The "500 ms failsafe" in the video is not the signal timeout.** That is
  `timeout_msec`: 1000 ms by default, with 0 A of brake, so the droid
  **coasts** (spec sheet 7.1,
  [Timeout and brake current](#timeout-and-brake-current)).
- **The ESC's ramp works on PPM input only** (spec sheet 8.1, 8.2).
- **The ramp also delays a stop;** the Foot Drive kill line does not, with a
  Timeout Brake Current set (spec sheet 7.4,
  [above](#the-foot-drive-kill-line-optional)).
- **The deadband defaults to 15 %;** lower it
  ([Smooth driving](#smooth-driving)).

### Do not assume

- 20 poles, wire colours or current draw for a different motor. Check each one.
- That what their ESCs do carries over to the MK5.
- That pushing an unpowered droid is harmless. The builders disagreed on it.
  (55:35-58:26)

---

Test reports are collected on
[this GitHub page](https://github.com/mattiasbrandt/protoR2/issues/554).
