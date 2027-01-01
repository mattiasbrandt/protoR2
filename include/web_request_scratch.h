// =============================================================================
// include/web_request_scratch.h
//
// The body's web request scratch (#428): which types its handlers keep in the
// one shared per-request store, and so how large that store is on the body.
// How the store is claimed, and why sharing it is safe, is the shared
// mechanism's (include/web_request_scratch_store.h); the body's store is
// defined in src/web/web_request_scratch_layout.cpp.
//
// Usage, in a handler:
//
//     WebRequestScratch<ConfigApplyResult> scratch;
//     if (!scratch) {
//         webSendJsonError(req, 500, "request scratch unavailable");
//         return;
//     }
//     ConfigApplyResult& result = *scratch;
// =============================================================================
#pragma once

#include <stddef.h>

#include "api_audio_category_range_apply.h"
#include "api_audio_mood_map_apply.h"
#include "api_audio_tracks_apply.h"
#include "api_config_apply.h"
#include "api_console.h"
#include "api_rc_map_apply.h"
#include "api_status.h"
#include "api_wifi_apply.h"
#include "sequence_run_evidence.h"
#include "status_json.h"
#include "web_request_scratch_store.h"

// GET /api/rc/map's body. The map holds at most kRcMapMaxEntries entries of
// source/channel/action plus an optional Marcduino payload, a Reaction's two
// numbers, and for an entry the droid does not read its refusal as data (ADR
// 0070). The widest is measured by test_api_rc_map_json; 3 KB clears it.
constexpr size_t RC_MAP_JSON_BODY_BYTES = 3072;

// Every type a handler keeps in the scratch. The store is as large as the
// largest of them on the chip being built, so a type that grows past the
// others grows the store rather than overrunning it; one that is not listed
// here fails to compile at its WebRequestScratch<> below.
union WebRequestScratchLayout {
    ConsoleWebScratch console;                                 // POST /api/console
    ConfigApplyResult configApply;                             // POST /api/config
    WebScratchText<STATUS_JSON_BUFFER_BYTES> statusBody;       // GET /api/status
    WebScratchText<HEALTH_JSON_BUFFER_BYTES> healthBody;       // GET /api/health
    SeqRunEvidence seqLastRun;                                 // GET /api/seq/last-run
    WebScratchText<RC_MAP_JSON_BODY_BYTES> rcMapBody;          // GET /api/rc/map
    RcMapApplyResult rcMapApply;                               // POST /api/rc/map
    WifiApplyResult wifiApply;                                 // POST /api/wifi
    AudioMoodMapApplyResult audioMoodMapApply;                 // POST /api/audio/mood-map
    AudioTracksApplyResult audioTracksApply;                   // POST /api/audio/tracks
    AudioCategoryRangeApplyResult audioCategoryRangeApply;     // POST /api/audio/category-range

    // Never constructed: the union only sizes and aligns the store. Its
    // members have constructors of their own, which would otherwise delete
    // the union's.
    WebRequestScratchLayout() = delete;
};

// Holds the body's store for one handler's request, as a T (see the class in
// include/web_request_scratch_store.h).
template <typename T>
using WebRequestScratch = WebRequestScratchOf<T, WebRequestScratchLayout>;
