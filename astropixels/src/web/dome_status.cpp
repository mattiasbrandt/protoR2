// =============================================================================
// astropixels/src/web/dome_status.cpp
//
// The dome's status document (dome_status.h). Pure: the handler in
// routes.cpp reads the platform and hands the values in.
// =============================================================================

#include "dome_status.h"

#include <stdint.h>
#include <stdio.h>

#include "dome_json.h"

const char* domeUploadOutcomeWord(DomeUploadOutcome outcome) {
    switch (outcome) {
        case DomeUploadOutcome::kComplete:
            return "complete";
        case DomeUploadOutcome::kOversize:
            return "oversize";
        case DomeUploadOutcome::kFailed:
            return "failed";
        case DomeUploadOutcome::kNoImage:
            return "no image";
        case DomeUploadOutcome::kWrongFirmware:
            return "wrong firmware";
        case DomeUploadOutcome::kNone:
        default:
            return "none";
    }
}

namespace {

// The keys #640 adds, last and together, then the closing brace:
// acceptMinLargestBlockSeen in the body's signed form, and the summary once it
// has been judged.
bool appendHealthKeys(char* out, size_t outSize, const DomeStatusInputs& in) {
    const long minSeen =
        in.acceptMinLargestBlockSeen == UINT32_MAX ? -1L : (long)(int32_t)in.acceptMinLargestBlockSeen;
    int n = snprintf(out, outSize, ",\"acceptMinLargestBlockSeen\":%ld", minSeen);
    size_t used = n > 0 ? (size_t)n : 0;
    if (n <= 0 || used >= outSize) {
        return false;
    }
    if (in.health.judged) {
        n = snprintf(out + used, outSize - used, ",\"healthWorst\":\"%s\",\"healthCodes\":[",
                     domeHealthStateWord(in.health.worst));
        if (n <= 0 || used + (size_t)n >= outSize) {
            return false;
        }
        used += (size_t)n;
        for (uint8_t i = 0; i < in.health.codeCount && i < kDomeHealthCodesMax; i++) {
            n = snprintf(out + used, outSize - used, "%s\"%s\"", i == 0 ? "" : ",",
                         domeHealthCodeName(in.health.codes[i]));
            if (n <= 0 || used + (size_t)n >= outSize) {
                return false;
            }
            used += (size_t)n;
        }
        n = snprintf(out + used, outSize - used, "]");
        if (n <= 0 || used + (size_t)n >= outSize) {
            return false;
        }
        used += (size_t)n;
    }
    n = snprintf(out + used, outSize - used, "}");
    return n > 0 && used + (size_t)n < outSize;
}

}  // namespace

