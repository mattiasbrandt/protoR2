// =============================================================================
// astropixels/src/health/health.cpp
//
// The summary's refresh (health.h).
// =============================================================================

#include "health.h"

#include <Arduino.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "../owner_loop.h"
#include "../web/events.h"
#include "failed_alloc_tracker.h"
#include "heap_reading.h"
#include "queues.h"
#include "sources.h"
#include "tasks.h"
#include "web_admission.h"
#include "web_response_deadline.h"

namespace {

// Published by the refresh; read by any task.
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
DomeHealthSummary s_summary = {};
uint32_t s_edges = 0;
DomeHealthRefreshFacts s_facts = {};

// The refresh's own, on the event stream task.
bool s_refreshed = false;
uint32_t s_lastRefreshMs = 0;
DomeWebRefusalTrack s_web = {};
bool s_edgeSent = false;
DomeHealthState s_edgeWorst = DomeHealthState::kOff;
uint32_t s_edgeAtMs = 0;
bool s_cpuPrimed = false;
uint32_t s_cpuIdle[2] = {};
uint32_t s_cpuAtUs = 0;

// The idle task's run time against the run-time clock, which is esp_timer in
// microseconds (CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER) in a 32-bit
// counter (CONFIG_FREERTOS_RUN_TIME_COUNTER_TYPE_U32): unsigned deltas over
// one second hold across its wrap. Core 1 reads near 100% when the owner loop
// never waits for its tick, so the figure is a reading, never a signal.
void sampleCpu(DomeHealthRefreshFacts& facts) {
    const uint32_t nowUs = (uint32_t)esp_timer_get_time();
    uint32_t idle[2];
    for (BaseType_t core = 0; core < 2; core++) {
        idle[core] = (uint32_t)ulTaskGetIdleRunTimeCounterForCore(core);
    }
    if (s_cpuPrimed) {
        const uint32_t wallUs = nowUs - s_cpuAtUs;
        for (int core = 0; core < 2; core++) {
            const uint32_t idleUs = idle[core] - s_cpuIdle[core];
            const uint32_t idlePct = wallUs == 0 ? 100u : (uint32_t)((uint64_t)idleUs * 100u / wallUs);
            facts.cpuPct[core] = (uint8_t)(idlePct >= 100u ? 0u : 100u - idlePct);
        }
        facts.cpuRead = true;
    }
    s_cpuPrimed = true;
    s_cpuAtUs = nowUs;
    s_cpuIdle[0] = idle[0];
    s_cpuIdle[1] = idle[1];
}

DomeWebRefusals readWebRefusals() {
    DomeWebRefusals r = {};
    r.refusedInflightCap = g_webRefusedInflightCap;
    r.refusedHeapFloor = g_webRefusedHeapFloor;
    r.refusedHeapFloorDiag = g_webRefusedHeapFloorDiag;
    r.tcpAcceptRejectHeap = g_webAcceptRejectHeap;
    r.tcpAcceptRejectRate = g_webAcceptRejectRate;
    r.responseDeadlineClosures = g_webResponseDeadlineClosures;
    return r;
}

void readCore(DomeCoreReading& r, uint32_t nowMs) {
    r = {};
    r.memoryRead = true;
    r.heapLargestBlock = heapReadInternalData().largest;
    FailedAllocReading failed = {};
    failedAllocTrackerRead(&failed);
    r.failedAllocs = failed.count;
    r.failedAllocLastMs = failed.lastMs;

    DomeLoopSnapshot loop = {};
    domeOwnerSnapshotRead(&loop);
    r.loopRead = loop.gapTimed;
    r.loopGapRecentMaxUs = domeTimingRecentMaxUs(loop.gap, nowMs);

    DomeStackReading stacks[kDomeTaskCount];
    domeHealthReadStacks(stacks);
    for (const DomeStackReading& s : stacks) {
        if (s.read && (!r.stacksRead || s.freeBytes < r.stackLeastFreeBytes)) {
            r.stackLeastFreeBytes = s.freeBytes;
            r.stacksRead = true;
        }
    }

    r.webRead = true;
    r.webLastRefusalMs = s_web.lastRiseMs;
}

// Kept out of line, so its reading and signals sit in their own frame and
// the event stream task's loop frame stays as it was.
__attribute__((noinline)) void refreshNow(uint32_t nowMs) {
    domeWebRefusalTrack(s_web, readWebRefusals(), nowMs);

    DomeHealthRefreshFacts facts = {};
    taskENTER_CRITICAL(&s_mux);
    facts = s_facts;
    taskEXIT_CRITICAL(&s_mux);
    sampleCpu(facts);
    facts.webLastRefusalMs = s_web.lastRiseMs;
    facts.webLastRefusalBy = s_web.lastRiseBy;

    DomeCoreReading reading;
    readCore(reading, nowMs);
    DomeHealthSignal signals[kDomeHealthSourceSignalsMax];
    static_assert(kDomeCoreSignalCount <= kDomeHealthSourceSignalsMax, "the core's signals fit the buffer");
    domeHealthJudgeCore(reading, nowMs, signals);
    DomeHealthTally tally = domeHealthTallyStart();
    domeHealthTallyAdd(tally, signals, kDomeCoreSignalCount);
    // One source at a time through the same buffer, so it never needs room
    // for every source at once.
    for (const DomeHealthSource* source = kDomeHealthSources; source->id != nullptr; source++) {
        const uint8_t n = source->judge(DomeHealthFrom::kLive, nowMs, signals, kDomeHealthSourceSignalsMax);
        domeHealthTallyAdd(tally, signals, n < kDomeHealthSourceSignalsMax ? n : kDomeHealthSourceSignalsMax);
    }
    const DomeHealthSummary summary = domeHealthTallySummary(tally);

    const bool edge = summary.worst != s_edgeWorst &&
                      (!s_edgeSent || (uint32_t)(nowMs - s_edgeAtMs) >= kDomeStatusEventMaxGapMs);
    if (edge) {
        s_edgeSent = true;
        s_edgeWorst = summary.worst;
        s_edgeAtMs = nowMs;
    }

    taskENTER_CRITICAL(&s_mux);
    s_summary = summary;
    s_facts = facts;
    if (edge) {
        s_edges++;
    }
    taskEXIT_CRITICAL(&s_mux);

    domeQueueLogDrops(nowMs);
}

}  // namespace

void domeHealthRefresh(uint32_t nowMs) {
    if (s_refreshed && (uint32_t)(nowMs - s_lastRefreshMs) < kDomeHealthRefreshMs) {
        return;
    }
    s_refreshed = true;
    s_lastRefreshMs = nowMs;
    refreshNow(nowMs);
}

void domeHealthSummaryRead(DomeHealthSummary* out) {
    taskENTER_CRITICAL(&s_mux);
    *out = s_summary;
    taskEXIT_CRITICAL(&s_mux);
}

uint32_t domeHealthEdges() {
    taskENTER_CRITICAL(&s_mux);
    const uint32_t edges = s_edges;
    taskEXIT_CRITICAL(&s_mux);
    return edges;
}

void domeHealthRefreshFactsRead(DomeHealthRefreshFacts* out) {
    taskENTER_CRITICAL(&s_mux);
    *out = s_facts;
    taskEXIT_CRITICAL(&s_mux);
}
