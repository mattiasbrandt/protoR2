// =============================================================================
// src/web/web_request_scratch_layout.cpp
//
// The body's web request scratch store, sized by the body's layout
// (include/web_request_scratch.h). The claim check is shared
// (src/web/web_request_scratch.cpp).
// =============================================================================

#include "web_request_scratch.h"

namespace {

// Static, not heap: it is claimed on every request that uses it, and a
// per-request allocation of the largest handler's buffer on a fragmenting
// heap is the failure this store exists to make cheaper, not more likely.
alignas(WebRequestScratchLayout) unsigned char s_store[sizeof(WebRequestScratchLayout)];

}  // namespace

void* webRequestScratchStorage() {
    return s_store;
}