bool domeStatusFormat(char* out, size_t outSize, const DomeStatusInputs& in) {
    if (out == nullptr || outSize == 0) {
        return false;
    }
    char wifiSsid[kDomeSsidMax * kDomeJsonEscapeMax + 3];
    char wifiIp[kDomeIpTextMax];
    char wifiError[kDomeWifiErrorTextMax];
    char bodyIp[kDomeIpTextMax];
    if (domeJsonString(wifiSsid, sizeof(wifiSsid), in.wifi.ssid) == 0) {
        out[0] = '\0';
        return false;
    }
    domeIpFormat(in.wifi.ip, wifiIp, sizeof(wifiIp));
    domeWifiErrorText(in.wifi.lastError, in.wifi.lastReason, wifiError, sizeof(wifiError));
    domeIpFormat(in.link.bodyIp, bodyIp, sizeof(bodyIp));
    const int written = snprintf(
        out, outSize,
        "{\"firmware\":\"protor2astropixels\",\"firmwareVersion\":\"%.*s\",\"uptimeMs\":%lu,"
        "\"resetReason\":\"%s\",\"heapFree\":%lu,\"heapMin\":%lu,\"heapLargestBlock\":%lu,"
        "\"heapLargest8bit\":%lu,\"failedAllocs\":%lu,\"httpSocketsOpen\":%d,\"sseClients\":%lu,"
        "\"sseClientsPeak\":%lu,\"sseEvicted\":%lu,\"refusedSseCap\":%lu,\"refusedHeapFloor\":%lu,\"refusedHeapFloorDiag\":%lu,\"tcpAcceptRejectRate\":%lu,"
        "\"tcpAcceptRejectHeap\":%lu,\"refusedInflightCap\":%lu,\"busyRecoveryPagesServed\":%lu,"
        "\"responseDeadlineClosures\":%lu,\"uploadOutcome\":\"%s\",\"update\":{\"state\":\"%s\","
        "\"previousVersion\":\"%.*s\",\"canGoBack\":%s},\"loopMaxMs\":%lu,\"loopOverruns\":%lu,"
        "\"wifi\":{\"mode\":\"%s\",\"ssid\":%s,\"ip\":\"%s\",\"rssi\":%d,\"lastError\":\"%s\","
        "\"apPasswordIsDefault\":%s,\"reconnects\":%lu},\"wifiConnected\":%s,"
        "\"wifiClientConnected\":%s,\"wifiRssi\":%d,\"link\":{\"transport\":\"%s\",\"bodyIp\":\"%s\","
        // bodyHost holds host-name characters only (dome_link_lines.h
        // domeLinkReadPaId()), so it needs no escaping.
        "\"bodyHost\":\"%.*s\",\"peerSource\":\"%s\",\"hbRxSerial\":%lu,\"hbRxUdp\":%lu,\"rxOverflow\":%lu,"
        "\"rxUnrecognised\":%lu,\"mdnsLookupFails\":%lu,\"txDropped\":%lu},\"cmd\":{\"badLine\":%lu},"
        "\"wifiShare\":{\"received\":%lu,\"dropped\":%lu},\"web\":{\"originRefused\":%lu}",
        (int)(STATUS_VERSION_STAMP_MAX - 1), in.firmwareVersion != nullptr ? in.firmwareVersion : "",
        (unsigned long)in.uptimeMs, in.resetReason != nullptr ? in.resetReason : "",
        (unsigned long)in.heapFree, (unsigned long)in.heapMin, (unsigned long)in.heapLargestBlock,
        (unsigned long)in.heapLargest8bit, (unsigned long)in.failedAllocs, in.httpSocketsOpen,
        (unsigned long)in.sseClients, (unsigned long)in.sseClientsPeak,
        (unsigned long)in.sseEvicted, (unsigned long)in.refusedSseCap, (unsigned long)in.refusedHeapFloor,
        (unsigned long)in.refusedHeapFloorDiag, (unsigned long)in.tcpAcceptRejectRate,
        (unsigned long)in.tcpAcceptRejectHeap, (unsigned long)in.refusedInflightCap,
        (unsigned long)in.busyRecoveryPagesServed, (unsigned long)in.responseDeadlineClosures,
        domeUploadOutcomeWord(in.uploadOutcome), in.updateState != nullptr ? in.updateState : "unknown",
        (int)(STATUS_VERSION_STAMP_MAX - 1), in.previousVersion != nullptr ? in.previousVersion : "",
        in.canGoBack ? "true" : "false", (unsigned long)in.loopMaxMs,
        (unsigned long)in.loopOverruns, domeWifiPostureWord(in.wifi.posture), wifiSsid, wifiIp,
        (int)in.wifi.rssi, wifiError, in.wifi.apPasswordIsDefault ? "true" : "false",
        (unsigned long)in.wifi.reconnects, in.wifi.wifiConnected ? "true" : "false",
        in.wifi.wifiClientConnected ? "true" : "false", (int)in.wifi.rssi,
        domeLinkTransportWord(in.link.transport), bodyIp, (int)kDomeLinkHostMax, in.link.bodyHost,
        domeLinkPeerSourceWord(in.link.peerSource), (unsigned long)in.link.hbRxSerial,
        (unsigned long)in.link.hbRxUdp, (unsigned long)in.link.rxOverflow,
        (unsigned long)in.link.rxUnrecognised, (unsigned long)in.link.mdnsLookupFails,
        (unsigned long)in.link.txDropped, (unsigned long)in.link.cmdBadLine,
        (unsigned long)in.link.shareReceived, (unsigned long)in.link.shareDropped,
        (unsigned long)in.originRefused);
    if (written <= 0 || (size_t)written >= outSize) {
        out[0] = '\0';
        return false;
    }
    if (!appendHealthKeys(out + written, outSize - (size_t)written, in)) {
        out[0] = '\0';
        return false;
    }
    return true;
}
