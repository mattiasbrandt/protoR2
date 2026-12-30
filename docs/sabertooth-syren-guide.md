# Sabertooth and SyRen Guide

How to set up and wire a **Sabertooth 2x32** (or a 2x25 V2) on the feet and a
**SyRen 10** on the dome for protoR2. Both are Supported, not Tested: nobody has
run them on a droid yet, so what the controllers themselves do is still to be
confirmed. The facts and their sources are in the
[Sabertooth and SyRen spec sheet](spec-sheets/sabertooth-syren-packet-serial.md),
which wins if the two disagree.

## How they connect

- Pick the SyRen 10 in Configuration, then how it is wired: on the dome pin, or
  sharing the Sabertooth's serial wire. Sharing is offered only with a
  Sabertooth as the Foot Drive. Your choice applies from the droid's next start.
- Shared, both listen in packet serial: short commands on one serial wire, each
  addressed to one controller. Nothing comes back; a fault shows only on the
  controller's own LED.
- A SyRen sharing the wire needs the Foot Drive on and set to the Sabertooth;
  with it off, the dome stays still.
- Move the Foot Drive off the Sabertooth and a sharing SyRen moves to the dome
  pin. Rewire it there and set its switches for that.

## DIP switches

- Set each controller's switches from its card on the Wiring page. The Artoo
  PCB's image has no wiring cards: there, use the spec sheet's Sections 4.5
  (2x32), and 4.4 and 5 (SyRen).
- A 2x25 V2 has no card of its own, on either board: set it from the spec
  sheet's Sections 4.4 and 5. The 2x32 card's switches mean other things on a
  2x25, DIP 3 above all.
- Do not copy the switch settings ShadowMD and SHADOW give, *"1 and 2 Down, All
  Others Up"*: on a 2x25 they turn off the lithium low-battery cutoff. A 2x32's
  switches differ again (spec sheet 4.5), so they are wrong there too.

## Addresses

- The feet are 128 and the dome 129, the hobby's convention.
- On a 2x32, DIP 5 ON is 128; on a 2x25, DIP 4, 5 and 6 up is 128; on a SyRen,
  DIP 4 down is 129.

## The Sabertooth 2x32 in DEScribe

DEScribe is Dimension Engineering's PC tool for the 2x32, over USB.

- **Serial Timeout**, how long the 2x32 waits for the droid before stopping the
  motors: a time, never Infinity. *"A setting of Infinity means the motors will
  run at the last commanded speed forever"*. The droid also re-sends a timeout
  once a second; whether a 2x32 takes it is unproven.
- **Baud:** leave 9600, the factory default, or set the droid to match. The
  droid offers 9600, 19200, 38400 and 115200. Never 2400, too slow for the
  droid's 50 updates a second.
- **With a SyRen on the serial wire,** use 38400 or slower: a SyRen cannot hear
  115200, and the droid refuses it then.
- **If the droid already stored 115200** with a sharing SyRen, it starts the
  SyRen on the dome pin and logs why. Either rewire the SyRen to the dome pin in
  R/C mode and choose the dome pin in Configuration, or set the Sabertooth and
  the droid to 38400 or slower.
- The droid never changes the controller's baud: change it in DEScribe, then
  match it on the droid.
- Set the battery type to the battery you run. DIP 3 OFF protects it from
  running flat.
- On a power supply, set DIP 3 ON and at least one power output as a voltage
  clamp (2x32 manual, p. 12, "Power Supply").

## Power and start-up

- Power the SyRen together with the Body Controller. A SyRen 10 or a 2x25 V1
  sets its serial speed once, from a special byte the droid sends as it starts,
  so a SyRen powered up on its own ignores the droid until the droid restarts.
- The board's serial output can flicker while it starts, and the controller can
  mistake that for the special byte. It then ignores the droid until you power
  it off and on.
- Fit a 10k resistor from S1, the serial input, to 0V, the controller's ground.
  Printed Droid, ShadowMD and Padawan360 all give it, for a dome that moves by
  itself after power-up: treat it as required.
- The SyRen hears the feet's commands and the dome's stops before that special
  byte. Unproven that it still picks the right speed: after a
  cold power-up, check that the dome turns.
- Never power the board from the SyRen's 5V terminal. It gives 100 mA, and only
  10 mA above 12.6 V.

## Smooth driving

