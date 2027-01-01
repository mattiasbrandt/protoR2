// =============================================================================
// astropixels/src/web/events.cpp
//
// GET /api/events: admission (events.h). The stream task is events_task.cpp.
// =============================================================================

#include "events.h"

#include <atomic>

#include "dome_result.h"
#include "logging.h"
#include "web_event_stream.h"

static const char* TAG = "WebEvents";

namespace {

std::atomic<bool> s_statusRequested{false};

void refuseBusy(WebRequest& req) {
    char body[kDomeResultJsonMax];
    domeResultFormat(body, sizeof(body), DomeResult::kBusy, DomeWhy::kNone);
    req.send(503, "application/json", body);
}

}  // namespace

// The cap is checked here, before the upgrade, as the body's handler does
// (src/web/api_events.cpp): a stream turned away never had a response head
// written or a connection registered.
void domeHandleEventsGet(WebRequest& req) {
    if (webEventStreamClientCount() >= kDomeEventStreamsMax) {
        g_webRefusedSseCap = g_webRefusedSseCap + 1u;
        PA_LOG_WARN(TAG, "event stream cap (%u) reached; refusing new client",
                    (unsigned)kDomeEventStreamsMax);
        refuseBusy(req);
        return;
    }
    if (!req.beginEventStream()) {
        PA_LOG_WARN(TAG, "event stream could not be started");
        refuseBusy(req);
        return;
    }
    domeEventsRequestStatus();
}

void domeEventsRequestStatus() {
    s_statusRequested.store(true);
}

bool domeEventsTakeStatusRequest() {
    return s_statusRequested.exchange(false);
}
