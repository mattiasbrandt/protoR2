// =============================================================================
// astropixels/src/owner_loop.cpp
//
// The owner loop (owner_loop.h).
// =============================================================================

#include "owner_loop.h"

#include <Arduino.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "health/judge.h"
#include "health/queues.h"
#include "logging.h"
#include "update/dome_update.h"

static const char* TAG = "main";

namespace {

enum class DomeRequestKind : uint8_t { kRestart, kWebListening };

struct DomeRequest {
    DomeRequestKind kind;
    uint32_t delayMs;
};

// Four is more than the callers can have outstanding: one reboot route, one
// upload, one server start.
constexpr UBaseType_t kDomeRequestQueueDepth = 4;
StaticQueue_t s_requestQueueStorage;
uint8_t s_requestQueueBuffer[kDomeRequestQueueDepth * sizeof(DomeRequest)];
QueueHandle_t s_requests = nullptr;

portMUX_TYPE s_snapshotMux = portMUX_INITIALIZER_UNLOCKED;
DomeLoopSnapshot s_published = {};

// Owned by the loop; only ever touched in domeOwnerPass().
DomeLoopSnapshot s_working = {};
TickType_t s_lastWake = 0;
int64_t s_lastStartUs = 0;
// The schedule starts on the first pass, not in setup(): the access point
// comes up between the two, far longer than one tick, and a first tick taken
// before it would count an overrun on every boot.
bool s_started = false;
// The first pass's time: the update proof counts owner-loop time from here.
uint32_t s_firstPassMs = 0;
// The pass before wrote otadata for the update proof: its gap is not timed.
bool s_skipNextGap = false;
bool s_restartArmed = false;
uint32_t s_restartAtMs = 0;
// The busy share's window: work summed since its start.
constexpr int64_t kBusyWindowUs = 60LL * 1000LL * 1000LL;
int64_t s_busyStartUs = 0;
uint64_t s_busyWorkUs = 0;
bool s_busyMinuteDone = false;

// The two per-pass hooks the dome's health reporting builds on: one with the
// pass's work time, one with the start-to-start gap. They keep the two loop
// counters and the health timing (#640).
void loopHookWork(uint32_t workUs, int64_t nowUs) {
    const uint32_t workMs = workUs / 1000u;
    if (workMs > s_working.loopMaxMs) {
        s_working.loopMaxMs = workMs;
        s_working.changes++;
    }
    domeTimingRecord(s_working.work, workUs, kDomeLoopPeriodMs * 1000u, millis());

    s_busyWorkUs += workUs;
    const int64_t wallUs = nowUs - s_busyStartUs;
    if (wallUs >= kBusyWindowUs) {
        s_working.busyPct = (uint8_t)(s_busyWorkUs * 100u / (uint64_t)wallUs);
        s_busyMinuteDone = true;
        s_busyStartUs = nowUs;
        s_busyWorkUs = 0;
    } else if (!s_busyMinuteDone && wallUs > 0) {
        s_working.busyPct = (uint8_t)(s_busyWorkUs * 100u / (uint64_t)wallUs);
    }
}

void loopHookGap(uint32_t gapUs, bool overran) {
    if (overran) {
        s_working.loopOverruns++;
        s_working.changes++;
    }
    domeTimingRecord(s_working.gap, gapUs, kDomeHealthLoopSlowGapUs, millis());
    s_working.gapTimed = true;
}

void handleRequest(const DomeRequest& request) {
    switch (request.kind) {
        case DomeRequestKind::kRestart:
            // The sooner of two armed restarts wins: an operator who asked for a
            // restart gets it no later than the first ask said.
            if (!s_restartArmed || (int32_t)(millis() + request.delayMs - s_restartAtMs) < 0) {
                s_restartAtMs = millis() + request.delayMs;
            }
            s_restartArmed = true;
            break;
        case DomeRequestKind::kWebListening:
            // Kept word for word: the bench tools and the log view look for it.
            PA_LOG_INFO(TAG, "init complete");
            break;
    }
}

bool post(DomeRequestKind kind, uint32_t delayMs) {
    if (s_requests == nullptr) {
        return false;
    }
    const DomeRequest request = {kind, delayMs};
    if (xQueueSend(s_requests, &request, 0) != pdTRUE) {
        domeQueueDrop(DomeQueueId::kOwnerRequests);
        return false;
    }
    return true;
}

}  // namespace

void domeOwnerBegin() {
    s_requests = xQueueCreateStatic(kDomeRequestQueueDepth, sizeof(DomeRequest),
                                    s_requestQueueBuffer, &s_requestQueueStorage);
    domeQueueWatch(DomeQueueId::kOwnerRequests, s_requests, kDomeRequestQueueDepth);
}

void domeOwnerPass() {
    const TickType_t period = pdMS_TO_TICKS(kDomeLoopPeriodMs);
    // The first pass starts the schedule and measures nothing: there is no
    // pass before it to have overrun, and no gap to time.
    const bool first = !s_started;
    if (first) {
        s_started = true;
        s_lastWake = xTaskGetTickCount();
        s_firstPassMs = millis();
        s_busyStartUs = esp_timer_get_time();
    }
    // xTaskDelayUntil() returns pdFALSE, without waiting, when the tick was
    // already past: the pass before overran. It then advances the wake time by
    // one period only, which would run several passes back to back to catch
    // up, so the schedule restarts from now instead.
    const bool overran = xTaskDelayUntil(&s_lastWake, period) == pdFALSE;
    if (overran) {
        s_lastWake = xTaskGetTickCount();
    }

    const int64_t startUs = esp_timer_get_time();
    if (!first && !s_skipNextGap) {
        loopHookGap((uint32_t)(startUs - s_lastStartUs), overran);
    }
    s_skipNextGap = false;
    s_lastStartUs = startUs;

    esp_task_wdt_reset();

    DomeRequest request;
    while (s_requests != nullptr && xQueueReceive(s_requests, &request, 0) == pdTRUE) {
        handleRequest(request);
    }
    if (s_restartArmed && (int32_t)(millis() - s_restartAtMs) >= 0) {
        PA_LOG_WARN(TAG, "restarting as requested");
        esp_restart();
    }

    // The pass that proves a new image writes otadata once, a flash erase and
    // write of tens of milliseconds. It is left out of the loop's work time and
    // of the next gap, so a healthy dome shows no slow loop after each update.
    if (domeUpdateProofPass(millis() - s_firstPassMs)) {
        s_skipNextGap = true;
    } else {
        const int64_t endUs = esp_timer_get_time();
        loopHookWork((uint32_t)(endUs - startUs), endUs);
    }

    taskENTER_CRITICAL(&s_snapshotMux);
    s_published = s_working;
    taskEXIT_CRITICAL(&s_snapshotMux);
}

void domeOwnerSnapshotRead(DomeLoopSnapshot* out) {
    if (out == nullptr) {
        return;
    }
    taskENTER_CRITICAL(&s_snapshotMux);
    *out = s_published;
    taskEXIT_CRITICAL(&s_snapshotMux);
}

bool domeOwnerRequestRestart(uint32_t delayMs) {
    return post(DomeRequestKind::kRestart, delayMs);
}

bool domeOwnerReportWebListening() {
    return post(DomeRequestKind::kWebListening, 0);
}
