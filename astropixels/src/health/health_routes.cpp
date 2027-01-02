// =============================================================================
// astropixels/src/health/health_routes.cpp
//
// The dome's health routes on the device (health_routes.h): the readings come
// from the platform here, the answers are detail.cpp's.
// =============================================================================

#include "health_routes.h"

#include <Arduino.h>
#include <esp_system.h>

#include "../net/dome_net.h"
#include "../owner_loop.h"
#include "../web/dome_origin.h"
#include "detail.h"
#include "dome_result.h"
#include "failed_alloc_tracker.h"
#include "health.h"
#include "heap_reading.h"
#include "queues.h"
#include "reset_reason.h"
#include "tasks.h"
#include "web_admission.h"
#include "web_event_stream.h"
#include "web_response_deadline.h"

#ifndef PA_FIRMWARE_VERSION
#define PA_FIRMWARE_VERSION "v0.0.0-dev"
#endif

namespace {

void readWeb(DomeWebReading& w, const DomeHealthRefreshFacts& facts) {
    w.inflightRequests = g_webInflightRequests;
    w.inflightRequestsPeak = g_webInflightRequestsPeak;
    w.refusedInflightCap = g_webRefusedInflightCap;
    w.refusedHeapFloor = g_webRefusedHeapFloor;
    w.refusedHeapFloorDiag = g_webRefusedHeapFloorDiag;
    w.busyRecoveryPagesServed = g_webBusyRecoveryPagesServed;
    w.tcpAcceptRejectHeap = g_webAcceptRejectHeap;
    w.tcpAcceptRejectRate = g_webAcceptRejectRate;
    w.acceptRejectLastMs = g_webAcceptRejectLastMs;
    w.acceptGuardLastUs = g_webAcceptGuardLastUs;
    w.acceptGuardMaxUs = g_webAcceptGuardMaxUs;
    w.acceptRejectLargestBlock = g_webAcceptRejectLargestBlock;
    w.acceptMinLargestBlockSeen = g_webAcceptMinLargestBlockSeen;
    w.httpSocketsAccepted = g_webSocketsAccepted;
    w.httpSocketsOpen = g_webSocketsOpen;
    w.httpSocketsOpenPeak = g_webSocketsOpenPeak;
    w.httpSocketsUntracked = g_webSocketsUntracked;
    w.httpRequestsServed = g_webRequestsServed;
    w.responseDeadlineClosures = g_webResponseDeadlineClosures;
    w.responseDeadlineLastMs = g_webResponseDeadlineLastMs;
    w.responseLastMs = g_webResponseLastMs;
    w.responseMaxMs = g_webResponseMaxMs;
    w.sendRetriesWindow = g_webSendRetriesWindow;
    w.sendRetriesMemory = g_webSendRetriesMemory;
    w.sendRetryMaxMs = g_webSendRetryMaxMs;
    w.sseClients = (uint32_t)webEventStreamClientCount();
    w.sseClientsPeak = g_webSseClientsPeak;
    w.refusedSseCap = g_webRefusedSseCap;
    w.sseEvicted = g_webSseEvicted;
    w.sseEvictLastMs = g_webSseEvictLastMs;
    w.originRefused = domeOriginRefusedCount();
    w.lastRefusalMs = facts.webLastRefusalMs;
    w.lastRefusalBy = facts.webLastRefusalBy;
}

void readDetail(DomeHealthDetail* out) {
    DomeHealthDetail& d = *out;
    d = {};
    d.firmwareVersion = PA_FIRMWARE_VERSION;
    d.uptimeMs = millis();
    d.resetReason = resetReasonName(esp_reset_reason());

    d.heap = heapReadInternalData();
    d.heapLargest8bit = heapReadBufferLargest();
    HeapInternalDataInfo info = {};
    heapReadInternalDataInfo(&info);
    d.allocBlocks = info.allocatedBlocks;
    d.fragRatio = heapInternalDataFragRatio(d.heap);
    failedAllocTrackerRead(&d.failedAlloc);

    domeOwnerSnapshotRead(&d.loop);

    DomeHealthRefreshFacts facts = {};
    domeHealthRefreshFactsRead(&facts);
    d.cpuRead = facts.cpuRead;
    d.cpuPct[0] = facts.cpuPct[0];
    d.cpuPct[1] = facts.cpuPct[1];

    domeHealthReadStacks(d.stacks);
    domeQueueRead(d.queues);
    d.queueOverflowCount = domeQueueOverflowCount();
    readWeb(d.web, facts);
}

const DomeHealthPort kDomeHealthPort = {readDetail};

}  // namespace

void domeHandleHealthGet(WebRequest& req) {
    DomeWifiStatus wifi = {};
    domeNetStatusRead(&wifi);
    HeapInternalDataInfo info = {};
    heapReadInternalDataInfo(&info);

    DomeHealthBrief brief = {};
    brief.wifiConnected = wifi.wifiConnected;
    brief.wifiClientConnected = wifi.wifiClientConnected;
    brief.wifiRssi = wifi.rssi;
    brief.heap = heapReadInternalData();
    brief.heapLargest8bit = heapReadBufferLargest();
    brief.allocBlocks = info.allocatedBlocks;
    brief.httpSocketsOpen = g_webSocketsOpen;
    brief.sseClients = (uint32_t)webEventStreamClientCount();
    brief.uptimeMs = millis();
    brief.resetReason = resetReasonName(esp_reset_reason());

    char body[kDomeHealthJsonBytes];
    if (!domeHealthBriefFormat(body, sizeof(body), brief)) {
        char refusal[kDomeResultJsonMax];
        domeResultFormat(refusal, sizeof(refusal), DomeResult::kTooLong, DomeWhy::kNone);
        req.send(500, "application/json", refusal);
        return;
    }
    req.send(200, "application/json", body);
}

void domeHandleHealthDetailGet(WebRequest& req) {
    domeHealthDetailGet(req, kDomeHealthPort);
}
