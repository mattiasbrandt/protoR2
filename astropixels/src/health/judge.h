// =============================================================================
// astropixels/src/health/judge.h
//
// The judge of the dome's own readings (#640): memory, the owner loop, the
// task stacks and the web server. Pure over one reading and the time, so the
// summary's refresh and GET /api/health/detail judge alike, and env:native
// tests every boundary.
//
// The thresholds are starting values, labelled as such: the body's memory
// floors are calibrated on artoo runs; the rest are the issue's proposals
// (#640), which the test session on the droid re-derives. Only the rule is
// fixed here.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "dome_health.h"

// memory: the body's HEAP_FLOORS (data/health_signals.js), at or under.
constexpr uint32_t kDomeHealthHeapLowBytes = 16000;
constexpr uint32_t kDomeHealthHeapCriticalBytes = 12000;
// memory: a failed allocation this recent is red. Proposal.
constexpr uint32_t kDomeHealthAllocFailedWindowMs = 10u * 60u * 1000u;
// loop: the owner loop's start-to-start gap, over. Proposal: 50 ms is two and
// a half servo periods of 20 ms; the task watchdog restarts at 5 s.
constexpr uint32_t kDomeHealthLoopSlowGapUs = 50000;
constexpr uint32_t kDomeHealthLoopStalledGapUs = 1000000;
// stacks: a task's least free stack, at or under. Proposal, not the body's
// profiler figures (2,048 / 1,024 B): a stack sized by the stack rule keeps
// about 25% headroom, so those would read amber by design.
constexpr uint32_t kDomeHealthStackLowBytes = 512;
constexpr uint32_t kDomeHealthStackCriticalBytes = 256;
// web: a refusal this recent is amber. Proposal.
constexpr uint32_t kDomeHealthWebRefusedWindowMs = 60000;

// What the core judge reads. A part not read judges grey `not_read`.
struct DomeCoreReading {
    bool memoryRead;
    uint32_t heapLargestBlock;   // the Internal Data Heap's largest free block
    uint32_t failedAllocs;
    uint32_t failedAllocLastMs;  // 0 = never

    bool loopRead;                // the loop has timed a gap
    uint32_t loopGapRecentMaxUs;  // the longest start-to-start gap, this minute and the last

    bool stacksRead;               // at least one task was read
    uint32_t stackLeastFreeBytes;  // the least free of the tasks read

    bool webRead;
    uint32_t webLastRefusalMs;  // 0 = never
};

// The core's signals, in this order: memory, loop, stacks, web.
constexpr size_t kDomeCoreSignalCount = 4;

void domeHealthJudgeCore(const DomeCoreReading& reading, uint32_t nowMs, DomeHealthSignal* out);

// At most this many codes in GET /api/status healthCodes.
constexpr size_t kDomeHealthCodesMax = 4;

// The worst of a set of signals, and its amber and red codes: red first, then
// amber, each in signal order, once each. judged is false until a refresh has
// run, and GET /api/status then leaves both keys out rather than say ok.
struct DomeHealthSummary {
    bool judged;
    DomeHealthState worst;  // kOff when no signal was read
    uint8_t codeCount;
    DomeHealthCode codes[kDomeHealthCodesMax];
};

DomeHealthSummary domeHealthSummarize(const DomeHealthSignal* signals, size_t count);

// The same, built up from several lists, one source at a time: the summary
// of everything added equals domeHealthSummarize() of the lists joined.
struct DomeHealthTally {
    DomeHealthState worst;
    uint8_t failCount;
    uint8_t warnCount;
    DomeHealthCode fail[kDomeHealthCodesMax];
    DomeHealthCode warn[kDomeHealthCodesMax];
};

DomeHealthTally domeHealthTallyStart();
void domeHealthTallyAdd(DomeHealthTally& tally, const DomeHealthSignal* signals, size_t count);
DomeHealthSummary domeHealthTallySummary(const DomeHealthTally& tally);

// The web server's refusals, as the body names them (include/web_admission.h,
// include/web_response_deadline.h): requests and connections turned away, and
// answers cut off. The counters carry no time, so the refresh compares each
// reading with the last and keeps the time of the rise itself.
enum class DomeWebRefusal : uint8_t {
    kNone,
    kRefusedInflightCap,
    kRefusedHeapFloor,
    kRefusedHeapFloorDiag,
    kTcpAcceptRejectHeap,
    kTcpAcceptRejectRate,
    kResponseDeadlineClosures,
};

// The counter's body key, or "" for none.
const char* domeWebRefusalKey(DomeWebRefusal refusal);

struct DomeWebRefusals {
    uint32_t refusedInflightCap;
    uint32_t refusedHeapFloor;
    uint32_t refusedHeapFloorDiag;
    uint32_t tcpAcceptRejectHeap;
    uint32_t tcpAcceptRejectRate;
    uint32_t responseDeadlineClosures;
};

struct DomeWebRefusalTrack {
    DomeWebRefusals last;
    uint32_t lastRiseMs;         // 0 = never
    DomeWebRefusal lastRiseBy;   // the first, in the order above, of the counters that rose then
};

// Compares one reading with the last. The counters start at 0 with the
// track, so a refusal before the first call still counts as a rise.
void domeWebRefusalTrack(DomeWebRefusalTrack& track, const DomeWebRefusals& now, uint32_t nowMs);
