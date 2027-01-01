// =============================================================================
// astropixels/src/net/wifi_rules.cpp
//
// The dome's WiFi rules (wifi_rules.h). Pure.
// =============================================================================

#include "wifi_rules.h"

#include <stdio.h>
#include <string.h>

#include "../web/dome_json.h"

namespace {

// Copies text into a fixed field, cut to its size; the callers have already
// checked the length wherever a cut would matter.
template <size_t N>
void copyText(char (&out)[N], const char* text) {
    snprintf(out, N, "%s", text != nullptr ? text : "");
}

void changed(DomeNetState& s) {
    s.changes++;
}

void setError(DomeNetState& s, DomeWifiError error, uint8_t reason) {
    if (s.lastError != error || s.lastReason != reason) {
        s.lastError = error;
        s.lastReason = reason;
        changed(s);
    }
}

void setIp(DomeNetState& s, uint32_t ip) {
    if (s.ip != ip) {
        s.ip = ip;
        changed(s);
    }
}

bool hosting(DomeWifiPosture posture) {
    return posture != DomeWifiPosture::kStation;
}

}  // namespace

void domeIpFormat(uint32_t ip, char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return;
    }
    if (ip == 0) {
        out[0] = '\0';
        return;
    }
    snprintf(out, outSize, "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)((ip >> 16) & 0xFF),
             (unsigned)((ip >> 8) & 0xFF), (unsigned)(ip & 0xFF));
}

bool domeIpParse(const char* text, uint32_t* out) {
    if (text == nullptr || out == nullptr) {
        return false;
    }
    uint32_t ip = 0;
    const char* p = text;
    for (int part = 0; part < 4; part++) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        unsigned value = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10 + (unsigned)(*p - '0');
            digits++;
            p++;
            if (digits > 3 || value > 255) {
                return false;
            }
        }
        ip = ip << 8 | value;
        if (part < 3) {
            if (*p != '.') {
                return false;
            }
            p++;
        }
    }
    if (*p != '\0' || ip == 0) {
        return false;
    }
    *out = ip;
    return true;
}

const char* domeWifiModeWord(DomeWifiMode mode) {
    return mode == DomeWifiMode::kStation ? "station" : "ap";
}

const char* domeWifiPostureWord(DomeWifiPosture posture) {
    switch (posture) {
        case DomeWifiPosture::kStation:
            return "station";
        case DomeWifiPosture::kRecovery:
            return "recovery";
        case DomeWifiPosture::kAccessPoint:
        default:
            return "ap";
    }
}

DomeWifiPosture domeWifiDecidePosture(const DomeNetSettings& settings, bool recoveryRequested) {
    if (recoveryRequested) {
        return DomeWifiPosture::kRecovery;
    }
    if (settings.mode == DomeWifiMode::kStation && settings.ssid[0] != '\0') {
        return DomeWifiPosture::kStation;
    }
    return DomeWifiPosture::kAccessPoint;
}

bool domeWifiApPasswordIsDefault(const DomeNetSettings& settings) {
    return settings.apPassword[0] == '\0' || strcmp(settings.apPassword, kDomeApDefaultPassword) == 0;
}

DomeWifiRadioPlan domeWifiRadioPlan(const DomeNetSettings& settings, DomeWifiPosture posture) {
    DomeWifiRadioPlan plan = {};
    switch (posture) {
        case DomeWifiPosture::kStation:
            plan.station = true;
            plan.ssid = settings.ssid;
            plan.password = settings.password;
            break;
        case DomeWifiPosture::kAccessPoint:
            plan.accessPoint = true;
            plan.apSsid = kDomeApSsid;
            plan.apPassword = settings.apPassword[0] != '\0' ? settings.apPassword : kDomeApDefaultPassword;
            break;
        case DomeWifiPosture::kRecovery:
            plan.accessPoint = true;
            plan.apSsid = kDomeApSsid;
            plan.apPassword = kDomeApDefaultPassword;
            break;
    }
    return plan;
}

DomeWifiError domeWifiErrorFromReason(uint8_t reason) {
    switch (reason) {
        case kDomeWifiReasonAuthFail:
        case kDomeWifiReason8021xAuthFailed:
        case kDomeWifiReason4WayHandshakeTimeout:
        case kDomeWifiReasonHandshakeTimeout:
            return DomeWifiError::kWrongPassword;
        case kDomeWifiReasonNoApFound:
        case kDomeWifiReasonNoApFoundCompatibleSecurity:
        case kDomeWifiReasonNoApFoundAuthmodeThreshold:
        case kDomeWifiReasonNoApFoundRssiThreshold:
            return DomeWifiError::kNotFound;
        default:
            return DomeWifiError::kOther;
    }
}

