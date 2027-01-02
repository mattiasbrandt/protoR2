// =============================================================================
// include/dome_health.h
//
// The health seam of the Dome Controller (ADR 0072 point 10, #640): what every
// source of health readings counts with, and what a judge gives back. Pure, no
// Arduino, so the body links it too (include/servo_controller_health.h holds
// the same counters for each servo controller, on both firmwares).
//
// The rules for a source: counters are a DomeCounter or a plain uint32_t,
// bumped where the event happens, with no lock, no heap and no log line per
// event; timing is a DomeTiming around the source's own repeating work. A
// source's signals are judged from a copy of its counters, never from the live
// ones mid-answer (astropixels/src/health/sources.h).
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

// A counter that remembers when it last rose. Bumped from any task; read from
// any other. lastRiseMs 0 means never: a rise at millis() 0 is stored as 1.
struct DomeCounter {
    uint32_t count;
    uint32_t lastRiseMs;
};

inline void domeCounterBump(DomeCounter& c, uint32_t nowMs) {
    __atomic_fetch_add(&c.count, 1U, __ATOMIC_RELAXED);
    __atomic_store_n(&c.lastRiseMs, nowMs != 0 ? nowMs : 1U, __ATOMIC_RELAXED);
}

// Whether the counter rose at most windowMs before nowMs. Unsigned subtraction,
// so it holds across the millis() wrap.
inline bool domeCounterRoseWithin(const DomeCounter& c, uint32_t nowMs, uint32_t windowMs) {
    const uint32_t lastRiseMs = __atomic_load_n(&c.lastRiseMs, __ATOMIC_RELAXED);
    return lastRiseMs != 0 && (uint32_t)(nowMs - lastRiseMs) <= windowMs;
}

// The work time of a repeating job. "Lately" is this minute's longest and the
// previous minute's, so it needs no history: a long pass stays recent for one
// to two minutes, then drops out. One writer (the job itself); readers take a
// copy.
struct DomeTiming {
    uint32_t lastUs;
    uint32_t maxUs;            // the longest since start
    uint32_t maxAtMs;          // when it was
    uint32_t minuteMaxUs;      // the longest since minuteStartMs
    uint32_t prevMinuteMaxUs;  // the longest of the minute before
    uint32_t minuteStartMs;
    DomeCounter overBudget;    // records over the budget given with them
};

constexpr uint32_t kDomeTimingMinuteMs = 60000;

// Records one pass of workUs at nowMs. A pass longer than budgetUs counts in
// overBudget; a pass of exactly the budget does not.
inline void domeTimingRecord(DomeTiming& t, uint32_t workUs, uint32_t budgetUs, uint32_t nowMs) {
    const uint32_t elapsed = nowMs - t.minuteStartMs;
    if (elapsed >= 2u * kDomeTimingMinuteMs) {
        // Silent for a whole minute or more: nothing from before is recent.
        t.prevMinuteMaxUs = 0;
        t.minuteMaxUs = 0;
        t.minuteStartMs = nowMs;
    } else if (elapsed >= kDomeTimingMinuteMs) {
        t.prevMinuteMaxUs = t.minuteMaxUs;
        t.minuteMaxUs = 0;
        t.minuteStartMs = nowMs;
    }
    t.lastUs = workUs;
    if (workUs > t.minuteMaxUs) {
        t.minuteMaxUs = workUs;
    }
    if (workUs > t.maxUs) {
        t.maxUs = workUs;
        t.maxAtMs = nowMs;
    }
    if (workUs > budgetUs) {
        domeCounterBump(t.overBudget, nowMs);
    }
}

// The longest pass of this minute and the previous one, as seen at nowMs. It
// takes the time because a job that stopped recording must still age out: a
// minute with no record is a minute with nothing recent in it.
inline uint32_t domeTimingRecentMaxUs(const DomeTiming& t, uint32_t nowMs) {
    const uint32_t elapsed = nowMs - t.minuteStartMs;
    if (elapsed >= 2u * kDomeTimingMinuteMs) {
        return 0;
    }
    if (elapsed >= kDomeTimingMinuteMs) {
        return t.minuteMaxUs;
    }
    return t.minuteMaxUs > t.prevMinuteMaxUs ? t.minuteMaxUs : t.prevMinuteMaxUs;
}

// A Health Signal's Status Color (GLOSSARY.md "Health Signal"): green, amber,
// red, grey. kOff is grey: not reporting, never read, or not fitted. Never
// green by default.
enum class DomeHealthState : uint8_t { kOk, kWarn, kFail, kOff };

// The state as it goes on the wire: ok, warn, fail, off.
inline const char* domeHealthStateWord(DomeHealthState state) {
    switch (state) {
        case DomeHealthState::kOk:
            return "ok";
        case DomeHealthState::kWarn:
            return "warn";
        case DomeHealthState::kFail:
            return "fail";
        case DomeHealthState::kOff:
        default:
            return "off";
    }
}

// How bad a state is, for the worst of several: grey under green, because a
// signal not read says nothing good or bad.
inline uint8_t domeHealthStateRank(DomeHealthState state) {
    switch (state) {
        case DomeHealthState::kFail:
            return 3;
        case DomeHealthState::kWarn:
            return 2;
        case DomeHealthState::kOk:
            return 1;
        case DomeHealthState::kOff:
        default:
            return 0;
    }
}

// The codes: `ok` and `not_read`, which every signal shares, then the judged
// codes of include/dome_health_codes.inc. The enumerators carry the wire
// names, which is what the X-macro list is for.
enum class DomeHealthCode : uint8_t {
    ok,
    not_read,
#define X(name) name,
#include "dome_health_codes.inc"
#undef X
    kCount
};

// The longest code name: what GET /api/status keeps room for, four times over.
constexpr size_t kDomeHealthCodeNameMax = 24;

namespace dome_health_detail {
constexpr const char* kCodeNames[] = {
    "ok",
    "not_read",
#define X(name) #name,
#include "dome_health_codes.inc"
#undef X
};

constexpr size_t nameLength(const char* name) {
    size_t n = 0;
    while (name[n] != '\0') {
        n++;
    }
    return n;
}

constexpr bool everyNameFits() {
    for (const char* name : kCodeNames) {
        if (nameLength(name) > kDomeHealthCodeNameMax) {
            return false;
        }
    }
    return true;
}
}  // namespace dome_health_detail

static_assert(sizeof(dome_health_detail::kCodeNames) / sizeof(dome_health_detail::kCodeNames[0]) ==
                  (size_t)DomeHealthCode::kCount,
              "one name per code");
static_assert(dome_health_detail::everyNameFits(),
              "a health code is longer than kDomeHealthCodeNameMax; GET /api/status keeps room for four");

inline const char* domeHealthCodeName(DomeHealthCode code) {
    return (size_t)code < (size_t)DomeHealthCode::kCount ? dome_health_detail::kCodeNames[(size_t)code]
                                                          : "not_read";
}

// One judged Health Signal. id is a static string: the source's or the core
// signal's name.
struct DomeHealthSignal {
    const char* id;
    DomeHealthState state;
    DomeHealthCode code;
};
