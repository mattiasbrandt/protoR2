// =============================================================================
// astropixels/src/health/detail.h
//
// GET /api/health/detail and GET /api/health on the dome (#640). Pure: the
// readings come in through a port (health_routes.cpp reads the device), so
// env:native sends the same bytes the dome does.
//
// /api/health/detail is every group the dome reports, under the body's names
// inside each group, sent in chunks with no whole-body buffer
// (include/web_json_slice_writer.h). sendChunked() asks for the body by offset
// and the filler re-walks all of it for each chunk, so the readings are copied
// once, before the answer starts, into this file's one static copy, and the
// filler reads nothing else: a live counter that gains a digit between chunks
// would shift every later byte. The web server task is the only caller, so one
// copy is enough. The signals are judged from that copy, at its time.
//
// /api/health is the body's HealthSnapshot keys that apply to the dome, in one
// small fixed buffer.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../owner_loop.h"
#include "failed_alloc_tracker.h"
#include "heap_reading.h"
#include "judge.h"
#include "queues.h"
#include "tasks.h"
#include "web_request.h"

// The web server's counters, under the body's GET /api/status names
// (src/web/status_json.cpp), and the refresh's note of the last refusal.
// The *LastMs fields are millis() of the last event, 0 for never; they go out
// as ages, -1 for never, as on the body.
struct DomeWebReading {
    int inflightRequests;
    int inflightRequestsPeak;
    uint32_t refusedInflightCap;
    uint32_t refusedHeapFloor;
    uint32_t refusedHeapFloorDiag;
    uint32_t busyRecoveryPagesServed;
    uint32_t tcpAcceptRejectHeap;
    uint32_t tcpAcceptRejectRate;
    uint32_t acceptRejectLastMs;
    uint32_t acceptGuardLastUs;
    uint32_t acceptGuardMaxUs;
    uint32_t acceptRejectLargestBlock;
    uint32_t acceptMinLargestBlockSeen;  // UINT32_MAX before the first connection
    uint32_t httpSocketsAccepted;
    int httpSocketsOpen;
    int httpSocketsOpenPeak;
    uint32_t httpSocketsUntracked;
    uint32_t httpRequestsServed;
    uint32_t responseDeadlineClosures;
    uint32_t responseDeadlineLastMs;
    uint32_t responseLastMs;
    uint32_t responseMaxMs;
    uint32_t sendRetriesWindow;
    uint32_t sendRetriesMemory;
    uint32_t sendRetryMaxMs;
    uint32_t sseClients;
    uint32_t sseClientsPeak;
    uint32_t refusedSseCap;
    uint32_t sseEvicted;
    uint32_t sseEvictLastMs;
    uint32_t originRefused;
    uint32_t lastRefusalMs;
    DomeWebRefusal lastRefusalBy;
};

// Everything the detail sends, read in one pass.
struct DomeHealthDetail {
    const char* firmwareVersion;
    uint32_t uptimeMs;  // when the copy was taken: every age and judgment is at this time
    const char* resetReason;

    HeapInternalDataReading heap;
    uint32_t heapLargest8bit;
    uint32_t allocBlocks;
    float fragRatio;
    FailedAllocReading failedAlloc;

    DomeLoopSnapshot loop;

    bool cpuRead;
    uint8_t cpuPct[2];

    DomeStackReading stacks[kDomeTaskCount];
    DomeQueueReading queues[kDomeQueueCount];
    uint32_t queueOverflowCount;

    DomeWebReading web;
};

struct DomeHealthPort {
    // Fills every field from the live sources.
    void (*read)(DomeHealthDetail* out);
};

// The core judge's reading of a detail copy.
DomeCoreReading domeHealthDetailCore(const DomeHealthDetail& detail);

// GET /api/health/detail: takes the copy through the port, has every source
// take its own, and sends.
void domeHealthDetailGet(WebRequest& req, const DomeHealthPort& port);

// The chunk filler behind it (WebResponseBodyFiller), over the last copy only.
size_t domeHealthDetailFill(uint8_t* out, size_t capacity, size_t offset);

// GET /api/health: the body's keys (include/api_status.h HealthSnapshot) that
// apply to the dome. No estop or asleep yet, no SBUS, no filesystem.
struct DomeHealthBrief {
    bool wifiConnected;
    bool wifiClientConnected;
    int wifiRssi;
    HeapInternalDataReading heap;
    uint32_t heapLargest8bit;
    uint32_t allocBlocks;
    int httpSocketsOpen;
    uint32_t sseClients;
    uint32_t uptimeMs;
    const char* resetReason;
};

// The body's buffer for the same answer.
constexpr size_t kDomeHealthJsonBytes = 512;

// False, with out empty, when it does not fit: never a cut document.
bool domeHealthBriefFormat(char* out, size_t outSize, const DomeHealthBrief& brief);
