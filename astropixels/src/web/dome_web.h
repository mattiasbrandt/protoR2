// =============================================================================
// astropixels/src/web/dome_web.h
//
// What the dome's handlers share: their request scratch and their answer.
// =============================================================================
#pragma once

#include "dome_result.h"
#include "dome_status.h"
#include "web_request.h"
#include "web_request_scratch_store.h"

// The types the dome's handlers keep in the web request scratch
// (include/web_request_scratch_store.h), and so the size of the dome's store.
union DomeRequestScratchLayout {
    WebScratchText<kDomeStatusJsonBytes> statusBody;  // GET /api/status

    // Never constructed: the union only sizes and aligns the store.
    DomeRequestScratchLayout() = delete;
};

template <typename T>
using DomeRequestScratch = WebRequestScratchOf<T, DomeRequestScratchLayout>;

// Answers with one of the seven words, status 200 (include/dome_result.h).
inline void domeReply(WebRequest& req, DomeResult result, DomeWhy why = DomeWhy::kNone) {
    char body[kDomeResultJsonMax];
    domeResultFormat(body, sizeof(body), result, why);
    req.send(kDomeResultStatus, "application/json", body);
}
