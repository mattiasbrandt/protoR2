// =============================================================================
// src/dome_link_rx.cpp
//
// The dome's own protoR2link lines on the body (include/dome_link_rx.h).
// =============================================================================

#include "dome_link_rx.h"

#include <string.h>

#include "dome_link_lines.h"
#include "robot_state.h"
#include "sequence_dispatcher.h"

namespace {

void recordHeartbeatRx(uint32_t nowMs, DomePeerSource source) {
    taskENTER_CRITICAL(&robotStateMux);
    robotState.domeLastSeenMs = nowMs;
    if (source == DomePeerSource::kUart) {
        robotState.domeLastSeenUartMs = nowMs;
    } else {
        robotState.domeLastSeenWifiMs = nowMs;
    }
    robotState.domeHbRx++;
    taskEXIT_CRITICAL(&robotStateMux);
}

}  // namespace

bool domeLinkRxLine(const DomeLinkRx& rx, const char* line, bool* heartbeat) {
    if (heartbeat != nullptr) {
        *heartbeat = false;
    }
    if (line == nullptr) {
        return false;
    }
    // The first five characters, as the body has always matched the
    // heartbeat: today's dome firmware sends it bare, and nothing it sends
    // that starts so is anything else.
    if (strncmp(line, kDomeLinkHeadApHb, sizeof(kDomeLinkHeadApHb) - 1) == 0) {
        recordHeartbeatRx(rx.nowMs, rx.source);
        if (rx.peer != nullptr) {
            domePeerHeartbeat(*rx.peer, line, rx.source, rx.senderIp, rx.foundPeerIp, rx.nowMs);
        }
        if (heartbeat != nullptr) {
            *heartbeat = true;
        }
        return true;
    }
    if (domeLinkHeadIs(line, kDomeLinkHeadApSt)) {
        sequenceStopRequest();
        return true;
    }
    if (domeLinkHeadIs(line, kDomeLinkHeadApWf)) {
        bool ok = false;
        if (rx.source == DomePeerSource::kUart && rx.share != nullptr && domeLinkReadApWf(line, &ok)) {
            domeWifiShareAnswer(*rx.share, ok, rx.nowMs);
        }
        return true;
    }
    return false;
}
