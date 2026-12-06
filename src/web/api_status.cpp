// =============================================================================
// src/web/api_status.cpp
//
// Status and telemetry API endpoints, all on the WebRequest seam (ADR 0021).
//   GET /api/status  - JSON status snapshot
//   GET /api/health  - health telemetry
//   GET /api/wifi    - WiFi status
//   GET /api/serial  - serial port status
// =============================================================================

#include "api_status.h"

#include "api_json_response.h"  // webSendJsonError
#include "board_outputs.h"  // boardComponentLabel, runningBoardName
#include "config.h"
#include "drive_foot_member.h"  // driveActiveFootDriveMember() - the Foot Drive bound at boot
#include "log_buffer.h"
#include "logging.h"
#include "web_request.h"
#include "web_request_scratch.h"
#include "web_server.h"

// The gather step for each of these three lives in captureWifiStatusSnapshot/
// captureHealthSnapshot/captureDomeSerialLinkSnapshot (api_status_serializers.cpp)
// rather than here, so the Console module's status executors
// (src/console/console_module.cpp) read the exact same state through the
// exact same function instead of a second, driftable copy (ADR 0036).
static void buildWifiJson(char* buffer, size_t bufferSize) {
    WifiStatusSnapshot snap = {};
    captureWifiStatusSnapshot(&snap);
    formatWifiJson(buffer, bufferSize, snap.apSsid, snap.apIp, snap.staEnabled, snap.staConnected,
                   snap.staIp, snap.staSsid, snap.wifiRssi, snap.networkRecovery);
}

// What this board prints beside a connector, or "" where it declares none -
// never another board's legend (ADR 0033, #348).
static const char* printedLabel(const char* component) {
    const char* label = boardComponentLabel(runningBoardName(), component);
    return label != nullptr ? label : "";
}

static void buildSerialJson(char* buffer, size_t bufferSize) {
    DomeSerialLinkSnapshot snap = {};
    captureDomeSerialLinkSnapshot(&snap);
    // The drive lane is named after the Foot Drive bound at boot, not the
    // hoverboard it once always was (#546). Read once, no lock: the binding is
    // written in setup() before any task exists (include/drive_foot_member.h).
    const ComponentPartEntry* footDrive = driveActiveFootDriveMember().part;
    formatSerialJson(buffer, bufferSize, printedLabel("enable_drive"),
                     footDrive != nullptr ? footDrive->name : "", printedLabel("enable_audio"),
                     printedLabel("enable_protor2link"), snap.active, snap.heartbeatRx,
                     snap.heartbeatTx);
}

static void buildHealthJson(char* buffer, size_t bufferSize) {
    HealthSnapshot snap = {};
    captureHealthSnapshot(&snap);
    formatHealthJson(buffer, bufferSize, snap.estop, snap.sbusSignalLost, snap.sbusHwFailsafe,
                     snap.webControlEnabled, snap.wifiConnected, snap.wifiClientConnected,
                     snap.littleFsReady, snap.heapFree, snap.heapMin, snap.heapLargestBlock,
                     snap.heapLargest8bit, snap.allocBlocks, snap.httpSocketsOpen,
                     snap.sseClients, snap.wifiRssi, snap.uptimeMs, snap.resetReason);
}

// GET /api/wifi - active connection diagnostics, read by the WiFi page
// alongside the settings it saves through POST /api/wifi. Ported with the
// WiFi write route so that page works end to end on one stack.
void handleWifiGet(WebRequest& req) {
    // Worst case: apSsid/staSsid at WIFI_SSID_MAX_LEN (32), apIp/staIp at
    // 15 chars ("255.255.255.255"), plus fixed JSON literal overhead
    // (~130 bytes including the staSsid and networkRecovery fields). 256
    // bytes keeps headroom above the observed worst case.
    char body[256];
    buildWifiJson(body, sizeof(body));
    req.send(200, "application/json", body);
}

void handleStatusGet(WebRequest& req) {
    // In the web request scratch, not on the stack: 3 KB on an 8 KB server
    // task left too little headroom for the snprintf float-formatting frames
    // plus nested interrupt frames under network load (stack-watchpoint panic
    // proven by coredump). Not a static of its own either: the scratch is the
    // one store every handler's request-scoped buffer shares (#428).
    WebRequestScratch<WebScratchText<STATUS_JSON_BUFFER_BYTES>> scratch;
    if (!scratch) {
        webSendJsonError(req, 500, "request scratch unavailable");
        return;
    }
    char* body = scratch->text;
    if (!buildStatusJson(body, sizeof(scratch->text))) {
        PA_LOG_WARN("StatusAPI", "status payload overflowed; returning fallback payload");
    }
    req.send(200, "application/json", body);
}

// GET /api/serial - per-port status for the setup page's serial panel. The
// payload is a fixed set of literal port descriptions with the board's three
// labels, the bound Foot Drive's registry name, the dome link flag and two
// counters substituted, so it is bounded by the format string and the longest
// registry name rather than by device state. The worst case - firebeetle2's
// labels, "Hoverboard, hacked firmware" (27 chars, the longest part name) and
// both counters at ULONG_MAX - is 590 bytes plus the terminator (#546), so
// 768 bytes keeps headroom and fits a stack frame.
void handleSerialGet(WebRequest& req) {
    char body[768];
    buildSerialJson(body, sizeof(body));
    req.send(200, "application/json", body);
}

// GET /api/health - the small telemetry payload the shell polls, and (#225)
// the survival set the Console's system.status.health answers below the HTTP
// admission floor. HEALTH_JSON_BUFFER_BYTES (include/api_status.h) carries
// the worst-case sizing. The body lives in the web request scratch, not on
// the server task's stack: at 512 bytes it outgrew the 384-byte frame it had,
// and the scratch is the one store a handler's request-scoped buffer shares
// (#428), as handleStatusGet() above does.
void handleHealthGet(WebRequest& req) {
    WebRequestScratch<WebScratchText<HEALTH_JSON_BUFFER_BYTES>> scratch;
    if (!scratch) {
        webSendJsonError(req, 500, "request scratch unavailable");
        return;
    }
    char* body = scratch->text;
    buildHealthJson(body, sizeof(scratch->text));
    req.send(200, "application/json", body);
}
