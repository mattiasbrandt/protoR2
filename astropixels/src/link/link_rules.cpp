// =============================================================================
// astropixels/src/link/link_rules.cpp
//
// The dome's side of protoR2link, pure (link_rules.h).
// =============================================================================

#include "link_rules.h"

namespace {

bool within(bool ever, uint32_t at, uint32_t nowMs, uint32_t windowMs) {
    return ever && (uint32_t)(nowMs - at) < windowMs;
}

bool due(bool ever, uint32_t at, uint32_t nowMs, uint32_t intervalMs) {
    return !ever || (uint32_t)(nowMs - at) >= intervalMs;
}

}  // namespace

const char* domeLinkPeerSourceWord(DomeLinkPeerSource source) {
    switch (source) {
        case DomeLinkPeerSource::kManual:
            return "manual";
        case DomeLinkPeerSource::kPaid:
            return "paid";
        case DomeLinkPeerSource::kSender:
            return "sender";
        case DomeLinkPeerSource::kMdns:
            return "mdns";
        case DomeLinkPeerSource::kNone:
        default:
            return "none";
    }
}

const char* domeLinkTransportWord(DomeLinkTransport transport) {
    switch (transport) {
        case DOME_LINK_TRANSPORT_UART:
            return "uart";
        case DOME_LINK_TRANSPORT_WIFI:
            return "wifi";
        case DOME_LINK_TRANSPORT_DISCONNECTED:
        default:
            return "disconnected";
    }
}

bool domeBodyLinkSerialFresh(const DomeBodyLinkState& s, uint32_t nowMs) {
    return within(s.serialHbEver, s.lastSerialHbMs, nowMs, kDomeBodyLinkTimeoutMs);
}

DomeBodyLinkActions domeBodyLinkStep(DomeBodyLinkState& s, const DomeBodyLinkInputs& in) {
    DomeBodyLinkActions a = {};

    if (in.serialHbSeen) {
        s.serialHbEver = true;
        s.lastSerialHbMs = in.nowMs;
    }
    if (!in.wifiUp) {
        // Without an address no UDP line comes or goes: the peers found on the
        // network are forgotten, and found again when it is back. The #PAID
        // address is the input's, and stays.
        s.udpHbEver = false;
        s.udpSenderIp = 0;
        s.mdnsIp = 0;
    } else {
        if (in.udpHbSeen) {
            s.udpHbEver = true;
            s.lastUdpHbMs = in.nowMs;
            if (in.udpSenderIp != 0) {
                s.udpSenderIp = in.udpSenderIp;
            }
        }
        if (in.mdnsAnswerIp != 0) {
            s.mdnsIp = in.mdnsAnswerIp;
        }
    }

    // The peer, in order.
    if (in.manualBodyIp != 0) {
        a.udpPeerIp = in.manualBodyIp;
        a.peerSource = DomeLinkPeerSource::kManual;
    } else if (in.paidBodyIp != 0) {
        a.udpPeerIp = in.paidBodyIp;
        a.peerSource = DomeLinkPeerSource::kPaid;
    } else if (s.udpSenderIp != 0) {
        a.udpPeerIp = s.udpSenderIp;
        a.peerSource = DomeLinkPeerSource::kSender;
    } else if (s.mdnsIp != 0) {
        a.udpPeerIp = s.mdnsIp;
        a.peerSource = DomeLinkPeerSource::kMdns;
    }

    // The slip ring: once a second, and every #PAHB answered, at once while
    // the wire has room for the line (kDomeSerialLineMs). A run of #PAHB owes
    // one answer, not one each.
    if (in.serialHbSeen) {
        s.serialAnswerOwed = true;
    }
    const int32_t onWireMs = (int32_t)(s.serialBusyUntilMs - in.nowMs);
    const bool room = onWireMs <= (int32_t)kDomeSerialLineMs;
    if (room && (s.serialAnswerOwed || due(s.serialTxEver, s.lastSerialTxMs, in.nowMs, kDomeBodyLinkHeartbeatMs))) {
        a.sendSerialHb = true;
        s.serialAnswerOwed = false;
        s.serialTxEver = true;
        s.lastSerialTxMs = in.nowMs;
        s.serialBusyUntilMs = (onWireMs > 0 ? s.serialBusyUntilMs : in.nowMs) + kDomeSerialLineMs;
    }

    if (in.wifiUp && a.udpPeerIp != 0 && due(s.udpTxEver, s.lastUdpTxMs, in.nowMs, kDomeBodyLinkHeartbeatMs)) {
        a.sendUdpHb = true;
        s.udpTxEver = true;
        s.lastUdpTxMs = in.nowMs;
    }

    if (in.wifiUp && in.lookupAllowed && a.peerSource == DomeLinkPeerSource::kNone &&
        due(s.lookupEver, s.lastLookupMs, in.nowMs, kDomeBodyLinkLookupMs)) {
        a.lookupDue = true;
        a.lookupName = kDomeBodyMdnsNames[s.nextLookup % kDomeBodyMdnsNameCount];
        s.nextLookup = (uint8_t)((s.nextLookup + 1) % kDomeBodyMdnsNameCount);
        s.lookupEver = true;
        s.lastLookupMs = in.nowMs;
    }

    if (domeBodyLinkSerialFresh(s, in.nowMs)) {
        a.shown = DOME_LINK_TRANSPORT_UART;
    } else if (within(s.udpHbEver, s.lastUdpHbMs, in.nowMs, kDomeBodyLinkTimeoutMs)) {
        a.shown = DOME_LINK_TRANSPORT_WIFI;
    } else {
        a.shown = DOME_LINK_TRANSPORT_DISCONNECTED;
    }

    // One of the dome's own lines, after the heartbeat, on the shown
    // transport. On the slip ring it waits for room as the heartbeat does, so
    // the write never waits on the UART's FIFO.
    if (in.queuedLine) {
        if (a.shown == DOME_LINK_TRANSPORT_UART) {
            const int32_t nowOnWireMs = (int32_t)(s.serialBusyUntilMs - in.nowMs);
            if (nowOnWireMs <= (int32_t)kDomeSerialLineMs) {
                a.sendQueued = DomeLinkSendRoute::kSerial;
                s.serialBusyUntilMs = (nowOnWireMs > 0 ? s.serialBusyUntilMs : in.nowMs) + kDomeSerialLineMs;
            }
        } else if (a.shown == DOME_LINK_TRANSPORT_WIFI && in.wifiUp && a.udpPeerIp != 0) {
            a.sendQueued = DomeLinkSendRoute::kUdp;
        } else {
            a.sendQueued = DomeLinkSendRoute::kDrop;
        }
    }
    return a;
}

