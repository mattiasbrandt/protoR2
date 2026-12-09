// =============================================================================
// include/foot_kill_line.h
//
// Foot Kill Line  --  the optional kill-switch wire to the Foot Drive's stop
// inputs (#533, #542, #573). One shared line, PIN_FOOT_KILL (GPIO52 on
// firebeetle2), driven when the bound Foot Drive member is the Flipsky Mini V6
// MK5 or the Sabertooth (footKillLineServesMember()). Low means stop at every
// input it may run to:
//
//   - Flipsky Mini V6 MK5: both foot ESCs' ADC2, each set by the builder, in
//     VESC Tool, to stop itself when the line is low.
//   - Sabertooth 2x25 and SyRen: S2. In packet serial *"the S2 input is
//     configured as an active-low emergency stop. It is pulled high
//     internally"*, and *"all the S2 inputs can be tied together"*, so the
//     one line can stop the feet's 2x25 and the dome's SyRen together
//     (docs/spec-sheets/sabertooth-syren-packet-serial.md 7.2). One stop for
//     both, as #566 decided (operator, 2026-12-07): with the SyRen's S2 on the
//     line, every drive stop also stops the dome in hardware, a radio loss
//     included -- but not a web drive timeout. With the SyRen bound as the
//     dome on the Sabertooth's wire, that timeout leaves the line alone
//     (footKillLineFailsafe(), #599): it stops the feet through their packets
//     only, so the Dome page can still turn the dome once the browser stops
//     driving.
//     A radio loss holds the dome in firmware too, as the Latching Estop
//     does: with the SyRen bound on this wire, DomeRotationTask puts the stop
//     on the wire, drops the turn, discards commands while the loss lasts and
//     forgets the Dome Bearing (domeHeldByKillLine(), #602), since S2 may
//     have held the dome while the task's own turn kept counting.
//   - Sabertooth 2x32: A1 and A2, enabled with DIP 6 OFF: *"This emergency
//     stop is active low and internally pulled down. To enable the M1 output,
//     connect the A1 terminal to 5V."* (spec sheet 4.5). A 2x32's S2 is its
//     serial TX, an output: never run the line to it.
//
// Whether a 2x32 reads this line's 3.3 V as "run" is expected, unverified. Its
// manual says to tie A1/A2 to 5 V, and also *"In digital input modes, logic
// high can be between 2.7V and 5V. This allows for interface to boards using
// 3.3 or 2.7 volt microcontrollers without the need for level translators."*
// (spec sheet 4.5, "Digital logic high"). It does not say whether the A1/A2
// stop counts as a digital input mode.
//
// What the line covers, and what it does not:
//
//   - While DriveTask runs, it is low until the drive path is up, and drops
//     within one tick of a Latching Estop or of lost contact (any active
//     failsafe; with a SyRen on the Sabertooth's wire, any but a web drive
//     timeout), whatever the pulses or the serial frames say.
//   - A latch, or a radio loss (SBUS_HW, SBUS_WATCHDOG), also drops it from
//     the task that raised it, through the FailsafeGate latch hook
//     (failsafeSetLatchHook()), so an estop or a radio dropout reaches the
//     feet while DriveTask is stalled -- the one failure in which the R/C
//     pulses keep the last command (include/drive_backend.h), and in which a
//     bound Sabertooth holds its last command unless its serial timeout is
//     armed (src/tasks/drive.cpp, the zero-frame send). The hook only
//     drops the line; DriveTask raises it again once contact returns. A web
//     drive timeout is raised by DriveTask itself and is not hooked.
//   - It does NOT cover a crash or a reset. A panic, or a stall the task
//     watchdog ends, holds the last level written -- high, if the droid was
//     driving -- until the chip resets. From reset until setup() has loaded
//     the config and bound the Foot Drive member, nothing drives the pin.
//     Those windows are only as safe as the builder's wiring: fit an external
//     pull-down from the kill wire to GND at the ESC end, so an undriven line
//     reads as a kill. 10 kOhm is a starting value, NOT verified: confirm the
//     ESC reads a kill with the wire connected and the controller held in
//     reset (docs/pin_map.md, GPIO 52 row). A 2x32's A1/A2 are pulled down
//     inside the controller, so an undriven line reads as a stop there
//     (expected, unverified). A 2x25's or SyRen's S2 is pulled HIGH inside,
//     so an undriven line reads as "run" unless the external pull-down
//     outweighs that pull-up; the manuals give neither its rail nor its
//     strength, so which wins is expected, unverified: check it the same way,
//     with the controller held in reset.
//
// The rule, one pure function so the native build (artoo-esp32 capabilities,
// no pin code) can prove it:
//   - LOW from boot until the drive path is up -- DriveTask has started the
//     bound backend and sent its first frame,
//   - LOW whenever the Latching Estop is latched (robotState.estop: the ESTOP
//     layer or the WATCHDOG_RESET layer, both cleared only by an explicit
//     estop clear -- src/failsafe_gate.cpp updateMirrorsLocked()),
//   - LOW whenever contact is lost: DriveTask's failsafe is active (SBUS loss,
//     no radio frame yet at boot, web drive timeout -- DriveOutput's
//     failsafeActive). Unlike the estop it returns HIGH by itself once contact
//     returns (operator, 2026-12-06). With the SyRen 10 bound as Dome Rotation
//     on the Sabertooth's packet-serial wire, the web drive timeout is left
//     out, and only it (footKillLineFailsafe(), #599): the line there may run
//     to the SyRen's S2 as well, and a web timeout on it held the dome stopped
//     until the browser drove again. The feet still stop: the arbiter zeroes
//     them on a web timeout and DriveTask sends those zero frames at 50 Hz,
//     so on this wire that stop rests on the packets alone. If DriveTask
//     stalls, the line holds its last level either way: a web timeout is
//     raised by DriveTask itself and is not hooked,
//   - HIGH only while all three allow driving.
//
// Optional by wiring, with no setting: the line is driven whenever the Flipsky
// Mini V6 MK5 or the Sabertooth is the bound Foot Drive member, and a builder
// who leaves the wire off loses nothing. The pin code is built where the
// board's pin map has the line (PA_CAP_FOOT_KILL_LINE, include/config.h), not
// wherever one of those backends is: artoo-esp32 carries the Sabertooth and
// links none of it, having no stop line (#567).
// =============================================================================
#pragma once

