// =============================================================================
// astropixels/src/net/wifi_routes.h
//
// The dome's WiFi routes, over the WebRequest seam and no platform call, so
// env:native drives them as they run:
//
//   GET  /api/wifi         the saved settings and lastError, never a password
//   POST /api/wifi         save: mode, ssid, password, apPassword, bodyIp
//   GET  /api/wifi/scan    the networks the dome can see
//
// A handler only reads the network task's snapshot or asks it for something
// (dome_net.h); it never touches the radio. A scan blocks for seconds and
// would stall every other request, so the scan route asks for one and answers
// at once with the last result.
//
// The routes reach the network task through DomeNetPort: routes.cpp passes
// the device's, a test its own.
// =============================================================================
#pragma once

#include <stdint.h>

#include "dome_result.h"
#include "web_request.h"
#include "wifi_rules.h"

struct DomeNetPort {
    void (*viewRead)(DomeNetView* out);
    void (*scanRead)(DomeScanView* out);
    // Asks the network task for a scan. False when it could not be asked.
    bool (*scanRequest)();
    // Stores the change, then has the network task join after the answer has
    // gone, when the network part changed. kOk once stored; kBusy when the
    // store could not take it.
    DomeResult (*saveAndJoin)(const DomeNetChange& change);
    uint32_t (*nowMs)();
};

void domeWifiGet(WebRequest& req, const DomeNetPort& port);
// The Origin rule is the caller's (routes.cpp, domePostGuarded()).
void domeWifiPost(WebRequest& req, const DomeNetPort& port);
void domeWifiScanGet(WebRequest& req, const DomeNetPort& port);
