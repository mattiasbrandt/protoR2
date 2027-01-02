// =============================================================================
// astropixels/src/health/queues.cpp
//
// The dome's queue-drop adapter (queues.h).
// =============================================================================

#include "queues.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "logging.h"
#include "queue_drop_tracker.h"

static const char* TAG = "Health";

namespace {

constexpr const char* kQueueNames[kDomeQueueCount] = {"ownerRequests", "netEvents"};

struct WatchedQueue {
    QueueHandle_t queue;
    uint32_t capacity;
    DomeCounter drops;
};

// The handle and capacity are written once where the queue is created and
// read by the health readers, under the spinlock; the counters are atomic.
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
WatchedQueue s_queues[kDomeQueueCount] = {};
uint32_t s_overflowCount = 0;

// The logger's own, on the one task that calls domeQueueLogDrops().
QueueDropRateState s_rate[kDomeQueueCount] = {};
uint32_t s_logged[kDomeQueueCount] = {};

}  // namespace

void domeQueueWatch(DomeQueueId id, QueueDefinition* queue, uint32_t capacity) {
    const size_t i = (size_t)id;
    if (i >= kDomeQueueCount) {
        return;
    }
    taskENTER_CRITICAL(&s_mux);
    s_queues[i].queue = queue;
    s_queues[i].capacity = capacity;
    taskEXIT_CRITICAL(&s_mux);
}

void domeQueueDrop(DomeQueueId id) {
    const size_t i = (size_t)id;
    if (i >= kDomeQueueCount) {
        return;
    }
    domeCounterBump(s_queues[i].drops, millis());
    __atomic_fetch_add(&s_overflowCount, 1U, __ATOMIC_RELAXED);
}

void domeQueueLogDrops(uint32_t nowMs) {
    for (size_t i = 0; i < kDomeQueueCount; i++) {
        const uint32_t drops = __atomic_load_n(&s_queues[i].drops.count, __ATOMIC_RELAXED);
        if (drops == s_logged[i] || !queueDropShouldLog(s_rate[i], nowMs)) {
            continue;
        }
        PA_LOG_WARN(TAG, "queue %s was full: %lu messages dropped since start", kQueueNames[i],
                    (unsigned long)drops);
        s_logged[i] = drops;
    }
}

void domeQueueRead(DomeQueueReading (&out)[kDomeQueueCount]) {
    for (size_t i = 0; i < kDomeQueueCount; i++) {
        taskENTER_CRITICAL(&s_mux);
        const QueueHandle_t queue = s_queues[i].queue;
        const uint32_t capacity = s_queues[i].capacity;
        taskEXIT_CRITICAL(&s_mux);
        out[i] = {};
        out[i].id = kQueueNames[i];
        out[i].capacity = capacity;
        out[i].depth = queue != nullptr ? (uint32_t)uxQueueMessagesWaiting(queue) : 0;
        out[i].drops.count = __atomic_load_n(&s_queues[i].drops.count, __ATOMIC_RELAXED);
        out[i].drops.lastRiseMs = __atomic_load_n(&s_queues[i].drops.lastRiseMs, __ATOMIC_RELAXED);
    }
}

uint32_t domeQueueOverflowCount() {
    return __atomic_load_n(&s_overflowCount, __ATOMIC_RELAXED);
}
