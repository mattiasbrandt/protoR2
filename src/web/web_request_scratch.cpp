// =============================================================================
// src/web/web_request_scratch.cpp
//
// The web request scratch's claim check (include/web_request_scratch_store.h),
// shared by both firmwares. Each firmware's store is its own, sized by its
// own layout: the body's is src/web/web_request_scratch_layout.cpp.
// =============================================================================

#include "web_request_scratch_store.h"

#include "logging.h"

static const char* TAG = "WebScratch";

namespace {

// Written once, when the server task exists; read on every claim. Only the
// owner ever reads s_held or writes it, so it needs no lock.
volatile TaskHandle_t s_owner = nullptr;
bool s_held = false;

}  // namespace

void webRequestScratchBindOwner(TaskHandle_t owner) {
    s_owner = owner;
    s_held = false;
}

void* webRequestScratchClaim() {
    const TaskHandle_t caller = xTaskGetCurrentTaskHandle();
    if (s_owner == nullptr || caller != s_owner) {
        PA_LOG_ERROR(TAG, "claim refused: the caller is not the web server task");
        return nullptr;
    }
    if (s_held) {
        PA_LOG_ERROR(TAG, "claim refused: another handler holds the scratch");
        return nullptr;
    }
    s_held = true;
    return webRequestScratchStorage();
}

void webRequestScratchRelease() {
    s_held = false;
}
