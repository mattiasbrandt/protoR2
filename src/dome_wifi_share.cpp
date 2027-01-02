// =============================================================================
// src/dome_wifi_share.cpp
//
// The body's half of the WiFi share (include/dome_wifi_share.h).
// =============================================================================

#include "dome_wifi_share.h"

#include <string.h>

#include "config_cache.h"
#include "config_store.h"
#include "dome_link_lines.h"
#include "logging.h"

static const char* TAG = "DomeLink";

namespace {

void setState(DomeWifiShare& share, DomeWifiShareState state, uint32_t nowMs) {
    share.state = state;
    share.atMs = nowMs;
}

}  // namespace

void domeWifiShareWipe(void* buffer, size_t size) {
    volatile uint8_t* p = static_cast<volatile uint8_t*>(buffer);
    while (size-- > 0) {
        *p++ = 0;
    }
}

DomeWifiShareRefusal domeWifiShareRefusal(bool domeTakesShare, DomeLinkTransport transport, bool provisioned,
                                          bool recovery, const DomeWifiShare& share) {
    // The transport first: a dome heard only by WiFi never takes a share
    // (include/dome_peer.h), and what the builder can change is the slip ring.
    if (transport != DOME_LINK_TRANSPORT_UART) {
        return DomeWifiShareRefusal::kNotOnSlipRing;
    }
    if (!domeTakesShare) {
        return DomeWifiShareRefusal::kDomeDoesNotTakeIt;
    }
    // In recovery the body hosts its recovery network, which is not one the
    // dome should join.
    if (!provisioned || recovery) {
        return DomeWifiShareRefusal::kNoNetwork;
    }
    if (share.state == DomeWifiShareState::kSending) {
        return DomeWifiShareRefusal::kSharing;
    }
    return DomeWifiShareRefusal::kNone;
}

const char* domeWifiShareRefusalText(DomeWifiShareRefusal refusal) {
    switch (refusal) {
        case DomeWifiShareRefusal::kDomeDoesNotTakeIt:
            return "the Dome Controller does not take a WiFi share";
        case DomeWifiShareRefusal::kNotOnSlipRing:
            return "needs the slip ring";
        case DomeWifiShareRefusal::kNoNetwork:
            return "the body is on no WiFi network of its own";
        case DomeWifiShareRefusal::kSharing:
            return "a WiFi share is being sent";
        case DomeWifiShareRefusal::kNone:
            break;
    }
    return nullptr;
}

void domeWifiShareStart(DomeWifiShare& share, uint32_t nowMs) {
    share.nextLine = 1;
    setState(share, DomeWifiShareState::kSending, nowMs);
}

bool domeWifiShareLineDue(const DomeWifiShare& share) {
    return share.state == DomeWifiShareState::kSending;
}

size_t domeWifiShareNextLine(DomeWifiShare& share, char* out, size_t outSize, uint32_t nowMs) {
    if (out == nullptr || outSize == 0) {
        return 0;
    }
    out[0] = '\0';
    if (share.state != DomeWifiShareState::kSending) {
        return 0;
    }
    WifiConfig wifi = {};
    configCacheReadActiveWifi(&wifi);
    // The network the body is on: its station's, or the one it hosts.
    const bool station = wifi.mode == WifiMode::CLIENT;
    const char* ssid = station ? wifi.sta_ssid : wifi.ap_ssid;
    const char* password = station ? wifi.sta_password : wifi.ap_password;
    const size_t ssidLen = strnlen(ssid, WIFI_SSID_MAX_LEN);
    const size_t passwordLen = strnlen(password, WIFI_PASSWORD_MAX_LEN);
    const size_t count = domeLinkShareLineCount(ssidLen, passwordLen);
    const size_t len = domeLinkWritePaWf(out, outSize, share.nextLine, ssid, ssidLen, password, passwordLen);
    domeWifiShareWipe(&wifi, sizeof(wifi));
    if (len == 0) {
        setState(share, DomeWifiShareState::kBad, nowMs);
        PA_LOG_WARN(TAG, "WiFi settings not sent to the Dome Controller: the body has none to send");
        return 0;
    }
    if (share.nextLine >= count) {
        setState(share, DomeWifiShareState::kSent, nowMs);
        PA_LOG_INFO(TAG, "WiFi settings sent to the Dome Controller");
    } else {
        share.nextLine++;
    }
    return len;
}

void domeWifiShareGiveUp(DomeWifiShare& share, uint32_t nowMs, const char* why) {
    if (share.state == DomeWifiShareState::kSending) {
        setState(share, DomeWifiShareState::kBad, nowMs);
        PA_LOG_WARN(TAG, "WiFi settings not sent to the Dome Controller: %s", why != nullptr ? why : "");
    }
}

void domeWifiShareAnswer(DomeWifiShare& share, bool ok, uint32_t nowMs) {
    if (share.state == DomeWifiShareState::kSent ||
        (!ok && share.state == DomeWifiShareState::kSending)) {
        setState(share, ok ? DomeWifiShareState::kOk : DomeWifiShareState::kBad, nowMs);
    }
}

void domeWifiShareViewOf(const DomeWifiShare& share, uint32_t nowMs, DomeWifiShareView* out) {
    DomeWifiShareView view = {};
    switch (share.state) {
        case DomeWifiShareState::kIdle:
            view.word = "idle";
            break;
        case DomeWifiShareState::kSending:
        case DomeWifiShareState::kSent:
            view.word = "sent";
            break;
        case DomeWifiShareState::kOk:
            view.word = "ok";
            break;
        case DomeWifiShareState::kBad:
            view.word = "bad";
            break;
    }
    view.hasAge = share.state != DomeWifiShareState::kIdle;
    view.ageMs = view.hasAge ? (uint32_t)(nowMs - share.atMs) : 0;
    *out = view;
}
