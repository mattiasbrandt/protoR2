// =============================================================================
// astropixels/src/health/health.h
//
// The dome's judged health summary (#640), and what the refresh keeps for
// GET /api/health/detail.
//
// One task refreshes it at a fixed pace, with or without a listener: the
// event stream task (astropixels/src/web/events_task.cpp), before it looks
// for a stream or an ArduinoOTA push, so GET /api/status never reads a stale
// summary. Not the owner loop: the reading walks the heap and the task list,
// and the loop stays paced. Not a task of its own: that would cost a stack
// for one call a second. The refresh judges its own reading, never the copy a
// chunked GET /api/health/detail is sending (sources.h), and publishes the
// result under one spinlock.
// =============================================================================
#pragma once

#include <stdint.h>

#include "judge.h"

// The refresh's pace. Not given by #640: once a second, the event stream's
// status is sent at most twice a second, and the CPU figure is a one-second
// share.
constexpr uint32_t kDomeHealthRefreshMs = 1000;

// The event stream task, on every tick: refreshes when due. The first call
// refreshes at once.
void domeHealthRefresh(uint32_t nowMs);

// The last summary; judged is false before the first refresh. Any task.
void domeHealthSummaryRead(DomeHealthSummary* out);

// Counts the changes of the summary's worst state that ask for a status
// event: at most one every kDomeStatusEventMaxGapMs (5 s), so a reading that
// hovers at a limit adds at most one event in 5 s to the stream's own, and
// the periodic status carries the rest. Any task.
uint32_t domeHealthEdges();

// What only the refresh knows, for the detail: when the web server last
// refused and by which counter, and the CPU share of each core over the last
// second. Any task.
struct DomeHealthRefreshFacts {
    uint32_t webLastRefusalMs;  // 0 = never
    DomeWebRefusal webLastRefusalBy;
    bool cpuRead;  // false until two refreshes a second apart
    uint8_t cpuPct[2];
};

void domeHealthRefreshFactsRead(DomeHealthRefreshFacts* out);