bool domeLineFromBody(DomeLineSource source, uint32_t senderIp, bool serialFresh, uint32_t paidBodyIp,
                      uint32_t manualBodyIp) {
    switch (source) {
        case DomeLineSource::kSerial:
            return serialFresh;
        case DomeLineSource::kUdp:
        case DomeLineSource::kApiCmd:
            return senderIp != 0 && (senderIp == paidBodyIp || senderIp == manualBodyIp);
        case DomeLineSource::kUsb:
        default:
            return false;
    }
}

DomeLinkWifi domeLinkWifiWordOf(DomeWifiPosture posture, DomeWifiError lastError) {
    switch (posture) {
        case DomeWifiPosture::kAccessPoint:
            return DomeLinkWifi::kAp;
        case DomeWifiPosture::kRecovery:
            return DomeLinkWifi::kRecovery;
        case DomeWifiPosture::kStation:
        default:
            break;
    }
    switch (lastError) {
        case DomeWifiError::kNone:
            return DomeLinkWifi::kOk;
        case DomeWifiError::kWrongPassword:
            return DomeLinkWifi::kAuth;
        case DomeWifiError::kNotFound:
            return DomeLinkWifi::kNotFound;
        case DomeWifiError::kNoAddress:
            return DomeLinkWifi::kNoIp;
        case DomeWifiError::kNotStarted:
        case DomeWifiError::kOther:
        default:
            return DomeLinkWifi::kErr;
    }
}

size_t domeBodyLinkHeartbeat(char* out, size_t outSize, const char* version, DomeWifiPosture posture,
                             DomeWifiError lastError, uint32_t ownIp) {
    return domeLinkWriteApHb(out, outSize, kDomeLinkFwProtoR2Astropixels, version,
                             domeLinkWifiWordOf(posture, lastError), ownIp);
}