void domeWifiErrorText(DomeWifiError error, uint8_t reason, char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return;
    }
    switch (error) {
        case DomeWifiError::kNone:
            snprintf(out, outSize, "none");
            return;
        case DomeWifiError::kWrongPassword:
            snprintf(out, outSize, "wrong_password");
            return;
        case DomeWifiError::kNotFound:
            snprintf(out, outSize, "not_found");
            return;
        case DomeWifiError::kNoAddress:
            snprintf(out, outSize, "no_address");
            return;
        case DomeWifiError::kNotStarted:
            snprintf(out, outSize, "not_started");
            return;
        case DomeWifiError::kOther:
        default:
            snprintf(out, outSize, "%u", (unsigned)reason);
            return;
    }
}

DomeNetActions domeNetBegin(DomeNetState& s, DomeWifiPosture posture, uint32_t nowMs) {
    DomeNetActions a = {};
    if (s.mdnsRunning && posture != DomeWifiPosture::kStation) {
        a.stopMdns = true;
        s.mdnsRunning = false;
    }
    const bool hostingStays = hosting(s.posture) && hosting(posture);
    s.posture = posture;
    if (!hostingStays) {
        s.ip = 0;
    }
    s.lastError = DomeWifiError::kNone;
    s.lastReason = 0;
    s.joined = false;
    s.joinedAtMs = nowMs;
    s.lastStaEventMs = nowMs;
    s.joinSsid[0] = '\0';
    s.settling = false;
    s.refusals = 0;
    s.joinAgainArmed = false;
    changed(s);
    return a;
}

void domeNetRadioSet(DomeNetState& s, bool ok, const char* ssid, uint32_t nowMs) {
    const bool station = s.posture == DomeWifiPosture::kStation;
    if (!ok) {
        s.joinAgainArmed = true;
        s.joinAgainAtMs = nowMs + kDomeWifiJoinAgainMs;
        if (s.refusals < UINT8_MAX) {
            s.refusals++;
        }
        if (station && s.refusals >= kDomeWifiRefusalsReported) {
            setError(s, DomeWifiError::kNotStarted, 0);
        }
        return;
    }
    s.joinAgainArmed = false;
    s.refusals = 0;
    if (!station) {
        return;
    }
    if (s.lastError == DomeWifiError::kNotStarted) {
        setError(s, DomeWifiError::kNone, 0);
    }
    copyText(s.joinSsid, ssid);
    s.settling = true;
    s.settleUntilMs = nowMs + kDomeWifiJoinSettleMs;
    s.lastStaEventMs = nowMs;
}

DomeNetActions domeNetOnEvent(DomeNetState& s, const DomeNetEvent& e, uint32_t nowMs) {
    DomeNetActions a = {};
    if (e.kind == DomeNetEventKind::kApStarted) {
        if (!hosting(s.posture)) {
            return a;
        }
        setIp(s, e.ip);
        if (!s.serverAsked) {
            s.serverAsked = true;
            a.startServer = true;
        }
        return a;
    }
    if (hosting(s.posture)) {
        return a;
    }
    // An earlier join, to another network, still delivering its last events.
    if (e.ssid[0] != '\0' && s.joinSsid[0] != '\0' && strncmp(e.ssid, s.joinSsid, kDomeSsidMax) != 0) {
        return a;
    }
    s.lastStaEventMs = nowMs;
    switch (e.kind) {
        case DomeNetEventKind::kStaConnected:
            s.joined = true;
            s.joinedAtMs = nowMs;
            // The new join is alive: what follows is its own.
            s.settling = false;
            break;
        case DomeNetEventKind::kStaGotIp:
            s.joined = false;
            s.settling = false;
            setIp(s, e.ip);
            setError(s, DomeWifiError::kNone, 0);
            if (s.everHadAddress) {
                s.reconnects++;
                changed(s);
            }
            s.everHadAddress = true;
            if (!s.serverAsked) {
                s.serverAsked = true;
                a.startServer = true;
            }
            if (!s.mdnsRunning) {
                s.mdnsRunning = true;
                a.startMdns = true;
            }
            break;
        case DomeNetEventKind::kStaLostIp:
            // Still joined: the address has 15 s to come back before it is
            // no_address.
            setIp(s, 0);
            s.joined = true;
            s.joinedAtMs = nowMs;
            break;
        case DomeNetEventKind::kStaDisconnected:
            setIp(s, 0);
            s.joined = false;
            // The dome's own disconnect(), before a join it asked for, says
            // nothing about the network.
            if (e.reason == kDomeWifiReasonAssocLeave) {
                break;
            }
            // While settling it may be the stopped join's last word.
            if (!s.settling) {
                setError(s, domeWifiErrorFromReason(e.reason), e.reason);
            }
            break;
        case DomeNetEventKind::kStaStarted:
        case DomeNetEventKind::kApStarted:
        default:
            break;
    }
    return a;
}

