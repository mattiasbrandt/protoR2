// =============================================================================
// astropixels/src/net/wifi_routes.cpp
//
// The dome's WiFi routes (wifi_routes.h).
// =============================================================================

#include "wifi_routes.h"

#include <stdio.h>

#include "../web/dome_web.h"

namespace {

// One byte over the longest valid value, and the terminator: an overlong
// value reaches the check as overlong, never as a valid cut one.
constexpr size_t kModeFieldMax = 16;
constexpr size_t kSsidFieldBytes = kDomeSsidMax + 2;
constexpr size_t kPasswordFieldBytes = kDomePasswordMax + 2;
constexpr size_t kBodyIpFieldBytes = kDomeIpTextMax + 1;

const char* readField(WebRequest& req, const char* name, char* buffer, size_t size) {
    return req.param(name, buffer, size) ? buffer : nullptr;
}

}  // namespace

void domeWifiGet(WebRequest& req, const DomeNetPort& port) {
    DomeNetView view = {};
    port.viewRead(&view);
    char body[kDomeWifiJsonMax];
    if (!domeWifiFormat(body, sizeof(body), view)) {
        domeReply(req, DomeResult::kTooLong);
        return;
    }
    req.send(200, "application/json", body);
}

void domeWifiPost(WebRequest& req, const DomeNetPort& port) {
    char mode[kModeFieldMax];
    char ssid[kSsidFieldBytes];
    char password[kPasswordFieldBytes];
    char apPassword[kPasswordFieldBytes];
    char bodyIp[kBodyIpFieldBytes];
    DomeNetForm form = {};
    form.mode = readField(req, "mode", mode, sizeof(mode));
    form.ssid = readField(req, "ssid", ssid, sizeof(ssid));
    form.password = readField(req, "password", password, sizeof(password));
    form.apPassword = readField(req, "apPassword", apPassword, sizeof(apPassword));
    form.bodyIp = readField(req, "bodyIp", bodyIp, sizeof(bodyIp));

    DomeNetChange change = {};
    const bool usable = domeNetChangeParse(form, &change);
    domeWipe(password, sizeof(password));
    domeWipe(apPassword, sizeof(apPassword));
    const DomeResult result = usable ? port.saveAndJoin(change) : DomeResult::kBadValue;
    domeWipe(&change, sizeof(change));
    domeReply(req, result);
}

void domeWifiScanGet(WebRequest& req, const DomeNetPort& port) {
    DomeScanView view = {};
    port.scanRead(&view);
    const uint32_t nowMs = port.nowMs();
    const bool stale = !view.have || nowMs - view.takenAtMs >= kDomeScanFreshMs;
    if (!view.scanning && stale && port.scanRequest()) {
        view.scanning = true;
    }
    char body[kDomeScanJsonMax];
    if (!domeScanFormat(body, sizeof(body), view, nowMs)) {
        domeReply(req, DomeResult::kTooLong);
        return;
    }
    req.send(200, "application/json", body);
}
