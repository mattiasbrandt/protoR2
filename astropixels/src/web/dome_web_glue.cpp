// =============================================================================
// astropixels/src/web/dome_web_glue.cpp
//
// What the shared web server files ask each firmware to define, for the dome.
// =============================================================================

#include "../owner_loop.h"
#include "dome_web.h"
#include "logging.h"
#include "web_restart.h"
#include "web_server_psychic.h"

// The pages are embedded in the firmware (dome_pages.h), so there is no
// filesystem to serve: every request no route claims reaches the not-found
// route, which serves the embedded web.
bool webLittleFsMounted() {
    return false;
}

// No filesystem by design, so its absence is not logged.
bool webFilesystemExpected() {
    return false;
}

// Static, not heap, for the same reason as the body's store
// (src/web/web_request_scratch_layout.cpp).
alignas(DomeRequestScratchLayout) unsigned char g_webRequestScratchStore[sizeof(DomeRequestScratchLayout)];

// The owner loop carries the restart out. A full queue is logged and the
// request dropped: the caller's answer has already gone, and the builder can
// ask again.
void requestSystemRestart(uint32_t delayMs) {
    if (!domeOwnerRequestRestart(delayMs)) {
        PA_LOG_ERROR("main", "restart request dropped: the owner loop's queue is full");
    }
}
