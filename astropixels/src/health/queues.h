// =============================================================================
// astropixels/src/health/queues.h
//
// The dome's queue-drop adapter (#640): the body's pure rate rule
// (include/queue_drop_tracker.h queueDropShouldLog()) with the dome's own
// queue ids. The body's adapter bumps robotState, which the dome does not
// have, so the dome counts here: a DomeCounter per queue and their sum, the
// body's queueOverflowCount.
//
// A queue is named here, watched once where it is created, and reported with
// its depth by GET /api/health/detail. A later queue adds its id and its name.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "dome_health.h"

// QueueHandle_t is a pointer to this (freertos/queue.h), so this header needs
// no FreeRTOS include.
struct QueueDefinition;

enum class DomeQueueId : uint8_t {
    kOwnerRequests,  // the owner loop's requests (owner_loop.h)
    kNetEvents,      // the WiFi events the network task takes (dome_net.h)
    kCount
};

constexpr size_t kDomeQueueCount = (size_t)DomeQueueId::kCount;

// Where a queue is created, once: what its depth is read from.
void domeQueueWatch(DomeQueueId id, QueueDefinition* queue, uint32_t capacity);

// A message the queue had no room for. Any task and any callback, the WiFi
// event task's included: it only counts, with no lock, no heap and no log.
void domeQueueDrop(DomeQueueId id);

// Logs the queues that dropped since the last call: a WARN the first time,
// then at most every 5 s per queue (queueDropShouldLog()). Called from one task
// only, the health refresh (health.h), so no caller's stack carries a log line.
void domeQueueLogDrops(uint32_t nowMs);

struct DomeQueueReading {
    const char* id;
    uint32_t depth;     // waiting now
    uint32_t capacity;  // 0 while not watched yet
    DomeCounter drops;
};

void domeQueueRead(DomeQueueReading (&out)[kDomeQueueCount]);

// Drops on every queue since start.
uint32_t domeQueueOverflowCount();
