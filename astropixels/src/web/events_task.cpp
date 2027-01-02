// =============================================================================
// astropixels/src/web/events_task.cpp
//
// The GET /api/events stream task (events.h). It reads the snapshot and the
// Log Ring and writes to the open streams; it never touches an output. It is
// started from setup() whether or not the network is up, as the body starts
// its own, and idles while no stream is open. It also refreshes the judged
// health summary once a second, stream or not (astropixels/src/health/health.h).
// =============================================================================

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "../dome_log.h"
#include "../health/health.h"
#include "../net/dome_net.h"
#include "../owner_loop.h"
#include "../update/dome_ota.h"
#include "dome_status.h"
#include "events.h"
#include "log_buffer.h"
#include "logging.h"
#include "routes.h"
#include "web_event_stream.h"

static const char* TAG = "WebEvents";

// The stream registry (src/web/web_request_psychic.cpp) is sized by this, so a
// third stream is refused by the registry too, and the dome pays for two slots.
static_assert(PA_ADMISSION_MAX_SSE_CLIENTS == kDomeEventStreamsMax,
              "the dome's build sets the stream registry to its own cap");

namespace {


// Log lines sent per tick at most, so a burst cannot hold the status back.
constexpr size_t kDomeLogLinesPerTick = 8;

// What a status is judged changed by: the owner loop's snapshot, the update,
// the last upload, the network, the body link's transport, peer and address,
// and the health summary's worst state, damped at its source (health.h
// domeHealthEdges()). Never the uptime, the heap, the signal or a counter.
struct DomeStatusEdges {
    uint32_t loopChanges;
    uint32_t netChanges;
    uint32_t linkChanges;
    uint32_t healthEdges;
    const char* updateState;
    bool canGoBack;
    DomeUploadOutcome uploadOutcome;
};

bool edgesDiffer(const DomeStatusEdges& a, const DomeStatusEdges& b) {
    return a.loopChanges != b.loopChanges || a.netChanges != b.netChanges || a.linkChanges != b.linkChanges ||
           a.healthEdges != b.healthEdges || a.updateState != b.updateState ||
           a.canGoBack != b.canGoBack || a.uploadOutcome != b.uploadOutcome;
}

// The task's own: one status document and one log line, never a JSON tree.
char s_body[kDomeStatusJsonBytes];
char s_line[LOG_LINE_MAX];

// The payload goes out verbatim after "data: ", so a line break inside a log
// line would end the event early and start new fields.
void flattenLine(char* line) {
    for (char* c = line; *c != '\0'; c++) {
        if (*c == '\r' || *c == '\n') {
            *c = ' ';
        }
    }
}

void eventsTask(void*) {
    DomeStatusEventClock clock = {};
    DomeStatusEdges sent = {};
    bool requested = false;
    bool overflowWarned = false;
    uint32_t logCursor = 0;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(kDomeEventsTickMs));
        // First, before either exit below: GET /api/status reads this summary
        // whether or not a stream is open or a push is running.
        domeHealthRefresh(millis());
        requested = domeEventsTakeStatusRequest() || requested;
        // A push holds the flash and the network; the stream waits it out.
        if (domeOtaActive()) {
            continue;
        }
        if (webEventStreamClientCount() == 0) {
            clock.sent = false;
            requested = false;
            continue;
        }
        const uint32_t nowMs = millis();

        DomeStatusInputs in;
        domeStatusInputsRead(&in);
        DomeLoopSnapshot loop = {};
        domeOwnerSnapshotRead(&loop);
        DomeNetView net;
        domeNetViewRead(&net);
        const DomeStatusEdges edges = {loop.changes, net.changes, in.link.changes, domeHealthEdges(),
                                       in.updateState, in.canGoBack, in.uploadOutcome};
        if (domeStatusEventDue(clock, requested || edgesDiffer(edges, sent), nowMs)) {
            if (domeStatusFormat(s_body, sizeof(s_body), in)) {
                webEventStreamBroadcast("status", s_body, nowMs);
                overflowWarned = false;
            } else if (!overflowWarned) {
                PA_LOG_WARN(TAG, "status event did not fit its buffer; not sent");
                overflowWarned = true;
            }
            clock = {true, nowMs};
            sent = edges;
            requested = false;
        }

        for (size_t i = 0; i < kDomeLogLinesPerTick && domeLogNextLine(&logCursor, s_line, sizeof(s_line));
             i++) {
            flattenLine(s_line);
            webEventStreamBroadcast("log", s_line, nowMs);
        }
    }
}

}  // namespace

void domeEventsBegin() {
    if (xTaskCreatePinnedToCore(eventsTask, "WebEvents", kDomeEventsTaskStackBytes, nullptr, 1,
                                nullptr, 0) != pdPASS) {
        PA_LOG_ERROR(TAG, "the event stream task did not start; /api/events sends nothing");
    }
}
