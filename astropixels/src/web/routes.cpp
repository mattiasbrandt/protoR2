// =============================================================================
// astropixels/src/web/routes.cpp
//
// The dome's routes (routes.h), on the shared web server (ADR 0021, ADR 0072):
// the same backend, admission, deadlines and upload handling as the body, so a
// fix to one reaches both images. Every POST goes through the Origin rule
// (dome_origin.h) before it acts.
//
//   GET  /api/status        the snapshot, in the body's field names
//   GET  /api/events        the status and log as an event stream (events.h)
//   GET  /api/identity      what this firmware is and what it can drive
//   GET  /api/logs          the Log Ring as plain text (src/web/api_logs.cpp)
//   POST /api/reboot        restart
//   POST /api/update/revert Go back to the firmware in the other slot
//   POST /upload/firmware   a new firmware image, field `firmware`
//   GET  /api/wifi          the saved network, never a password (net/wifi_routes.h)
//   POST /api/wifi          save the network: mode, ssid, password, apPassword, bodyIp
//   GET  /api/wifi/scan     the networks the dome can see
//   POST /api/cmd           one MarcDuino line, field `cmd` (link/cmd_route.h)
//   GET  /, the pages, /body/...   the embedded web (dome_pages.h)
//
// No route returns a password (ADR 0072 point 13).
// =============================================================================

#include "routes.h"

#include <Arduino.h>
#include <Update.h>
#include <esp_system.h>
#include <stdio.h>

#include "../link/cmd_route.h"
#include "../link/dome_link.h"
#include "../net/dome_net.h"
#include "../net/wifi_routes.h"
#include "../owner_loop.h"
#include "../update/dome_update.h"
#include "api_logs.h"
#include "api_upload.h"
#include "dome_origin.h"
#include "dome_pages.h"
#include "dome_web.h"
#include "events.h"
#include "failed_alloc_tracker.h"
#include "heap_reading.h"
#include "reset_reason.h"
#include "web_admission.h"
#include "web_event_stream.h"
#include "web_response_deadline.h"
#include "web_restart.h"

#ifndef PA_FIRMWARE_VERSION
#define PA_FIRMWARE_VERSION "v0.0.0-dev"
#endif

namespace {

// The identity document: fixed text around the version and the shared list.
constexpr size_t kDomeIdentityJsonMax = 384;

// How long after its answer a requested restart waits, so the answer reaches
// the browser first.
constexpr uint32_t kDomeRebootDelayMs = 500;

// A foreign-origin upload, refused at its first chunk: its body is drained and
// ignored, and the completion answers 403. Written and read only on the web
// server task.
bool s_uploadRefused = false;
// An upload refused at its first chunk because this image is still pending or
// the slots were switched this start (domeUpdateUploadRefused()). Latched at
// the first chunk and answered from the completion, never read again there:
// the proof can turn the image proven mid-upload, and the shared handler would
// then see a body that reached it with no chunk. Web server task only.
bool s_uploadBusy = false;

DomeUploadOutcome domeUploadOutcome(UploadOutcome outcome) {
    switch (outcome) {
        case UploadOutcome::kComplete:
            return DomeUploadOutcome::kComplete;
        case UploadOutcome::kRejectedOversize:
            return DomeUploadOutcome::kOversize;
        case UploadOutcome::kNoImage:
            return DomeUploadOutcome::kNoImage;
        case UploadOutcome::kWrongFirmware:
            return DomeUploadOutcome::kWrongFirmware;
        case UploadOutcome::kFailed:
        case UploadOutcome::kBodyNotParsed:
            return DomeUploadOutcome::kFailed;
        case UploadOutcome::kInProgress:
        default:
            return DomeUploadOutcome::kNone;
    }
}

uint32_t nowMs() {
    return millis();
}

const DomeNetPort kDomeNetPort = {domeNetViewRead, domeNetScanRead, domeNetScanRequest,
                                  domeNetSaveAndJoin, nowMs};

void wifiPostAct(WebRequest& req) {
    domeWifiPost(req, kDomeNetPort);
}

// The request seam carries no sender address (include/web_request.h), so no
// POST /api/cmd line counts as from the linked body: the safe side of
// domeLineFromBody(), never an assumed yes.
uint32_t cmdSenderUnknown(WebRequest&) {
    return 0;
}

const DomeCmdPort kDomeCmdPort = {cmdSenderUnknown, domeLinkSubmitFromWeb, domeLinkCountBadCmd};

void cmdPostAct(WebRequest& req) {
    domeCmdPost(req, kDomeCmdPort);
}

bool originAllowed(WebRequest& req) {
    char ip[kDomeIpTextMax];
    domeNetworkCurrentIp(ip, sizeof(ip));
    return domeRequestOriginAllowed(req, ip);
}

void refuseForeignOrigin(WebRequest& req) {
    char body[kDomeResultJsonMax];
    domeResultFormat(body, sizeof(body), DomeResult::kBlocked, DomeWhy::kNotFromBody);
    req.send(403, "application/json", body);
}

// Asks the owner loop directly rather than through requestSystemRestart(),
// so a restart the loop's queue did not take answers `busy`, not `ok`.
void rebootAct(WebRequest& req) {
    domeReply(req, domeOwnerRequestRestart(kDomeRebootDelayMs) ? DomeResult::kOk : DomeResult::kBusy);
}

// The slots are switched before the answer; the restart follows it.
void revertAct(WebRequest& req) {
    switch (domeUpdateRevert()) {
        case DomeRevert::kBusy:
            domeReply(req, DomeResult::kBusy);
            return;
        case DomeRevert::kNoPreviousVersion:
            domeReply(req, DomeResult::kBlocked, DomeWhy::kNoPreviousVersion);
            return;
        case DomeRevert::kBootOther:
        case DomeRevert::kRollBack:
        case DomeRevert::kRestartAgain:
            domeReply(req, DomeResult::kOk);
            // Already switched: any later restart goes back, so a full queue
            // is said in the log rather than undone, and a second press asks
            // again (kRestartAgain) without writing otadata twice.
            requestSystemRestart(kDomeRebootDelayMs);
            return;
    }
}

}  // namespace

