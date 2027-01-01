// =============================================================================
// astropixels/src/dome_network.cpp
//
// The dome's access point and the server start (dome_network.h).
// =============================================================================

#include "dome_network.h"

#include <Arduino.h>
#include <WiFi.h>
#include <stdio.h>

#include "logging.h"
#include "owner_loop.h"
#include "update/dome_ota.h"
#include "update/dome_update.h"
#include "web_server_psychic.h"

static const char* TAG = "WiFi";

namespace {

constexpr char kDomeApSsid[] = "AstroPixels";
constexpr char kDomeApPassword[] = "Astromech";

bool s_serverStarted = false;

// Runs on the Arduino WiFi event task. The server is started here, once, when
// the access point is up.
void handleWiFiEvent(arduino_event_id_t event, arduino_event_info_t info) {
    (void)info;
    if (event != ARDUINO_EVENT_WIFI_AP_START || s_serverStarted) {
        return;
    }
    s_serverStarted = true;
    // ArduinoOTA starts beside the server, as on the body, whatever the
    // server's own start came to.
    domeOtaBegin();
    const bool started = initPsychicWebServer();
    if (started) {
        domeOwnerReportWebListening();
    }
    // Asked to start here, once the access point is up: a server that could
    // not start is a start-up fault and a new image is not kept. A dome still
    // waiting for its network never reaches this, and asks nothing.
    domeUpdateReportStartFault(domeWebStartFault(/*askedToStart=*/true, started));
}

}  // namespace

void domeNetworkBegin() {
    WiFi.onEvent(handleWiFiEvent);
    WiFi.mode(WIFI_AP);
    if (!WiFi.softAP(kDomeApSsid, kDomeApPassword)) {
        PA_LOG_ERROR(TAG, "the access point %s did not start", kDomeApSsid);
        return;
    }
    PA_LOG_INFO(TAG, "access point %s started", kDomeApSsid);
}

void domeNetworkCurrentIp(char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return;
    }
    const IPAddress ip = WiFi.softAPIP();
    snprintf(out, outSize, "%u.%u.%u.%u", (unsigned)ip[0], (unsigned)ip[1], (unsigned)ip[2],
             (unsigned)ip[3]);
}
