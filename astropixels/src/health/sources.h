// =============================================================================
// astropixels/src/health/sources.h
//
// The health-source table (#640): one row for each part of the dome that
// reports its own counters, error states and timing (ADR 0072 point 10).
// GET /api/health/detail writes every row's group under "sources", and the
// judged summary in GET /api/status takes every row's signals. No source adds
// a second health route.
//
// A source keeps one static copy of its counters for the detail: the web
// server task takes it before the answer starts and fill() re-walks it for
// every chunk (include/web_json_slice_writer.h), so a counter that gains a
// digit mid-answer cannot shift a byte. The summary is judged on another task
// (astropixels/src/health/health.h), so judge() is told which to read: the
// live counters for the summary, that copy for the detail. The summary never
// writes the copy a chunked answer is reading.
//
// Adding a source is its row in sources.cpp, its codes in
// include/dome_health_codes.inc, and its own file.
// =============================================================================
#pragma once

#include <stdint.h>

#include "dome_health.h"
#include "web_json_slice_writer.h"

// What a judge reads.
enum class DomeHealthFrom : uint8_t {
    kLive,      // the live counters: the summary's refresh
    kSnapshot,  // the copy snapshot() took: the detail
};

// The most signals one source gives: one per fitted servo controller, and the
// list's own.
constexpr uint8_t kDomeHealthSourceSignalsMax = 8;

struct DomeHealthSource {
    const char* id;  // the group's key under "sources", for example "servoControllers"
    // Copies the live counters into the source's own static copy. Web server
    // task, before the answer.
    void (*snapshot)();
    // Writes "<id>":{...} from that copy, and nothing live.
    void (*fill)(JsonSliceWriter& w);
    // Writes at most max signals into out and returns how many. Pure over
    // what `from` names.
    uint8_t (*judge)(DomeHealthFrom from, uint32_t nowMs, DomeHealthSignal* out, uint8_t max);
};

// The rows, in the order the detail writes them, ended by a row whose id is
// nullptr.
extern const DomeHealthSource kDomeHealthSources[];