DomeNetActions domeNetTick(DomeNetState& s, uint32_t nowMs) {
    DomeNetActions a = {};
    if (s.joinAgainArmed && (int32_t)(nowMs - s.joinAgainAtMs) >= 0) {
        s.joinAgainArmed = false;
        a.joinAgain = true;
        return a;
    }
    if (s.settling && (int32_t)(nowMs - s.settleUntilMs) >= 0) {
        s.settling = false;
    }
    if (s.posture != DomeWifiPosture::kStation || s.ip != 0 || s.joinAgainArmed) {
        return a;
    }
    if (s.joined && nowMs - s.joinedAtMs >= kDomeWifiAddressWaitMs) {
        s.joined = false;
        setError(s, DomeWifiError::kNoAddress, 0);
    }
    if (!s.joined && nowMs - s.lastStaEventMs >= kDomeWifiRetryQuietMs) {
        s.lastStaEventMs = nowMs;
        a.joinAgain = true;
    }
    return a;
}

uint32_t domeNetCurrentIp(const DomeNetState& s) {
    return s.ip;
}

DomeNetView domeNetSavedViewOf(const DomeNetSettings& settings) {
    DomeNetView v = {};
    v.mode = settings.mode;
    copyText(v.ssid, settings.ssid);
    v.staPasswordSet = settings.password[0] != '\0';
    v.apPasswordSet = settings.apPassword[0] != '\0';
    v.apPasswordIsDefault = domeWifiApPasswordIsDefault(settings);
    v.bodyIp = settings.bodyIp;
    return v;
}

DomeNetView domeNetViewWithState(const DomeNetView& saved, const DomeNetState& state) {
    DomeNetView v = saved;
    v.posture = state.posture;
    v.ip = state.ip;
    v.lastError = state.lastError;
    v.lastReason = state.lastReason;
    v.reconnects = state.reconnects;
    v.changes = state.changes;
    return v;
}

DomeNetView domeNetViewOf(const DomeNetSettings& settings, const DomeNetState& state) {
    return domeNetViewWithState(domeNetSavedViewOf(settings), state);
}

DomeWifiStatus domeWifiStatusOf(const DomeNetView& view, int8_t rssi, unsigned apStations) {
    const bool apEnabled = hosting(view.posture) && view.ip != 0;
    const bool staConnected = view.posture == DomeWifiPosture::kStation && view.ip != 0;
    DomeWifiStatus w = {};
    w.posture = view.posture;
    copyText(w.ssid, hosting(view.posture) ? kDomeApSsid : view.ssid);
    w.ip = view.ip;
    w.rssi = staConnected ? rssi : 0;
    w.lastError = view.lastError;
    w.lastReason = view.lastReason;
    w.apPasswordIsDefault = view.apPasswordIsDefault;
    w.reconnects = view.reconnects;
    w.wifiConnected = apEnabled || staConnected;
    w.wifiClientConnected = apEnabled && apStations > 0;
    return w;
}