void domeStatusInputsRead(DomeStatusInputs* out) {
    DomeLoopSnapshot loop = {};
    domeOwnerSnapshotRead(&loop);
    const HeapInternalDataReading heap = heapReadInternalData();

    DomeStatusInputs& in = *out;
    in = {};
    in.firmwareVersion = PA_FIRMWARE_VERSION;
    in.uptimeMs = millis();
    in.resetReason = resetReasonName(esp_reset_reason());
    in.heapFree = heap.free;
    in.heapMin = heap.minEver;
    in.heapLargestBlock = heap.largest;
    in.heapLargest8bit = heapReadBufferLargest();
    in.failedAllocs = failedAllocTrackerCount();
    in.httpSocketsOpen = g_webSocketsOpen;
    in.sseClients = (uint32_t)webEventStreamClientCount();
    in.sseClientsPeak = g_webSseClientsPeak;
    in.sseEvicted = g_webSseEvicted;
    in.refusedSseCap = g_webRefusedSseCap;
    in.refusedHeapFloor = g_webRefusedHeapFloor;
    in.refusedHeapFloorDiag = g_webRefusedHeapFloorDiag;
    in.tcpAcceptRejectRate = g_webAcceptRejectRate;
    in.tcpAcceptRejectHeap = g_webAcceptRejectHeap;
    in.refusedInflightCap = g_webRefusedInflightCap;
    in.busyRecoveryPagesServed = g_webBusyRecoveryPagesServed;
    in.responseDeadlineClosures = g_webResponseDeadlineClosures;
    in.uploadOutcome = domeUploadOutcome(uploadLastFirmwareOutcome());
    DomeUpdateStatus update = {};
    domeUpdateStatusRead(&update);
    in.updateState = update.state;
    in.previousVersion = update.previousVersion;
    in.canGoBack = update.canGoBack;
    in.loopMaxMs = loop.loopMaxMs;
    in.loopOverruns = loop.loopOverruns;
    domeNetStatusRead(&in.wifi);
    domeLinkStatusRead(&in.link);
}

void domeHandleStatusGet(WebRequest& req) {
    DomeRequestScratch<WebScratchText<kDomeStatusJsonBytes>> scratch;
    if (!scratch) {
        char body[kDomeResultJsonMax];
        domeResultFormat(body, sizeof(body), DomeResult::kBusy, DomeWhy::kNone);
        req.send(500, "application/json", body);
        return;
    }

    DomeStatusInputs in;
    domeStatusInputsRead(&in);
    char* body = scratch->text;
    if (!domeStatusFormat(body, sizeof(scratch->text), in)) {
        char refusal[kDomeResultJsonMax];
        domeResultFormat(refusal, sizeof(refusal), DomeResult::kTooLong, DomeWhy::kNone);
        req.send(500, "application/json", refusal);
        return;
    }
    req.send(200, "application/json", body);
}

void domeHandleIdentityGet(WebRequest& req) {
    char body[kDomeIdentityJsonMax];
    const int written = snprintf(
        body, sizeof(body),
        "{\"board\":\"astropixels\",\"firmware\":\"protor2astropixels\",\"version\":\"%.*s\","
        "\"provides\":[\"panels\",\"holos\",\"lights\"],\"shared\":%s}",
        (int)(STATUS_VERSION_STAMP_MAX - 1), PA_FIRMWARE_VERSION, kDomeSharedModulesJson);
    if (written <= 0 || (size_t)written >= sizeof(body)) {
        domeReply(req, DomeResult::kTooLong);
        return;
    }
    req.send(200, "application/json", body);
}

