// =============================================================================
// include/foot_kill_line.h
//
// Foot Kill Line  --  the optional kill-switch wire to the Flipsky Mini V6 MK5
// foot ESCs (#533, #542). One shared line, PIN_FOOT_KILL (GPIO52 on
// firebeetle2), runs to both ESCs; each ESC is set by the builder, in VESC
// Tool, to stop itself when the line is low. What the line covers, and what
// it does not:
//
//   - While DriveTask runs, it is low until the drive path is up, and drops
//     within one tick of a Latching Estop or of lost contact (any active
//     failsafe), whatever the pulses or the serial frames say.
//   - A latch, or a radio loss (SBUS_HW, SBUS_WATCHDOG), also drops it from
//     the task that raised it, through the FailsafeGate latch hook
//     (failsafeSetLatchHook()), so an estop or a radio dropout reaches the
//     feet while DriveTask is stalled -- the one failure in which the R/C
//     pulses keep the last command (include/drive_backend.h). The hook only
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
//     reset (docs/pin_map.md, GPIO 52 row).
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
//     returns (operator, 2026-12-06),
//   - HIGH only while all three allow driving.
//
// Optional by wiring, with no setting: the line is driven whenever the Flipsky
// Mini V6 MK5 is the bound Foot Drive member, and a builder who leaves the wire
// off loses nothing. A build without PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC links
// none of the pin code.
// =============================================================================
#pragma once

#include "config.h"  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC, PIN_FOOT_KILL

// -----------------------------------------------------------------------------
// footKillLineHigh()
// The level the line must carry: true is HIGH (driving allowed), false is LOW
// (the ESCs stop themselves). `drivePathUp` is true only once DriveTask has
// sent its first frame; `estopLatched` is robotState.estop; `failsafeActive`
// is the tick's DriveOutput.failsafeActive (any failsafe layer or a web drive
// timeout), ORed with the radio-loss mirrors DriveTask reads under the hook's
// lock (robotState.sbusSignalLost, sbusHwFailsafe). The estop is passed on its own as well because DriveTask reads it
// under the lock the latch hook takes (footKillLineDrive()).
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
constexpr bool footKillLineHigh(bool drivePathUp, bool estopLatched, bool failsafeActive) {
    return drivePathUp && !estopLatched && !failsafeActive;
}

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
// -----------------------------------------------------------------------------
// footKillLineBegin()
// Claims PIN_FOOT_KILL and drives it LOW when the bound Foot Drive member is
// the Flipsky Mini V6 MK5, and registers footKillLineForceLow() as the
// FailsafeGate latch hook; leaves the pin alone for any other member. Call
// once from setup(), after driveBindFootDriveMember() and before any task is
// created: the owned flag it writes is then read lock-free.
// -----------------------------------------------------------------------------
void footKillLineBegin();

// -----------------------------------------------------------------------------
// footKillLineDrive()
// Writes footKillLineHigh(drivePathUp, estopLatched, failsafeActive) to the
// line. Called by
// DriveTask every tick from inside the robotStateMux section that read
// `estopLatched`, so it cannot write high over a latch or a radio loss that
// landed after the arbiter's read. No-op unless footKillLineBegin() claimed the pin. A register write: no
// heap, no lock, no log.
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
#endif  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
