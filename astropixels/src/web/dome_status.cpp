// =============================================================================
// astropixels/src/web/dome_status.cpp
//
// The dome's status document (dome_status.h). Pure: the handler in
// routes.cpp reads the platform and hands the values in.
// =============================================================================

#include "dome_status.h"

#include <stdio.h>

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

bool domeStatusFormat(char* out, size_t outSize, const DomeStatusInputs& in) {
    if (out == nullptr || outSize == 0) {
        return false;
    }
    const int written = snprintf(
        out, outSize,
        "{\"firmware\":\"protor2astropixels\",\"firmwareVersion\":\"%.*s\",\"uptimeMs\":%lu,"
        "\"resetReason\":\"%s\",\"heapFree\":%lu,\"heapMin\":%lu,\"heapLargestBlock\":%lu,"
        "\"heapLargest8bit\":%lu,\"failedAllocs\":%lu,\"httpSocketsOpen\":%d,\"sseClients\":%lu,"
        "\"sseClientsPeak\":%lu,\"sseEvicted\":%lu,\"refusedSseCap\":%lu,\"refusedHeapFloor\":%lu,\"refusedHeapFloorDiag\":%lu,\"tcpAcceptRejectRate\":%lu,"
        "\"tcpAcceptRejectHeap\":%lu,\"refusedInflightCap\":%lu,\"busyRecoveryPagesServed\":%lu,"
        "\"responseDeadlineClosures\":%lu,\"uploadOutcome\":\"%s\",\"update\":{\"state\":\"%s\","
        "\"previousVersion\":\"%.*s\",\"canGoBack\":%s},\"loopMaxMs\":%lu,\"loopOverruns\":%lu}",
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
        (unsigned long)in.loopOverruns);
    if (written <= 0 || (size_t)written >= outSize) {
        out[0] = '\0';
        return false;
    }
    return true;
}
