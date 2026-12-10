# Sabertooth and SyRen Guide

How to set up and wire a **Sabertooth 2x32** (or a 2x25 V2) on the feet and a
**SyRen 10** on the dome for protoR2. Both are Supported, not Tested: built from
Dimension Engineering's manuals, not yet run on a droid. Every line here about
what a Sabertooth or a SyRen itself does is *expected, unverified*.

The facts and their sources are in the
[Sabertooth and SyRen spec sheet](spec-sheets/sabertooth-syren-packet-serial.md).

## How they connect

- Pick the SyRen 10 in Configuration, then how it is wired: on the dome pin, or
  sharing the Sabertooth's wire. Sharing is offered only with a Sabertooth as
  the Foot Drive. The droid boots the way you pick (#607).
- Shared, both listen on one wire from the board, in packet serial. The board
  only sends, so nothing comes back: a fault shows on the controller's own LED.
- The Sabertooth is the Foot Drive. A SyRen sharing its wire needs the Foot
  Drive switched on and set to the Sabertooth; with the Foot Drive off, the
  dome stays still.
- Move the Foot Drive off the Sabertooth and a sharing SyRen moves to the dome
  pin. Rewire it there and set its switches for that.

## DIP switches

- Set each controller's switches from its card on the Wiring page. The Artoo
  PCB's image carries no wiring cards, so there use the spec sheet's Sections
  4.5 (2x32), and 4.4 and 5 (SyRen).
- A 2x25 V2 has no card of its own, on either board: set it from the spec
  sheet's Sections 4.4 and 5. The 2x32 card's switches mean other things on a
  2x25, DIP 3 above all.
- Do not copy the recipe found across ShadowMD and SHADOW, *"1 and 2 Down, All
  Others Up"*: it turns lithium protection off. A 2x32's switches differ again
  (spec sheet 4.5), so a 2x25 recipe is wrong there too.

## Addresses

- The feet are 128 and the dome 129, the hobby's convention.
- On a 2x32, DIP 5 ON is 128; on a 2x25, DIP 4, 5 and 6 up is 128; on a SyRen,
  DIP 4 down is 129.

## The Sabertooth 2x32 in DEScribe

DEScribe is Dimension Engineering's PC tool for the 2x32, over USB.

- Set the Serial Timeout to a time, never Infinity: *"A setting of Infinity
  means the motors will run at the last commanded speed forever"*. The droid
  also re-sends a timeout once a second; whether a 2x32 takes it is expected,
  unverified.
- Leave the baud at 9600, the factory default, or set the droid to match. The
  droid's baud setting offers 9600, 19200, 38400 and 115200, never 2400, which
  cannot keep up with the droid's 50 updates a second. With a SyRen on the
  wire, use 38400 or slower: a SyRen cannot hear 115200, and the droid
  refuses that pair. A droid that already stored it at 115200 starts the SyRen
  on the dome pin instead, and the log says why: rewire the SyRen to the dome
  pin in R/C mode and choose "On the dome pin" in Configuration, or set the
  Sabertooth and the droid to 38400 or slower.
- The droid never changes the controller's own baud. Change it in DEScribe,
  then set the same rate on the droid.
- Set the battery type to the battery you run. DIP 3 OFF protects it from
  running flat.
- On a power supply, set DIP 3 ON and set at least one power output as a
  voltage clamp. The 2x32 manual asks for it (p. 12, "Power Supply").

## Power and start-up

- Power the SyRen together with the Body Controller. A SyRen powered up on its own
  stays deaf until the droid restarts, because it learns the wire's speed once,
  at start.
- A TX line that toggles at power-up can set a controller that learns the
  wire's speed at start (the SyRen 10, a 2x25 V1) to the wrong speed until it is
  power-cycled.
- Fit a 10k resistor from S1 to 0V. Printed Droid, ShadowMD and Padawan360 all
  give it for a dome that moves by itself after power-up; treat it as required
  wiring.
- The feet's packets and the dome's stops reach the SyRen before its wake byte,
  the byte it learns the wire's speed from. That it still learns the speed after
  a cold power-up is *expected, unverified*.
- Never power the board from the SyRen's 5V terminal. It gives 100 mA, and only
  10 mA above 12.6 V.

## Stopping

- Whether a controller coasts or brakes when its timeout stops it is unknown
  (#563). It matters on a slope.
- The SyRen 10 documents no serial timeout, and the droid arms none. The dome
  relies on the droid sending it a stop.
- A restart stops a turning dome as soon as the drive task runs, not 2 s later.
- With the dome or the Foot Drive switched off, the droid keeps sending the
  SyRen stops, so a restart in the middle of a dome turn still stops the dome.
- On either board, if the drive task freezes, a packet-serial SyRen keeps the
  dome turning at its last speed until the watchdog restarts the Body Controller, a
  few seconds. The feet stop on the Sabertooth's own timeout. On FireBeetle 2 the
  stop wire holds too (see The optional stop wire).
- For a hard dome stop on either board, wire the SyRen in R/C mode to the dome
  pin instead (DOME on the Artoo PCB, GPIO 48 on FireBeetle 2; below).

### The optional stop wire

FireBeetle 2 only: the Artoo PCB has no stop line.

- Run the board's Foot Drive kill line to each controller's stop input: a 2x25's
  S2 or a 2x32's A1 and A2 (DIP 6 OFF), and the SyRen's S2. Low means stop, so
  a controller stops even when no packet reaches it.
- One stop for both: with the SyRen's S2 on the line, any drive stop also stops
  the dome. That covers boot until driving is allowed, the Latching Estop, a
  lost radio, and any other drive failsafe.
- With the SyRen as the dome on the Sabertooth's wire, a lost radio also stops
  the dome in the droid, as the estop does, wire or no wire, and forgets which
  way it points: turn it to front and say so again before sending it home.
- A web drive timeout is the exception. With the SyRen chosen as the dome on
  the Sabertooth's wire, it stops the feet through their packets and leaves the
  line, and so the dome, alone: otherwise the dome could not turn once the
  browser stopped driving. The droid cannot tell whether the SyRen's S2 is
  really on the line, so choosing the SyRen is what decides it.
- If the drive task freezes, the line stays where it was until the watchdog
  restarts the board; an estop or a lost radio still drops it.
- Fit a pull-down from the kill wire to 0V at the far end, so a Body Controller
  in reset reads as stop ([pin map](pin_map.md)).
- On a 2x25 or SyRen it has to outweigh S2's own pull-up: expected, unverified.
  Check it with the board held in reset.
- The manuals give neither the rail nor the strength of S2's pull-up. If it
  pulls up to 5 V, some of that reaches a 3.3 V-only pin.
- Whether that is safe for the board is expected, unverified (spec sheet Open
  Item 9).
- Its manual ties a 2x32's A1 and A2 to 5 V to run. With the stop wire, the
  kill line takes the place of that 5 V: never both.
- Whether a 2x32 reads the board's 3.3 V as run is expected, unverified.
- A 2x32's S2 is its own serial output. Never tie it to the kill line or to a
  SyRen's S2.

## No Sabertooth?

- Pick the SyRen 10 on the dome pin, set it to R/C mode (DIP 1 down, 2 up) and
  wire it to the dome pin. The droid then turns it as a Dome ESC, calibrated
  like the ISDT ESC70, with any Foot Drive (#565, #607).
- R/C mode has not been tried on this project's hardware, and the SyRen has no
  stop input on S2 in R/C mode.