void domeHandleRebootPost(WebRequest& req) {
    char ip[kDomeIpTextMax];
    domeNetworkCurrentIp(ip, sizeof(ip));
    domePostGuarded(req, ip, rebootAct);
}

void domeHandleRevertPost(WebRequest& req) {
    char ip[kDomeIpTextMax];
    domeNetworkCurrentIp(ip, sizeof(ip));
    domePostGuarded(req, ip, revertAct);
}

// The shared upload handler (src/web/api_upload.cpp) behind the Origin rule.
// The rule is read at the first chunk, before Update begins, so a refused
// upload never reaches the flash; its body is drained and ignored.
void domeHandleFirmwareUploadChunk(WebRequest& req, const char* filename, size_t index,
                                   const uint8_t* data, size_t len, bool final) {
    if (index == 0) {
        s_uploadRefused = !originAllowed(req);
        s_uploadBusy = !s_uploadRefused && domeUpdateUploadRefused();
    }
    if (s_uploadRefused || s_uploadBusy) {
        return;
    }
    handleFirmwareUploadChunk(req, filename, index, data, len, final);
    // Update running after the first chunk means the handler took the image
    // and began writing the other slot.
    if (index == 0 && Update.isRunning()) {
        domeUpdateNoteOtherSlotWritten();
    }
    // Latched from the flash write itself, not from the answer: end() has set
    // the new image to boot even if the answer then reports a failure.
    if (final && uploadFirmwareEnded()) {
        domeUpdateNoteSlotsSwitchedByUpload();
    }
}

void domeHandleFirmwareUploadDone(WebRequest& req) {
    // Read again here: a request that carried no chunk never set the flag.
    const bool refused = s_uploadRefused || !originAllowed(req);
    const bool busy = s_uploadBusy;
    s_uploadRefused = false;
    s_uploadBusy = false;
    if (refused) {
        refuseForeignOrigin(req);
        return;
    }
    if (busy) {
        char body[kDomeResultJsonMax];
        domeResultFormat(body, sizeof(body), DomeResult::kBusy, DomeWhy::kNone);
        req.send(503, "application/json", body);
        return;
    }
    handleFirmwareUploadDone(req);
}

void domeHandleWifiGet(WebRequest& req) {
    domeWifiGet(req, kDomeNetPort);
}

void domeHandleWifiPost(WebRequest& req) {
    char ip[kDomeIpTextMax];
    domeNetworkCurrentIp(ip, sizeof(ip));
    domePostGuarded(req, ip, wifiPostAct);
}

void domeHandleWifiScanGet(WebRequest& req) {
    domeWifiScanGet(req, kDomeNetPort);
}

// The body sends no Origin (an HTTPClient, not a browser), so its lines pass
// the rule, and every answer is status 200 but the rule's own 403.
void domeHandleCmdPost(WebRequest& req) {
    char ip[kDomeIpTextMax];
    domeNetworkCurrentIp(ip, sizeof(ip));
    domePostGuarded(req, ip, cmdPostAct);
}

void domeHandleNotFound(WebRequest& req) {
    domePageAnswer(req, kDomePages, kDomePageCount);
}

void webRegisterSeamRoutes() {
    webRegisterRoute("/api/status", WebMethod::kGet, domeHandleStatusGet);
    webRegisterRoute("/api/identity", WebMethod::kGet, domeHandleIdentityGet);
    webRegisterRoute("/api/events", WebMethod::kGet, domeHandleEventsGet);
    webRegisterRoute("/api/logs", WebMethod::kGet, handleLogsGet);
    webRegisterRoute("/api/reboot", WebMethod::kPost, domeHandleRebootPost);
    webRegisterRoute("/api/update/revert", WebMethod::kPost, domeHandleRevertPost);
    webRegisterRoute("/api/wifi", WebMethod::kGet, domeHandleWifiGet);
    webRegisterRoute("/api/wifi", WebMethod::kPost, domeHandleWifiPost);
    webRegisterRoute("/api/wifi/scan", WebMethod::kGet, domeHandleWifiScanGet);
    webRegisterRoute("/api/cmd", WebMethod::kPost, domeHandleCmdPost);
    webRegisterUploadRoute("/upload/firmware", domeHandleFirmwareUploadChunk,
                           domeHandleFirmwareUploadDone);
    // Last: the embedded web and every miss.
    webRegisterNotFoundRoute(domeHandleNotFound);
}
