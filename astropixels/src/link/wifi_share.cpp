// =============================================================================
// astropixels/src/link/wifi_share.cpp
//
// The dome's half of the WiFi share (wifi_share.h).
// =============================================================================

#include "wifi_share.h"

#include <string.h>

namespace {

DomeWifiShareStep drop(DomeWifiShareAssembly& share) {
    domeWifiShareAssemblyWipe(share);
    share.dropped = true;
    return DomeWifiShareStep::kDropped;
}

// Appends a part's bytes to a value of at most max bytes. A NUL cannot be in
// a name or a password the dome stores as text.
bool append(char* value, uint8_t& len, size_t max, const DomeLinkPaWf& part) {
    if ((size_t)len + part.len > max || memchr(part.bytes, 0, part.len) != nullptr) {
        return false;
    }
    memcpy(value + len, part.bytes, part.len);
    len = (uint8_t)(len + part.len);
    value[len] = '\0';
    return true;
}

}  // namespace

DomeWifiShareStep domeWifiShareTake(DomeWifiShareAssembly& share, const char* line, uint32_t nowMs) {
    DomeLinkPaWf part = {};
    const bool read = domeLinkReadPaWf(line, &part);
    if (read && part.index == 1) {
        domeWifiShareAssemblyWipe(share);
        share.active = true;
        share.count = part.count;
        share.next = 1;
    } else if (!share.active) {
        // The rest of a share dropped already, or of one whose first line
        // never came. Its end line answers the second kind, once.
        const bool end = read && part.part == DomeLinkSharePart::kEnd;
        domeWipe(&part, sizeof(part));
        if (end && !share.dropped) {
            return drop(share);
        }
        if (end) {
            share.dropped = false;
        }
        return DomeWifiShareStep::kIgnored;
    } else if (!read || part.index != share.next || part.count != share.count ||
               (uint32_t)(nowMs - share.lastMs) > kDomeWifiShareGapMs) {
        domeWipe(&part, sizeof(part));
        return drop(share);
    }
    share.lastMs = nowMs;
    bool ok = true;
    switch (part.part) {
        case DomeLinkSharePart::kSsid:
            // Every name part comes before the first password part.
            ok = share.passwordLen == 0 && append(share.ssid, share.ssidLen, kDomeLinkShareSsidMax, part);
            break;
        case DomeLinkSharePart::kPassword:
            ok = share.ssidLen > 0 && append(share.password, share.passwordLen, kDomeLinkSharePasswordMax, part);
            break;
        case DomeLinkSharePart::kEnd:
            ok = share.ssidLen > 0 &&
                 domeLinkShareCrc(share.ssid, share.ssidLen, share.password, share.passwordLen) == part.crc;
            break;
    }
    const bool end = part.part == DomeLinkSharePart::kEnd;
    domeWipe(&part, sizeof(part));
    if (!ok) {
        return drop(share);
    }
    if (end) {
        share.active = false;
        return DomeWifiShareStep::kComplete;
    }
    share.next++;
    return DomeWifiShareStep::kPart;
}

bool domeWifiShareExpire(DomeWifiShareAssembly& share, uint32_t nowMs) {
    if (!share.active || (uint32_t)(nowMs - share.lastMs) <= kDomeWifiShareGapMs) {
        return false;
    }
    drop(share);
    return true;
}

void domeWifiShareChangeOf(const DomeWifiShareAssembly& share, DomeNetChange* out) {
    DomeNetChange change = {};
    change.mode = DomeNetModeChange::kStation;
    change.ssidGiven = true;
    memcpy(change.ssid, share.ssid, share.ssidLen);
    change.ssid[share.ssidLen] = '\0';
    change.passwordGiven = true;
    memcpy(change.password, share.password, share.passwordLen);
    change.password[share.passwordLen] = '\0';
    *out = change;
    domeWipe(&change, sizeof(change));
}

void domeWifiShareAssemblyWipe(DomeWifiShareAssembly& share) {
    domeWipe(&share, sizeof(share));
}
