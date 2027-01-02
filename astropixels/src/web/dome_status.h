// =============================================================================
// astropixels/src/web/dome_status.h
//
// GET /api/status on the dome: one document written into one fixed buffer,
// never built as a JSON tree. The memory and web keys carry the body's names
// and meanings (src/web/status_json.cpp), so one page part and one set of tools
// read both firmwares (ADR 0072 point 10); `firmware` sits beside
// `firmwareVersion` because the bench soak schema keys on it.
//
// The WiFi keys (astropixels/src/net/wifi_rules.h DomeWifiStatus) are the
// body's too: flat wifiConnected, wifiClientConnected and wifiRssi mean what
// they mean on the body, so the bench tools read the dome as they read it.
// No key carries a password.
//
// The link keys (astropixels/src/link/link_rules.h DomeLinkStatus) say how the
// dome reaches the body: link.transport, the body's address and where it came
// from, and fixed counters, never one per line; wifiShare counts the WiFi
// shares from the body stored and dropped.
//
// The buffer is sized from the worst case of every key at its longest, plus
// room kept for the keys later dome changes add: the health counters, and the
// estop and sleep keys. test_dome_status_fit fills every key at its longest and
// checks the fit.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../health/judge.h"
#include "../link/link_rules.h"
#include "../net/wifi_rules.h"
#include "version_stamp.h"

// What the last firmware upload came to, as `uploadOutcome` names it.
enum class DomeUploadOutcome : uint8_t { kNone, kComplete, kOversize, kFailed, kNoImage, kWrongFirmware };

const char* domeUploadOutcomeWord(DomeUploadOutcome outcome);

// Everything the document carries, read in one pass before a byte is written.
struct DomeStatusInputs {
    const char* firmwareVersion;  // at most STATUS_VERSION_STAMP_MAX - 1 characters are written
    uint32_t uptimeMs;
    const char* resetReason;      // resetReasonName() (include/reset_reason.h)

    // The Internal Data Heap and the Buffer Reading (include/heap_reading.h).
    uint32_t heapFree;
    uint32_t heapMin;
    uint32_t heapLargestBlock;
    uint32_t heapLargest8bit;
    uint32_t failedAllocs;

    int httpSocketsOpen;

    // The event stream (include/web_event_stream.h): open now, the most at
    // once, evicted by the send deadline, refused at the cap.
    uint32_t sseClients;
    uint32_t sseClientsPeak;
    uint32_t sseEvicted;
    uint32_t refusedSseCap;

    // The web server's protections (include/web_admission.h,
    // include/web_response_deadline.h).
    uint32_t refusedHeapFloor;
    uint32_t refusedHeapFloorDiag;
    uint32_t tcpAcceptRejectRate;
    uint32_t tcpAcceptRejectHeap;
    uint32_t refusedInflightCap;
    uint32_t busyRecoveryPagesServed;
    uint32_t responseDeadlineClosures;
    // The smallest Buffer Reading a connection was accepted at;
    // UINT32_MAX before the first, written as -1 as on the body.
    uint32_t acceptMinLargestBlockSeen;

    // POSTs the Origin rule refused (astropixels/src/web/dome_origin.h):
    // web.originRefused.
    uint32_t originRefused;

    DomeUploadOutcome uploadOutcome;

    // The self-proving update (astropixels/src/update/dome_update.h).
    const char* updateState;      // pending, proven or unknown
    const char* previousVersion;  // at most STATUS_VERSION_STAMP_MAX - 1 characters are written
    bool canGoBack;

    // The owner loop (astropixels/src/owner_loop.h).
    uint32_t loopMaxMs;
    uint32_t loopOverruns;

    // The dome's WiFi (astropixels/src/net/dome_net.h).
    DomeWifiStatus wifi;

    // protoR2link (astropixels/src/link/dome_link.h).
    DomeLinkStatus link;

    // The judged health summary (astropixels/src/health/health.h):
    // healthWorst and healthCodes, left out until the first judging rather
    // than written as ok.
    DomeHealthSummary health;
};

// Room kept in the buffer for keys later changes add, so none of them has to
// resize it: the health counters, and the estop and asleep keys. Proposal
// figures from the dome's plan; the health share is a cap. web.originRefused
// is the first health counter, so its widest, 35 B, came out of the 450 B
// kept for them. acceptMinLargestBlockSeen, healthWorst and healthCodes
// (#640) take at most kDomeStatusHealthKeysBytes of the 415 B left, and the
// rest stays kept.
constexpr size_t kDomeStatusHealthRoomBytes = 415;
constexpr size_t kDomeStatusHealthKeysBytes =
    sizeof(",\"acceptMinLargestBlockSeen\":-2147483648") - 1 + sizeof(",\"healthWorst\":\"fail\"") - 1 +
    sizeof(",\"healthCodes\":[]") - 1 + kDomeHealthCodesMax * (kDomeHealthCodeNameMax + 2) +
    (kDomeHealthCodesMax - 1);
static_assert(kDomeStatusHealthKeysBytes <= kDomeStatusHealthRoomBytes, "the health keys fit the room kept");
constexpr size_t kDomeStatusReservedHealthBytes = kDomeStatusHealthRoomBytes - kDomeStatusHealthKeysBytes;
constexpr size_t kDomeStatusReservedSleepEstopBytes = sizeof(",\"estop\":false,\"asleep\":false") - 1;

// The widest document with the link keys is 1,701 B; with the room kept it
// needs 2,180 B, over the 2,048 B this was before them. The 256 B added cost
// 512 B of static RAM: the event stream task's document and the web request
// scratch are each this size. link.txDropped and wifiShare (#639) add 80 B at
// their widest: 2,260 B with the room kept, inside the 2,304 B, and still so
// with web.originRefused (#658), taken from the health room.
constexpr size_t kDomeStatusJsonBytes = 2304;

// Writes the document into out. False, with out holding an empty string, when
// it would not fit - never a truncated document.
bool domeStatusFormat(char* out, size_t outSize, const DomeStatusInputs& in);