#include "component_registry.h"  // component_registry_detail::idEquals()
#include "config.h"              // PA_CAP_FOOT_KILL_LINE, PIN_FOOT_KILL

// -----------------------------------------------------------------------------
// footKillLineHigh()
// The level the line must carry: true is HIGH (driving allowed), false is LOW
// (the controllers stop themselves). `drivePathUp` is true only once DriveTask has
// sent its first frame; `estopLatched` is robotState.estop; `failsafeActive`
// is footKillLineFailsafe(), lost contact as the line counts it. The estop is
// passed on its own as well because DriveTask reads it under the lock the
// latch hook takes (footKillLineDrive()).
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
constexpr bool footKillLineHigh(bool drivePathUp, bool estopLatched, bool failsafeActive) {
    return drivePathUp && !estopLatched && !failsafeActive;
}

// -----------------------------------------------------------------------------
// footKillLineFailsafe()
// Whether lost contact holds the line low this tick, footKillLineHigh()'s
// `failsafeActive` (#599):
//   - `failsafeActive`: the tick's DriveOutput.failsafeActive -- any failsafe
//     layer, or the web drive timeout the arbiter asserts directly.
//   - `failsafeExceptWebTimeout`: failsafeIsActiveExceptWebTimeout(), every
//     gate layer but WEB_TIMEOUT. The web timeout reaches DriveOutput twice,
//     as webTimedOut and through the gate's WEB_TIMEOUT layer, so only the
//     gate itself can give the state without it.
//   - `radioLost`: robotState.sbusSignalLost || sbusHwFailsafe, which DriveTask
//     reads under the hook's lock, so a radio loss landing after DriveTask
//     read the two inputs above is still seen.
//   - `syrenOnDriveWire`: the SyRen 10 is the bound Dome Rotation member, on
//     the Sabertooth's packet-serial wire. Read once, when DriveTask starts:
//     the firmware cannot know whether S2 is wired to the line, so the member
//     pair is the condition.
// Without the SyRen the line reads exactly what it read before #599, the web
// timeout included: the Flipsky Mini V6 MK5, or the Sabertooth with another
// dome product. With it, the web timeout alone is left out; an estop, a
// radio loss, no radio frame yet at boot and every other gate layer still
// count, and footKillLineHigh() still holds the line low until the drive
// path is up. The one other thing the SyRen branch does not read is the
// arbiter's own hold when it was never initialised: unreachable, as setup()
// calls driveArbiterInit() before DriveTask exists.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
constexpr bool footKillLineFailsafe(bool failsafeActive, bool failsafeExceptWebTimeout,
                                    bool radioLost, bool syrenOnDriveWire) {
    return radioLost || (syrenOnDriveWire ? failsafeExceptWebTimeout : failsafeActive);
}

