// =============================================================================
// astropixels/src/owner_loop.h
//
// One paced loop owns the dome's outputs and state (ADR 0072). It runs in the
// Arduino loopTask, which is on the task watchdog from the first line of
// setup(), so a hang restarts the ESP32 and the restart lets every servo
// output go again (astropixels/src/servo/boot_release.h).
//
// The loop is also what proves a new image (astropixels/src/update/dome_update.h):
// the proof counts the loop's own time from its first pass, so an image whose
// loop never runs is never kept.
//
// Nothing else writes that state. A web handler or another task only puts a
// request in the loop's bounded queue, or reads the last finished snapshot: a
// plain struct copied under one spinlock.
//
// Each pass waits for its next 10 ms tick. A pass that overruns starts the
// next at once and is counted, rather than several passes running back to back
// to catch up; the pacing is what makes a CPU reading for this core honest.
// =============================================================================
#pragma once

#include <stdint.h>

#include "dome_health.h"

constexpr uint32_t kDomeLoopPeriodMs = 10;

// What the loop publishes at the end of every pass.
struct DomeLoopSnapshot {
    uint32_t loopMaxMs;     // the longest pass's work since boot
    uint32_t loopOverruns;  // passes that started late because the one before ran past its tick
    uint32_t changes;       // counts every change of the two fields above: the event stream's edge

    // The health readings (#640), which move on every pass and so never count
    // in `changes`. work is each pass's work, over budget past its 10 ms tick;
    // gap is start to start, over budget past the loop_slow starting value
    // (astropixels/src/health/judge.h). gapTimed is false until the first gap.
    DomeTiming work;
    DomeTiming gap;
    bool gapTimed;
    uint8_t busyPct;  // work over wall time, for the last whole minute; until then, since the first pass
};

// setup(), before WiFi: the request queue, which the WiFi event path posts
// to. The first tick is taken on the first pass.
void domeOwnerBegin();

// loop(): one pass.
void domeOwnerPass();

// The last finished snapshot. Any task.
void domeOwnerSnapshotRead(DomeLoopSnapshot* out);

// Requests, from any task. Non-blocking: false when the queue is full.
//
// A restart armed delayMs from now; the loop carries it out. Operator-initiated
// callers only (ADR 0032).
bool domeOwnerRequestRestart(uint32_t delayMs);
// The web server is listening. The loop then logs the ready line once.
bool domeOwnerReportWebListening();
