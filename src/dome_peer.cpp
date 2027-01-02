// =============================================================================
// src/dome_peer.cpp
//
// What the body knows of the dome (include/dome_peer.h).
// =============================================================================

#include "dome_peer.h"

#include <string.h>

namespace {

// A version the status document and the log carry as it is: a version word's
// characters only. Anything else is not kept.
bool versionCharOk(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
           c == '+' || c == '_';
}

bool isProtoR2Astropixels(const DomePeer& peer) {
    return strcmp(peer.fw, kDomeLinkFwProtoR2Astropixels) == 0;
}

}  // namespace

bool domePeerHeartbeat(DomePeer& peer, const char* line, DomePeerSource source, uint32_t senderIp,
                       uint32_t foundPeerIp, uint32_t nowMs) {
    if (source == DomePeerSource::kUdp) {
        // Once the slip ring has spoken this boot the body never moves to WiFi
        // (the Arbiter), so a UDP heartbeat can only be someone else's.
        if (peer.uartSeen || senderIp == 0 || senderIp != foundPeerIp) {
            return false;
        }
    }
    DomeLinkApHb hb = {};
    if (!domeLinkReadApHb(line, &hb)) {
        hb = DomeLinkApHb{};
    }
    for (const char* c = hb.version; *c != '\0'; c++) {
        if (!versionCharOk(*c)) {
            hb.version[0] = '\0';
            break;
        }
    }
    peer.seen = true;
    if (source == DomePeerSource::kUart) {
        peer.uartSeen = true;
    }
    peer.lastMs = nowMs;
    peer.lastByUart = source == DomePeerSource::kUart;
    memcpy(peer.fw, hb.fw, sizeof(peer.fw));
    memcpy(peer.version, hb.version, sizeof(peer.version));
    peer.wifi = hb.wifi;
    peer.address = source == DomePeerSource::kUart ? hb.ip : foundPeerIp;
    peer.addressAtMs = nowMs;
    return true;
}

bool domePeerFresh(const DomePeer& peer, uint32_t nowMs) {
    return peer.seen && (uint32_t)(nowMs - peer.lastMs) < kDomePeerFreshMs;
}

bool domePeerTakesLine(const DomePeer& peer, DomePeerLine kind, uint32_t nowMs) {
    switch (kind) {
        case DomePeerLine::kPaId:
        case DomePeerLine::kWifiShare:
            return domePeerFresh(peer, nowMs) && peer.lastByUart && isProtoR2Astropixels(peer);
    }
    return false;
}

bool domePeerServesSections(const DomePeer& peer, uint32_t nowMs) {
    return domePeerFresh(peer, nowMs) && isProtoR2Astropixels(peer);
}

void domePeerViewOf(const DomePeer& peer, uint32_t nowMs, DomePeerView* out) {
    DomePeerView view = {};
    view.seen = peer.seen;
    if (peer.seen) {
        view.firmware = isProtoR2Astropixels(peer) ? "protor2astropixels" : "unknown";
        view.servesSections = domePeerServesSections(peer, nowMs);
        memcpy(view.version, peer.version, sizeof(view.version));
        view.wifi = peer.wifi;
        view.addressKnown = peer.address != 0;
        view.address = peer.address;
        view.addressAgeMs = view.addressKnown ? (uint32_t)(nowMs - peer.addressAtMs) : 0;
    }
    *out = view;
}