// -----------------------------------------------------------------------------
// domeHeldByKillLine()
// Whether lost radio contact holds Dome Rotation this tick as the Latching
// Estop does (#602, operator 2026-12-08: "Treat it like the estop"):
// DomeRotationTask writes the stop, drops the turn and any turn waiting out a
// reversing pause, discards commands while it holds, and forgets the Dome
// Bearing.
//   - `killLineBuilt`: PA_CAP_FOOT_KILL_LINE, the board has the line. Passed
//     in rather than read here so the native build (artoo-esp32 capabilities)
//     can prove both boards.
//   - `syrenBound`: domeRotationBoundIsSyren(), the SyRen 10 on the
//     Sabertooth's packet-serial wire, whose S2 the line may run to.
//   - `radioLost`: robotState.sbusSignalLost || sbusHwFailsafe, the radio-loss
//     input footKillLineFailsafe() reads. It includes boot before the first
//     radio frame, when setup() raises the SBUS_WATCHDOG layer for a drive
//     receiver.
// The line drops on a radio loss and, with S2 on it, holds the dome while the
// task's timed turn keeps counting and its Dome Bearing keeps integrating; so
// the task holds too. The firmware cannot see whether S2 is wired, so the
// member pair is the condition, as for footKillLineFailsafe(). The estop is
// not an input: the task holds on it by its own read, with or without this.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
constexpr bool domeHeldByKillLine(bool killLineBuilt, bool syrenBound, bool radioLost) {
    return killLineBuilt && syrenBound && radioLost;
}

// -----------------------------------------------------------------------------
// footKillLineServesMember()
// Whether the line is driven for the Foot Drive member with this Component
// Registry id: the Flipsky Mini V6 MK5, or the Sabertooth (one row for the
// 2x32 and the 2x25 V2, include/drive_backend.h). nullptr, before binding, is
// no. Decided by the member, not the backend row: the Flipsky Mini V6 MK5 is
// one member whether its feet are fed R/C pulses or UART frames, and the line
// is the same wire in both modes (#533).
//
// Unconditional, and spelled with the registry's literals rather than the
// gated kFlipskyVescRegistryId / kSabertoothRegistryId, so the native build
// (artoo-esp32 capabilities: no Flipsky Mini V6 MK5 gate, no kill line) can
// prove the binding. Each gated
// id is static_asserted against this in src/drivers/foot_kill_line.cpp, under
// its own gate, so a renamed id is a build error rather than a line that
// silently stops being driven.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
constexpr bool footKillLineServesMember(const char* partId) {
    return partId != nullptr &&
           (component_registry_detail::idEquals(partId, "flipsky_vesc") ||
            component_registry_detail::idEquals(partId, "sabertooth_2x32"));
}
static_assert(componentPartExists("flipsky_vesc") && componentPartExists("sabertooth_2x32"),
              "the Foot Kill Line cites a product id no Component Registry row declares");

#if PA_CAP_FOOT_KILL_LINE
// -----------------------------------------------------------------------------
// footKillLineBegin()
// Claims PIN_FOOT_KILL and drives it LOW when footKillLineServesMember() names
// the bound Foot Drive member, and registers footKillLineForceLow() as the
// FailsafeGate latch hook; leaves the pin alone for any other member. Call
// once from setup(), after driveBindFootDriveMember() and before any task is
// created: the owned flag it writes is then read lock-free.
// -----------------------------------------------------------------------------
void footKillLineBegin();

// -----------------------------------------------------------------------------
// footKillLineDrive()
// Writes footKillLineHigh(drivePathUp, estopLatched, failsafeActive) to the
// line, `failsafeActive` being footKillLineFailsafe()'s answer. Called by
// DriveTask every tick from inside the robotStateMux section that read
// `estopLatched`, so it cannot write high over a latch or a radio
// loss that landed after the arbiter's read. No-op unless footKillLineBegin()
// claimed the pin. A register write: no heap, no lock, no log.
// -----------------------------------------------------------------------------
void footKillLineDrive(bool drivePathUp, bool estopLatched, bool failsafeActive);

// -----------------------------------------------------------------------------
// footKillLineForceLow()
// Drives the line LOW, and can never drive it high. The FailsafeGate latch
// hook: called from failsafeTrigger() with robotStateMux held, from whichever
// task latched the estop or reported the radio loss. No-op unless
// footKillLineBegin() claimed the pin. A register write: no heap, no lock, no
// log.
// -----------------------------------------------------------------------------
void footKillLineForceLow();
#endif  // PA_CAP_FOOT_KILL_LINE
