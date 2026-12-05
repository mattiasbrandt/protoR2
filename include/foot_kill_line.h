// =============================================================================
// include/foot_kill_line.h
//
// Foot Kill Line  --  the optional kill-switch wire to the Flipsky Mini V6 MK5
// foot ESCs (#533, #542). One shared line, PIN_FOOT_KILL (GPIO52 on
// firebeetle2), runs to both ESCs; each ESC is set by the builder, in VESC
// Tool, to stop itself when the line is low. That stop is independent of the
// pulses or the serial link, so a latched estop, or a controller that is dead
// or rebooting, stops both feet even if the drive lane does not.
//
// The rule, and the reason it is one pure function rather than a branch in
// DriveTask:
//   - LOW from boot until the drive path is up  -- DriveTask has started the
//     bound backend and sent its first frame,
//   - LOW whenever the Latching Estop is latched (robotState.estop: the ESTOP
//     layer or the WATCHDOG_RESET layer, both cleared only by an explicit
//     estop clear -- src/failsafe_gate.cpp updateMirrorsLocked()),
//   - HIGH only while both allow driving.
// The non-latching failsafe layers (SBUS loss, web drive timeout) do not drop
// the line: they already send zero frames, and they come and go with a radio
// dropout, which would kill and release the ESCs with every glitch.
//
// Optional by wiring, with no setting: the line is driven whenever the Flipsky
// Mini V6 MK5 is the bound Foot Drive member, and a builder who leaves the wire
// off loses nothing. A build without PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC links
// none of the pin code; only the pure rule below is unconditional, so the
// native build (artoo-esp32 capabilities) can prove it.
//
// Not covered, and not coverable from firmware: between a reset and setup()
// claiming the pin, nothing drives GPIO52 and its level is whatever the pad
// and the ESC input make of a floating line (UNKNOWN until someone has the
// hardware, docs/pin_map.md GPIO 52 row).
// =============================================================================
#pragma once

#include "config.h"  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC, PIN_FOOT_KILL

// -----------------------------------------------------------------------------
// footKillLineHigh()
// The level the line must carry: true is HIGH (driving allowed), false is LOW
// (the ESCs stop themselves). `drivePathUp` is true only from DriveTask's
// frame loop; `estopLatched` is robotState.estop.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
constexpr bool footKillLineHigh(bool drivePathUp, bool estopLatched) {
    return drivePathUp && !estopLatched;
}

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
// -----------------------------------------------------------------------------
// footKillLineBegin()
// Claims PIN_FOOT_KILL and drives it LOW when the bound Foot Drive member is
// the Flipsky Mini V6 MK5; leaves the pin alone for any other member. Call
// once from setup(), after driveBindFootDriveMember() and before any task is
// created: the owned flag it writes is then read lock-free by DriveTask.
// -----------------------------------------------------------------------------
void footKillLineBegin();

// -----------------------------------------------------------------------------
// footKillLineDrive()
// Writes footKillLineHigh(true, estopLatched) to the line, every DriveTask
// tick, after the frame has gone out. No-op when footKillLineBegin() did not
// claim the pin. Non-blocking, no heap.
// thread-safe: only from DriveTask, the line's one writer after setup().
// -----------------------------------------------------------------------------
void footKillLineDrive(bool estopLatched);
#endif  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