bool domeWifiFormat(char* out, size_t outSize, const DomeNetView& v) {
    if (out == nullptr || outSize == 0) {
        return false;
    }
    char ssid[kDomeSsidMax * kDomeJsonEscapeMax + 3];
    char bodyIp[kDomeIpTextMax];
    char lastError[kDomeWifiErrorTextMax];
    if (domeJsonString(ssid, sizeof(ssid), v.ssid) == 0) {
        out[0] = '\0';
        return false;
    }
    domeIpFormat(v.bodyIp, bodyIp, sizeof(bodyIp));
    domeWifiErrorText(v.lastError, v.lastReason, lastError, sizeof(lastError));
    const int written = snprintf(
        out, outSize,
        "{\"mode\":\"%s\",\"ssid\":%s,\"lastError\":\"%s\",\"bodyIp\":\"%s\",\"staPasswordSet\":%s,"
        "\"apPasswordSet\":%s,\"apPasswordIsDefault\":%s}",
        domeWifiModeWord(v.mode), ssid, lastError, bodyIp, v.staPasswordSet ? "true" : "false",
        v.apPasswordSet ? "true" : "false", v.apPasswordIsDefault ? "true" : "false");
    if (written <= 0 || (size_t)written >= outSize) {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool domeNetChangeParse(const DomeNetForm& form, DomeNetChange* out) {
    if (out == nullptr) {
        return false;
    }
    DomeNetChange c = {};
    bool any = false;
    if (form.mode != nullptr && form.mode[0] != '\0') {
        if (strcmp(form.mode, "station") == 0) {
            c.mode = DomeNetModeChange::kStation;
        } else if (strcmp(form.mode, "ap") == 0) {
            c.mode = DomeNetModeChange::kAccessPoint;
        } else {
            return false;
        }
        any = true;
    }
    if (form.ssid != nullptr && form.ssid[0] != '\0') {
        if (strlen(form.ssid) > kDomeSsidMax) {
            return false;
        }
        c.ssidGiven = true;
        copyText(c.ssid, form.ssid);
        any = true;
    }
    if (form.password != nullptr && form.password[0] != '\0') {
        // The station's password is the network's to judge, as on the body
        // (src/web/api_wifi_apply.cpp): only its length is checked.
        if (strlen(form.password) > kDomePasswordMax) {
            return false;
        }
        c.passwordGiven = true;
        copyText(c.password, form.password);
        any = true;
    }
    if (form.apPassword != nullptr && form.apPassword[0] != '\0') {
        const size_t len = strlen(form.apPassword);
        if (len < kDomeApPasswordMin || len > kDomePasswordMax) {
            return false;
        }
        c.apPasswordGiven = true;
        copyText(c.apPassword, form.apPassword);
        any = true;
    }
    if (form.bodyIp != nullptr) {
        c.bodyIpGiven = true;
        if (form.bodyIp[0] != '\0' && !domeIpParse(form.bodyIp, &c.bodyIp)) {
            return false;
        }
        any = true;
    }
    if (!any) {
        return false;
    }
    *out = c;
    return true;
}

void domeWipe(void* buffer, size_t size) {
    volatile unsigned char* p = static_cast<volatile unsigned char*>(buffer);
    for (size_t i = 0; i < size; i++) {
        p[i] = 0;
    }
}

bool domeNetChangeApply(DomeNetSettings& s, const DomeNetChange& c) {
    bool network = false;
    if (c.mode == DomeNetModeChange::kStation && s.mode != DomeWifiMode::kStation) {
        s.mode = DomeWifiMode::kStation;
        network = true;
    } else if (c.mode == DomeNetModeChange::kAccessPoint && s.mode != DomeWifiMode::kAccessPoint) {
        s.mode = DomeWifiMode::kAccessPoint;
        network = true;
    }
    if (c.ssidGiven && strcmp(c.ssid, s.ssid) != 0) {
        copyText(s.ssid, c.ssid);
        if (!c.passwordGiven) {
            s.password[0] = '\0';
        }
        network = network || s.mode == DomeWifiMode::kStation;
    }
    if (c.passwordGiven && strcmp(c.password, s.password) != 0) {
        copyText(s.password, c.password);
        network = network || s.mode == DomeWifiMode::kStation;
    }
    if (c.apPasswordGiven) {
        copyText(s.apPassword, c.apPassword);
    }
    if (c.bodyIpGiven) {
        s.bodyIp = c.bodyIp;
    }
    return network;
}

void domeScanAdd(DomeScanView& v, const char* ssid, int8_t rssi) {
    if (ssid == nullptr || ssid[0] == '\0') {
        return;
    }
    for (uint8_t i = 0; i < v.count; i++) {
        if (strncmp(v.networks[i].ssid, ssid, kDomeSsidMax) == 0) {
            if (rssi <= v.networks[i].rssi) {
                return;
            }
            // Stronger: take it out, and put it back in its place below.
            for (uint8_t j = i; j + 1 < v.count; j++) {
                v.networks[j] = v.networks[j + 1];
            }
            v.count--;
            break;
        }
    }
    uint8_t at = v.count;
    while (at > 0 && v.networks[at - 1].rssi < rssi) {
        at--;
    }
    if (at >= kDomeScanMax) {
        return;
    }
    const uint8_t last = v.count < kDomeScanMax ? v.count : (uint8_t)(kDomeScanMax - 1);
    for (uint8_t j = last; j > at; j--) {
        v.networks[j] = v.networks[j - 1];
    }
    copyText(v.networks[at].ssid, ssid);
    v.networks[at].rssi = rssi;
    if (v.count < kDomeScanMax) {
        v.count++;
    }
}

bool domeScanFormat(char* out, size_t outSize, const DomeScanView& v, uint32_t nowMs) {
    if (out == nullptr || outSize == 0) {
        return false;
    }
    if (v.scanning) {
        const int written = snprintf(out, outSize, "{\"scanning\":true}");
        return written > 0 && (size_t)written < outSize;
    }
    constexpr char kClose[] = "]}";
    int written;
    const char* failed = v.failed ? ",\"failed\":true" : "";
    if (v.have) {
        written = snprintf(out, outSize, "{\"scanning\":false%s,\"ageMs\":%lu,\"networks\":[", failed,
                           (unsigned long)(nowMs - v.takenAtMs));
    } else {
        written = snprintf(out, outSize, "{\"scanning\":false%s,\"networks\":[", failed);
    }
    if (written <= 0 || (size_t)written + sizeof(kClose) > outSize) {
        out[0] = '\0';
        return false;
    }
    size_t n = (size_t)written;
    for (uint8_t i = 0; v.have && i < v.count; i++) {
        char ssid[kDomeSsidMax * kDomeJsonEscapeMax + 3];
        if (domeJsonString(ssid, sizeof(ssid), v.networks[i].ssid) == 0) {
            continue;
        }
        char entry[sizeof(ssid) + 32];
        const int len = snprintf(entry, sizeof(entry), "%s{\"ssid\":%s,\"rssi\":%d}", i > 0 ? "," : "",
                                 ssid, (int)v.networks[i].rssi);
        if (len <= 0 || n + (size_t)len + sizeof(kClose) > outSize) {
            break;
        }
        memcpy(out + n, entry, (size_t)len);
        n += (size_t)len;
    }
    memcpy(out + n, kClose, sizeof(kClose));
    return true;
}

bool domeNetSaveJoins(const DomeNetChange& c, bool networkChanged, DomeWifiPosture decided,
                      DomeWifiPosture live) {
    if (networkChanged) {
        return true;
    }
    if (decided == live) {
        return false;
    }
    if (live == DomeWifiPosture::kRecovery) {
        return c.mode != DomeNetModeChange::kKeep || c.ssidGiven || c.passwordGiven;
    }
    return true;
}

bool domeScanWanted(const DomeScanView& v, uint32_t nowMs) {
    if (v.scanning) {
        return false;
    }
    if (v.failed && nowMs - v.failedAtMs < kDomeScanFreshMs) {
        return false;
    }
    return !v.have || nowMs - v.takenAtMs >= kDomeScanFreshMs;
}

size_t domeNetStorePlan(const DomeNetSettings& before, const DomeNetSettings& after, DomeNetStoreStep* out,
                        size_t outMax) {
    size_t n = 0;
    const auto add = [&](DomeNetStoreStep step) {
        if (n < outMax) {
            out[n++] = step;
        }
    };
    const bool newName = strcmp(after.ssid, before.ssid) != 0;
    if (newName && before.password[0] != '\0') {
        add(DomeNetStoreStep::kRemovePassword);
    }
    if (newName) {
        add(DomeNetStoreStep::kWriteSsid);
    }
    // After a new name the old password is gone, so only a new one is written.
    if (newName ? after.password[0] != '\0' : strcmp(after.password, before.password) != 0) {
        add(DomeNetStoreStep::kWritePassword);
    }
    if (strcmp(after.apPassword, before.apPassword) != 0) {
        add(DomeNetStoreStep::kWriteApPassword);
    }
    if (after.bodyIp != before.bodyIp) {
        add(DomeNetStoreStep::kWriteBodyIp);
    }
    if (after.mode != before.mode) {
        add(DomeNetStoreStep::kWriteMode);
    }
    return n;
}
