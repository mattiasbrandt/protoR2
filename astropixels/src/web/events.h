// =============================================================================
// astropixels/src/web/events.h
//
// GET /api/events on the dome: its status and log as an event stream, for the
// body web's Dome Controller card and the live dome view (ADR 0072). The
// dome's own pages do not open it, so both of its streams stay free for the
// body's pages.
//
//   event: status   the /api/status document, written into one fixed buffer
//                   when the snapshot changes, at most twice a second and at
//                   least every 5 s
//   event: log      one new Log Ring line per event
//
// At most kDomeEventStreamsMax streams. A third answers 503 with `busy`, before
// any upgrade; a page turned away polls /api/status every 5 s instead. The
// stream itself is the body's (include/web_event_stream.h): the same 250 ms
// send deadline, and a client that stops reading is evicted rather than
// waited on.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "web_request.h"

constexpr size_t kDomeEventStreamsMax = 2;
constexpr uint32_t kDomeStatusEventMinGapMs = 500;
constexpr uint32_t kDomeStatusEventMaxGapMs = 5000;
// How often the stream task looks for something to send.
constexpr uint32_t kDomeEventsTickMs = 100;

// When the last status went out. sent is false until the first, and again
// whenever no stream is open, so a stream's first status is never held back.
struct DomeStatusEventClock {
    bool sent;
    uint32_t lastSentMs;
};

// Whether a status is due now. `changed` is an edge the stream task reads
// (events_task.cpp), never a compare of the document: it carries the uptime
// and the heap, which move on every read.
inline bool domeStatusEventDue(const DomeStatusEventClock& clock, bool changed, uint32_t nowMs) {
    if (!clock.sent) {
        return true;
    }
    const uint32_t gap = nowMs - clock.lastSentMs;
    return gap >= kDomeStatusEventMaxGapMs || (changed && gap >= kDomeStatusEventMinGapMs);
}

// GET /api/events.
void domeHandleEventsGet(WebRequest& req);

// A stream was admitted: the next tick sends it a status, inside the twice a
// second cap. Any task.
void domeEventsRequestStatus();
// Reads and clears the request. The stream task.
bool domeEventsTakeStatusRequest();

// The body's ESP32 WebEvents figure (include/task_stack_figures.h): the same
// work, a fixed document and a log line handed to webEventStreamBroadcast(),
// not yet measured for this task.
constexpr uint32_t kDomeEventsTaskStackBytes = 6144;

// setup(), whether or not the network is up: starts the stream task.
void domeEventsBegin();