- A 2x25 V2 can keep a ramp of its own, set by one of its serial commands
  (command 16). It is stored in the controller, so it outlasts a restart, and
  it works in every mode.
- protoR2 never sets it. A ramp left there by other software still adds to
  protoR2's Smooth Drive, so the droid eases off more slowly than you set.
- The factory ramp is a quarter of a second from full forward to full reverse
  (command 16 at 1; [spec sheet 6.3](spec-sheets/sabertooth-syren-packet-serial.md#63-commands)).
  No value is documented to turn it off.
- If the droid eases off more slowly than you set, a longer ramp is stored in
  the controller: use the software that set it to send command 16 with 1, the
  factory value, or 10, the shortest documented ramp. If you do not know what
  set it, any software that can send Sabertooth packet serial commands can
  set it back.

## Stopping

- For a hard dome stop on either board, wire the SyRen in R/C mode to the dome
  pin (DOME on the Artoo PCB, GPIO 48 on FireBeetle 2;
  [No Sabertooth?](#no-sabertooth)). The [stop wire](#the-optional-stop-wire)
  is for controllers on the serial wire.
- Whether a timeout brakes the motors or lets them run free is unknown (spec
  sheet [Open Item 3](spec-sheets/sabertooth-syren-packet-serial.md#12-open-items)).
  It matters on a slope.
- The SyRen 10 documents no serial timeout, and the droid sets none: the dome
  relies on the droid's stop.
- After a restart the droid stops a turning dome as soon as its drive software
  (the part driving feet and dome) runs, not 2 s later.
- With the dome or the Foot Drive switched off, the droid still sends the SyRen
  stops, so a restart mid-turn stops the dome.
- If the drive software freezes, on either board, a packet-serial SyRen keeps
  the dome turning at its last speed until the watchdog restarts the frozen Body
  Controller, a few seconds later. The feet stop on the Sabertooth's own
  timeout.

### The optional stop wire

FireBeetle 2 only. It carries the board's Foot Drive kill line to each
controller's stop input, separate from the serial wire.

- Run it to a 2x25's S2, or a 2x32's A1 and A2 (DIP 6 OFF), and the SyRen's S2.
  While it is low, at 0V, the controller stops, even when no command reaches it.
- One stop for both: with the SyRen's S2 on it, any drive stop also stops the
  dome. That covers start-up until driving is allowed, the Latching Estop, a
  lost radio, and any other drive failsafe.
- With the SyRen as the dome on the Sabertooth's wire, a lost radio also stops
  the dome, as the estop does, with or without the stop wire. The droid then
  forgets where the dome points: turn it to the front and tell the droid again
  before sending it home.
- A web drive timeout is the exception. With the SyRen chosen as the dome on the
  Sabertooth's wire, it stops the feet by command and leaves the stop wire
  alone, so the dome can still turn after the browser stops driving. The droid
  cannot tell whether the SyRen's S2 is on the stop wire; choosing the SyRen
  decides it.
- If the drive software freezes, the stop wire stays as it was until the
  watchdog restarts the board. An estop or a lost radio still takes it low.
- Fit a pull-down, a resistor from the stop wire to 0V, at the controllers' end,
  so they stay stopped whenever the board is not running yet: while it starts,
  restarts or is held in reset ([pin map](pin_map.md)).
  A 2x25 or SyRen holds S2 high inside, and the pull-down must outweigh that.
  Unproven: hold the board's reset button and check that the controller stops.
- The manuals say neither how strongly S2 is held high nor to what voltage. At
  5 V, some reaches a board pin that takes only 3.3 V; whether that is safe is
  unproven (spec sheet
  [Open Item 9](spec-sheets/sabertooth-syren-packet-serial.md#12-open-items)).
- A 2x32's manual ties A1 and A2 to 5 V for its motors to run. The stop wire
  takes the place of that 5 V: never both.
- Whether a 2x32 runs on the board's 3.3 V is unproven: with the wheels off the
  ground, check that the feet run with the stop wire high.
- A 2x32's S2 is its own serial output. Never tie it to the stop wire or to a
  SyRen's S2.

## No Sabertooth?

- Pick the SyRen 10 on the dome pin, set it to R/C mode (DIP 1 down, 2 up) and
  wire it to the dome pin. The droid then turns it as a Dome ESC, calibrated
  like the ISDT ESC70, with any Foot Drive.
- R/C mode is untried on this project's hardware, and in R/C mode the SyRen's
  S2 is not a stop input.
