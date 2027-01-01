// =============================================================================
// test/test_native/test_dome_wifi_posture/test_dome_wifi_posture.cpp
//
// The dome's WiFi (astropixels/src/net/wifi_rules.h) and its routes
// (astropixels/src/net/wifi_routes.h), pure:
//
//   - the posture: first boot hosts AstroPixels at 192.168.4.1, a saved
//     network is joined with no AstroPixels network beside it, the gesture
//     gives recovery, and station trouble never gives an access point;
//   - the server starts once, when the dome first has an address, and
//     survives a lost station; the Origin rule's current IP follows it;
//   - the update report: WiFi trouble is never a start-up fault, a server that
//     could not start is one;
//   - the disconnect reasons of the pinned framework, in words;
//   - GET /api/wifi/scan never scans: it asks the network task and answers at
//     once, in under 1 KB with 12 networks;
//   - POST /api/wifi answers in the shared table, and no route returns a
//     stored password.
// =============================================================================
#include <unity.h>

#include <ArduinoJson.h>
#include <string.h>

#include "../../../astropixels/src/net/wifi_routes.h"
#include "../../../astropixels/src/net/wifi_rules.h"
#include "../../../astropixels/src/update/update_rules.h"
#include "../../../astropixels/src/web/dome_status.h"
#include "web_request.h"
#include "web_request_test_backend.h"
#include "wifi_recovery_gesture.h"

namespace {

constexpr char kStationPassword[] = "st4tion-secret-PASS";
constexpr char kApPassword[] = "ap-secret-PASS-99";
const uint32_t kStationIp = domeIpPack(10, 0, 0, 30);

DomeNetSettings savedStation() {
    DomeNetSettings s = {};
    s.mode = DomeWifiMode::kStation;
    strcpy(s.ssid, "Workshop");
    strcpy(s.password, kStationPassword);
    return s;
}

DomeNetEvent event(DomeNetEventKind kind, uint32_t ip = 0, uint8_t reason = 0) {
    DomeNetEvent e = {};
    e.kind = kind;
    e.ip = ip;
    e.reason = reason;
    return e;
}

// The network task's stand-ins for the route tests.
DomeNetSettings g_settings = {};
DomeNetState g_state = {};
DomeScanView g_scan = {};
uint32_t g_nowMs = 0;
unsigned g_scanRequests = 0;
unsigned g_saves = 0;
DomeNetChange g_lastChange = {};
bool g_saveOk = true;

void fakeViewRead(DomeNetView* out) {
    *out = domeNetViewOf(g_settings, g_state);
}

void fakeScanRead(DomeScanView* out) {
    *out = g_scan;
}

bool fakeScanRequest() {
    g_scanRequests++;
    g_scan.scanning = true;
    return true;
}

DomeResult fakeSaveAndJoin(const DomeNetChange& change) {
    g_saves++;
    g_lastChange = change;
    if (!g_saveOk) {
        return DomeResult::kBusy;
    }
    DomeNetSettings next = g_settings;
    domeNetChangeApply(next, change);
    g_settings = next;
    return DomeResult::kOk;
}

uint32_t fakeNow() {
    return g_nowMs;
}

const DomeNetPort kFakePort = {fakeViewRead, fakeScanRead, fakeScanRequest, fakeSaveAndJoin, fakeNow};

void resetFakes() {
    g_settings = savedStation();
    strcpy(g_settings.apPassword, kApPassword);
    g_settings.bodyIp = domeIpPack(10, 0, 0, 2);
    g_state = {};
    domeNetBegin(g_state, DomeWifiPosture::kStation, 0);
    domeNetOnEvent(g_state, event(DomeNetEventKind::kStaGotIp, kStationIp), 100);
    g_scan = {};
    g_nowMs = 0;
    g_scanRequests = 0;
    g_saves = 0;
    g_lastChange = {};
    g_saveOk = true;
}

// One request through a route handler, as the backend would deliver it.
struct Sent {
    int code;
    char body[4096];
};

Sent callGet(void (*handler)(WebRequest&, const DomeNetPort&)) {
    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handler(req, kFakePort);
    Sent sent = {};
    sent.code = backend.sentCode;
    TEST_ASSERT_EQUAL_UINT(1, backend.sendCalls);
    snprintf(sent.body, sizeof(sent.body), "%s", backend.sentBody);
    return sent;
}

Sent callPost(const WebRequestTestParam* params, size_t count) {
    WebRequestTestBackend backend;
    backend.params = params;
    backend.paramCount = count;
    backend.isGet = false;
    WebRequest req(&backend);
    domeWifiPost(req, kFakePort);
    Sent sent = {};
    sent.code = backend.sentCode;
    TEST_ASSERT_EQUAL_UINT(1, backend.sendCalls);
    snprintf(sent.body, sizeof(sent.body), "%s", backend.sentBody);
    return sent;
}

void assertResult(const Sent& sent, const char* word) {
    TEST_ASSERT_EQUAL_INT(200, sent.code);
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, sent.body) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING(word, doc["result"].as<const char*>());
}

void assertHoldsNoPassword(const char* text) {
    TEST_ASSERT_NULL_MESSAGE(strstr(text, kStationPassword), text);
    TEST_ASSERT_NULL_MESSAGE(strstr(text, kApPassword), text);
    TEST_ASSERT_NULL_MESSAGE(strstr(text, kDomeApDefaultPassword), text);
}

}  // namespace

void setUp(void) {
    resetFakes();
}

void tearDown(void) {
}

// --- The posture -----------------------------------------------------------

void test_first_boot_hosts_astropixels_at_192_168_4_1(void) {
    const DomeNetSettings nothingSaved = {};
    const DomeWifiPosture posture = domeWifiDecidePosture(nothingSaved, false);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiPosture::kAccessPoint, (int)posture);
    const DomeWifiRadioPlan plan = domeWifiRadioPlan(nothingSaved, posture);
    TEST_ASSERT_TRUE(plan.accessPoint);
    TEST_ASSERT_FALSE(plan.station);
    TEST_ASSERT_EQUAL_STRING("AstroPixels", plan.apSsid);
    TEST_ASSERT_EQUAL_STRING("Astromech", plan.apPassword);
    TEST_ASSERT_EQUAL_UINT32(domeIpPack(192, 168, 4, 1), kDomeApIp);

    DomeNetState s = {};
    domeNetBegin(s, posture, 0);
    const DomeNetActions a = domeNetOnEvent(s, event(DomeNetEventKind::kApStarted, kDomeApIp), 10);
    TEST_ASSERT_TRUE(a.startServer);
    TEST_ASSERT_FALSE(a.startMdns);
    TEST_ASSERT_EQUAL_UINT32(kDomeApIp, domeNetCurrentIp(s));
}

void test_a_saved_network_is_joined_with_no_astropixels_network_beside_it(void) {
    const DomeNetSettings saved = savedStation();
    const DomeWifiPosture posture = domeWifiDecidePosture(saved, false);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiPosture::kStation, (int)posture);
    const DomeWifiRadioPlan plan = domeWifiRadioPlan(saved, posture);
    TEST_ASSERT_TRUE(plan.station);
    TEST_ASSERT_FALSE(plan.accessPoint);
    TEST_ASSERT_EQUAL_STRING("Workshop", plan.ssid);
    TEST_ASSERT_EQUAL_STRING(kStationPassword, plan.password);

    // A station mode with no network name hosts the access point instead.
    DomeNetSettings noName = saved;
    noName.ssid[0] = '\0';
    TEST_ASSERT_EQUAL_INT((int)DomeWifiPosture::kAccessPoint, (int)domeWifiDecidePosture(noName, false));
}

void test_the_builders_own_access_point_uses_the_saved_password(void) {
    DomeNetSettings s = {};
    s.mode = DomeWifiMode::kAccessPoint;
    strcpy(s.ssid, "Workshop");
    strcpy(s.apPassword, kApPassword);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiPosture::kAccessPoint, (int)domeWifiDecidePosture(s, false));
    const DomeWifiRadioPlan plan = domeWifiRadioPlan(s, DomeWifiPosture::kAccessPoint);
    TEST_ASSERT_EQUAL_STRING(kApPassword, plan.apPassword);
    TEST_ASSERT_FALSE(domeWifiApPasswordIsDefault(s));
    s.apPassword[0] = '\0';
    TEST_ASSERT_TRUE(domeWifiApPasswordIsDefault(s));
    strcpy(s.apPassword, "Astromech");
    TEST_ASSERT_TRUE(domeWifiApPasswordIsDefault(s));
}

void test_the_gesture_gives_recovery_on_the_default_password(void) {
    // Three power-on boots in a row, each before the one before was stable.
    uint8_t count = 0;
    bool recovery = false;
    for (int boot = 0; boot < 3; boot++) {
        const WifiRecoveryGestureResult r = wifiEvaluateRecoveryGesture({true, count});
        count = r.nextCycleCount;
        recovery = r.recoveryRequested;
    }
    TEST_ASSERT_TRUE(recovery);
    DomeNetSettings s = savedStation();
    strcpy(s.apPassword, kApPassword);
    const DomeWifiPosture posture = domeWifiDecidePosture(s, recovery);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiPosture::kRecovery, (int)posture);
    const DomeWifiRadioPlan plan = domeWifiRadioPlan(s, posture);
    TEST_ASSERT_TRUE(plan.accessPoint);
    TEST_ASSERT_FALSE(plan.station);
    TEST_ASSERT_EQUAL_STRING("AstroPixels", plan.apSsid);
    // Reachable even when the builder no longer knows the password they set.
    TEST_ASSERT_EQUAL_STRING("Astromech", plan.apPassword);
    // A watchdog restart is not part of the gesture.
    TEST_ASSERT_FALSE(wifiEvaluateRecoveryGesture({false, 2}).recoveryRequested);
}

void test_in_station_mode_the_server_starts_once_the_dome_has_its_address(void) {
    DomeNetState s = {};
    domeNetBegin(s, DomeWifiPosture::kStation, 0);
    TEST_ASSERT_EQUAL_UINT32(0, domeNetCurrentIp(s));
    DomeNetActions a = domeNetOnEvent(s, event(DomeNetEventKind::kStaStarted), 5);
    TEST_ASSERT_FALSE(a.startServer);
    a = domeNetOnEvent(s, event(DomeNetEventKind::kStaConnected), 900);
    TEST_ASSERT_FALSE(a.startServer);
    a = domeNetOnEvent(s, event(DomeNetEventKind::kStaGotIp, kStationIp), 1200);
    TEST_ASSERT_TRUE(a.startServer);
    TEST_ASSERT_TRUE(a.startMdns);
    TEST_ASSERT_EQUAL_UINT32(kStationIp, domeNetCurrentIp(s));
    char text[16];
    domeIpFormat(domeNetCurrentIp(s), text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("10.0.0.30", text);
}

void test_the_server_survives_a_lost_station_and_follows_the_new_address(void) {
    DomeNetState s = {};
    domeNetBegin(s, DomeWifiPosture::kStation, 0);
    domeNetOnEvent(s, event(DomeNetEventKind::kStaGotIp, kStationIp), 1000);
    DomeNetActions a = domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, 200), 60000);
    TEST_ASSERT_FALSE(a.startServer);
    TEST_ASSERT_FALSE(a.stopMdns);
    TEST_ASSERT_EQUAL_UINT32(0, domeNetCurrentIp(s));
    const uint32_t otherIp = domeIpPack(10, 0, 0, 77);
    a = domeNetOnEvent(s, event(DomeNetEventKind::kStaGotIp, otherIp), 64000);
    TEST_ASSERT_FALSE(a.startServer);
    TEST_ASSERT_FALSE(a.startMdns);
    TEST_ASSERT_EQUAL_UINT32(otherIp, domeNetCurrentIp(s));
    TEST_ASSERT_EQUAL_UINT32(1, s.reconnects);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiError::kNone, (int)s.lastError);
}

void test_station_trouble_never_gives_an_access_point_and_sets_last_error(void) {
    DomeNetState s = {};
    domeNetBegin(s, DomeWifiPosture::kStation, 0);
    uint32_t now = 0;
    const uint8_t reasons[] = {kDomeWifiReasonAuthFail, kDomeWifiReasonNoApFound, 205, 15};
    for (uint8_t reason : reasons) {
        for (int i = 0; i < 20; i++) {
            now += 5000;
            domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, reason), now);
            domeNetTick(s, now);
            TEST_ASSERT_EQUAL_INT((int)DomeWifiPosture::kStation, (int)s.posture);
            TEST_ASSERT_FALSE(s.serverAsked);
        }
    }
    TEST_ASSERT_EQUAL_INT((int)DomeWifiError::kWrongPassword, (int)s.lastError);

    domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, kDomeWifiReasonNoApFound), now);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiError::kNotFound, (int)s.lastError);
}

void test_a_disconnect_of_the_domes_own_making_leaves_the_last_error(void) {
    DomeNetState s = {};
    domeNetBegin(s, DomeWifiPosture::kStation, 0);
    domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, kDomeWifiReasonAuthFail), 1000);
    domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, kDomeWifiReasonAssocLeave), 2000);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiError::kWrongPassword, (int)s.lastError);
}

void test_a_join_with_no_address_within_15_s_is_no_address(void) {
    DomeNetState s = {};
    domeNetBegin(s, DomeWifiPosture::kStation, 0);
    domeNetOnEvent(s, event(DomeNetEventKind::kStaConnected), 1000);
    domeNetTick(s, 1000 + kDomeWifiAddressWaitMs - 1);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiError::kNone, (int)s.lastError);
    domeNetTick(s, 1000 + kDomeWifiAddressWaitMs);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiError::kNoAddress, (int)s.lastError);
    TEST_ASSERT_FALSE(s.serverAsked);
}

void test_a_station_that_stopped_trying_is_asked_to_join_again(void) {
    DomeNetState s = {};
    domeNetBegin(s, DomeWifiPosture::kStation, 0);
    domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, kDomeWifiReasonAuthFail), 1000);
    TEST_ASSERT_FALSE(domeNetTick(s, 1000 + kDomeWifiRetryQuietMs - 1).retryJoin);
    TEST_ASSERT_TRUE(domeNetTick(s, 1000 + kDomeWifiRetryQuietMs).retryJoin);
    TEST_ASSERT_FALSE(domeNetTick(s, 1000 + kDomeWifiRetryQuietMs + 10).retryJoin);
    // With an address there is nothing to retry.
    domeNetOnEvent(s, event(DomeNetEventKind::kStaGotIp, kStationIp), 40000);
    TEST_ASSERT_FALSE(domeNetTick(s, 40000 + 10 * kDomeWifiRetryQuietMs).retryJoin);
}

void test_station_events_in_the_access_point_posture_change_nothing(void) {
    // A scan turns the station interface on beside the access point.
    DomeNetState s = {};
    domeNetBegin(s, DomeWifiPosture::kAccessPoint, 0);
    domeNetOnEvent(s, event(DomeNetEventKind::kApStarted, kDomeApIp), 10);
    const DomeNetActions a = domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, 201), 20);
    TEST_ASSERT_FALSE(a.startServer);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiError::kNone, (int)s.lastError);
    TEST_ASSERT_EQUAL_UINT32(kDomeApIp, domeNetCurrentIp(s));
    TEST_ASSERT_FALSE(domeNetTick(s, 10 * kDomeWifiRetryQuietMs).retryJoin);
}

void test_leaving_the_station_for_the_access_point_keeps_the_server_and_ends_mdns(void) {
    DomeNetState s = {};
    domeNetBegin(s, DomeWifiPosture::kStation, 0);
    domeNetOnEvent(s, event(DomeNetEventKind::kStaGotIp, kStationIp), 1000);
    const DomeNetActions leave = domeNetBegin(s, DomeWifiPosture::kAccessPoint, 5000);
    TEST_ASSERT_TRUE(leave.stopMdns);
    const DomeNetActions a = domeNetOnEvent(s, event(DomeNetEventKind::kApStarted, kDomeApIp), 5100);
    TEST_ASSERT_FALSE(a.startServer);
    TEST_ASSERT_EQUAL_UINT32(kDomeApIp, domeNetCurrentIp(s));
}

// --- The update report -----------------------------------------------------

void test_wifi_trouble_reports_no_start_up_fault_a_server_that_could_not_start_does(void) {
    DomeNetState s = {};
    domeNetBegin(s, DomeWifiPosture::kStation, 0);
    // A failed join, a wrong password, no network: the server is never asked.
    domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, kDomeWifiReasonConnectionFail), 1000);
    domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, kDomeWifiReasonAuthFail), 2000);
    domeNetOnEvent(s, event(DomeNetEventKind::kStaDisconnected, 0, kDomeWifiReasonNoApFound), 3000);
    domeNetTick(s, 60000);
    TEST_ASSERT_FALSE(s.serverAsked);
    TEST_ASSERT_EQUAL_UINT32(0, domeWebStartFault(s.serverAsked, false));

    const DomeNetActions a = domeNetOnEvent(s, event(DomeNetEventKind::kStaGotIp, kStationIp), 70000);
    TEST_ASSERT_TRUE(a.startServer);
    TEST_ASSERT_EQUAL_UINT32(kDomeStartFaultWebServer, domeWebStartFault(a.startServer, false));
    TEST_ASSERT_EQUAL_UINT32(0, domeWebStartFault(a.startServer, true));
}

// --- The disconnect reasons ------------------------------------------------

void test_each_mapped_reason_gives_its_word_and_an_unmapped_one_its_number(void) {
    struct Case {
        uint8_t reason;
        DomeWifiError error;
        const char* text;
    };
    const Case cases[] = {
        {202, DomeWifiError::kWrongPassword, "wrong_password"},  // AUTH_FAIL
        {23, DomeWifiError::kWrongPassword, "wrong_password"},   // 802_1X_AUTH_FAILED
        {15, DomeWifiError::kWrongPassword, "wrong_password"},   // 4WAY_HANDSHAKE_TIMEOUT
        {204, DomeWifiError::kWrongPassword, "wrong_password"},  // HANDSHAKE_TIMEOUT
        {201, DomeWifiError::kNotFound, "not_found"},            // NO_AP_FOUND
        {210, DomeWifiError::kNotFound, "not_found"},            // NO_AP_FOUND_W_COMPATIBLE_SECURITY
        {211, DomeWifiError::kNotFound, "not_found"},            // NO_AP_FOUND_IN_AUTHMODE_THRESHOLD
        {212, DomeWifiError::kNotFound, "not_found"},            // NO_AP_FOUND_IN_RSSI_THRESHOLD
        {205, DomeWifiError::kOther, "205"},                     // CONNECTION_FAIL
        {200, DomeWifiError::kOther, "200"},                     // BEACON_TIMEOUT
        {1, DomeWifiError::kOther, "1"},                         // UNSPECIFIED
    };
    for (const Case& c : cases) {
        TEST_ASSERT_EQUAL_INT_MESSAGE((int)c.error, (int)domeWifiErrorFromReason(c.reason), c.text);
        char text[kDomeWifiErrorTextMax];
        domeWifiErrorText(c.error, c.reason, text, sizeof(text));
        TEST_ASSERT_EQUAL_STRING(c.text, text);
    }
    char text[kDomeWifiErrorTextMax];
    domeWifiErrorText(DomeWifiError::kNone, 0, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("none", text);
    domeWifiErrorText(DomeWifiError::kNoAddress, 0, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("no_address", text);
}

// --- GET /api/wifi/scan ----------------------------------------------------

void test_the_scan_route_never_scans_it_asks_and_answers_at_once(void) {
    g_nowMs = 1000;
    Sent sent = callGet(domeWifiScanGet);
    TEST_ASSERT_EQUAL_UINT(1, g_scanRequests);
    TEST_ASSERT_EQUAL_INT(200, sent.code);
    TEST_ASSERT_EQUAL_STRING("{\"scanning\":true}", sent.body);

    // While it runs, asking again asks nothing more.
    sent = callGet(domeWifiScanGet);
    TEST_ASSERT_EQUAL_UINT(1, g_scanRequests);
    TEST_ASSERT_EQUAL_STRING("{\"scanning\":true}", sent.body);

    // The network task finished: the last result and its age, no new scan.
    g_scan = {};
    domeScanAdd(g_scan, "Workshop", -61);
    domeScanAdd(g_scan, "Garage", -48);
    domeScanAdd(g_scan, "Workshop", -70);
    domeScanAdd(g_scan, "", -30);
    g_scan.have = true;
    g_scan.takenAtMs = 4000;
    g_nowMs = 5500;
    sent = callGet(domeWifiScanGet);
    TEST_ASSERT_EQUAL_UINT(1, g_scanRequests);
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, sent.body) == DeserializationError::Ok);
    TEST_ASSERT_FALSE(doc["scanning"].as<bool>());
    TEST_ASSERT_EQUAL_UINT32(1500, doc["ageMs"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT(2, doc["networks"].size());
    TEST_ASSERT_EQUAL_STRING("Garage", doc["networks"][0]["ssid"].as<const char*>());
    TEST_ASSERT_EQUAL_INT(-48, doc["networks"][0]["rssi"].as<int>());
    TEST_ASSERT_EQUAL_STRING("Workshop", doc["networks"][1]["ssid"].as<const char*>());
    TEST_ASSERT_EQUAL_INT(-61, doc["networks"][1]["rssi"].as<int>());

    // A stale result asks for a fresh scan.
    g_nowMs = 4000 + kDomeScanFreshMs;
    callGet(domeWifiScanGet);
    TEST_ASSERT_EQUAL_UINT(2, g_scanRequests);
}

void test_twelve_networks_at_their_longest_answer_in_under_1_kb(void) {
    g_scan = {};
    for (int i = 0; i < 14; i++) {
        char ssid[kDomeSsidMax + 1];
        memset(ssid, '"', kDomeSsidMax);
        ssid[kDomeSsidMax] = '\0';
        ssid[0] = (char)('A' + i);
        domeScanAdd(g_scan, ssid, (int8_t)(-40 - i));
    }
    TEST_ASSERT_EQUAL_UINT(kDomeScanMax, g_scan.count);
    TEST_ASSERT_EQUAL_UINT(12, kDomeScanMax);
    g_scan.have = true;
    g_scan.takenAtMs = 0;
    g_nowMs = 100;
    const Sent sent = callGet(domeWifiScanGet);
    TEST_ASSERT_TRUE(strlen(sent.body) < 1024);
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, sent.body) == DeserializationError::Ok);
    // Every name escaped, strongest first; the list is cut, never the document.
    TEST_ASSERT_TRUE(doc["networks"].size() >= 1);
    TEST_ASSERT_EQUAL_INT(-40, doc["networks"][0]["rssi"].as<int>());
    TEST_ASSERT_EQUAL_UINT(kDomeSsidMax, strlen(doc["networks"][0]["ssid"].as<const char*>()));

    // Twelve plain 32-character names all fit.
    g_scan = {};
    for (int i = 0; i < 12; i++) {
        char ssid[kDomeSsidMax + 1];
        memset(ssid, 'n', kDomeSsidMax);
        ssid[kDomeSsidMax] = '\0';
        ssid[0] = (char)('A' + i);
        domeScanAdd(g_scan, ssid, (int8_t)-100);
    }
    g_scan.have = true;
    const Sent twelve = callGet(domeWifiScanGet);
    TEST_ASSERT_TRUE(strlen(twelve.body) < 1024);
    JsonDocument all;
    TEST_ASSERT_TRUE(deserializeJson(all, twelve.body) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_UINT(12, all["networks"].size());
}

// --- POST /api/wifi --------------------------------------------------------

void test_a_save_with_and_without_a_body_address(void) {
    const WebRequestTestParam withBody[] = {{"mode", "station"},
                                            {"ssid", "Garage"},
                                            {"password", "garage-pass-1"},
                                            {"bodyIp", "10.0.0.5"},
                                            {"apPassword", ""}};
    assertResult(callPost(withBody, 5), "ok");
    TEST_ASSERT_EQUAL_UINT(1, g_saves);
    TEST_ASSERT_EQUAL_STRING("Garage", g_settings.ssid);
    TEST_ASSERT_EQUAL_STRING("garage-pass-1", g_settings.password);
    TEST_ASSERT_EQUAL_UINT32(domeIpPack(10, 0, 0, 5), g_settings.bodyIp);
    // An empty apPassword keeps the stored one.
    TEST_ASSERT_EQUAL_STRING(kApPassword, g_settings.apPassword);

    // An empty bodyIp clears the manual body address; an empty password on
    // the same network keeps the one saved.
    const WebRequestTestParam withoutBody[] = {
        {"mode", "station"}, {"ssid", "Garage"}, {"password", ""}, {"bodyIp", ""}};
    assertResult(callPost(withoutBody, 4), "ok");
    TEST_ASSERT_EQUAL_UINT32(0, g_settings.bodyIp);
    TEST_ASSERT_EQUAL_STRING("garage-pass-1", g_settings.password);

    // A new network with no password is an open one, never the last one's.
    const WebRequestTestParam open[] = {{"ssid", "Cafe"}, {"password", ""}};
    assertResult(callPost(open, 2), "ok");
    TEST_ASSERT_EQUAL_STRING("Cafe", g_settings.ssid);
    TEST_ASSERT_EQUAL_STRING("", g_settings.password);
}

void test_a_save_the_dome_cannot_use_answers_in_the_shared_table(void) {
    const WebRequestTestParam shortAp[] = {{"apPassword", "1234567"}};
    assertResult(callPost(shortAp, 1), "bad value");
    const WebRequestTestParam longAp[] = {
        {"apPassword", "0123456789012345678901234567890123456789012345678901234567890123"}};
    assertResult(callPost(longAp, 1), "bad value");
    const WebRequestTestParam badMode[] = {{"mode", "mesh"}};
    assertResult(callPost(badMode, 1), "bad value");
    const WebRequestTestParam badIp[] = {{"bodyIp", "10.0.0.256"}};
    assertResult(callPost(badIp, 1), "bad value");
    const WebRequestTestParam longSsid[] = {{"ssid", "012345678901234567890123456789012"}};
    assertResult(callPost(longSsid, 1), "bad value");
    const WebRequestTestParam longPassword[] = {
        {"ssid", "Cafe"},
        {"password", "0123456789012345678901234567890123456789012345678901234567890123"}};
    assertResult(callPost(longPassword, 2), "bad value");
    const WebRequestTestParam nothing[] = {{"other", "x"}};
    assertResult(callPost(nothing, 1), "bad value");
    TEST_ASSERT_EQUAL_UINT(0, g_saves);

    const WebRequestTestParam goodAp[] = {{"apPassword", "12345678"}};
    assertResult(callPost(goodAp, 1), "ok");
    TEST_ASSERT_EQUAL_STRING("12345678", g_settings.apPassword);

    g_saveOk = false;
    const WebRequestTestParam any[] = {{"mode", "ap"}};
    assertResult(callPost(any, 1), "busy");
}

void test_switching_modes_tells_the_network_task_to_join(void) {
    DomeNetSettings s = savedStation();
    DomeNetChange toAp = {};
    toAp.mode = DomeNetModeChange::kAccessPoint;
    TEST_ASSERT_TRUE(domeNetChangeApply(s, toAp));
    TEST_ASSERT_EQUAL_INT((int)DomeWifiMode::kAccessPoint, (int)s.mode);
    // The network is kept for the next switch back.
    TEST_ASSERT_EQUAL_STRING("Workshop", s.ssid);

    DomeNetChange bodyOnly = {};
    bodyOnly.bodyIpGiven = true;
    bodyOnly.bodyIp = domeIpPack(10, 0, 0, 9);
    TEST_ASSERT_FALSE(domeNetChangeApply(s, bodyOnly));
}

// --- Passwords -------------------------------------------------------------

void test_no_route_returns_a_stored_password(void) {
    strcpy(g_settings.apPassword, kApPassword);
    Sent sent = callGet(domeWifiGet);
    assertHoldsNoPassword(sent.body);
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, sent.body) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("station", doc["mode"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("Workshop", doc["ssid"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("none", doc["lastError"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("10.0.0.2", doc["bodyIp"].as<const char*>());
    TEST_ASSERT_TRUE(doc["staPasswordSet"].as<bool>());
    TEST_ASSERT_TRUE(doc["apPasswordSet"].as<bool>());
    TEST_ASSERT_FALSE(doc["apPasswordIsDefault"].as<bool>());
    TEST_ASSERT_TRUE(doc["password"].isNull());
    TEST_ASSERT_TRUE(doc["apPassword"].isNull());

    // A network named like a password is still only a name.
    g_scan = {};
    domeScanAdd(g_scan, "Workshop", -50);
    g_scan.have = true;
    assertHoldsNoPassword(callGet(domeWifiScanGet).body);

    // The answer to a save carries no value it was sent.
    const WebRequestTestParam save[] = {{"ssid", "Workshop"},
                                        {"password", kStationPassword},
                                        {"apPassword", kApPassword}};
    assertHoldsNoPassword(callPost(save, 3).body);

    // The status document's wifi block.
    static char status[kDomeStatusJsonBytes];
    DomeStatusInputs in = {};
    DomeNetView view = {};
    fakeViewRead(&view);
    in.wifi = domeWifiStatusOf(view, -55, 0);
    TEST_ASSERT_TRUE(domeStatusFormat(status, sizeof(status), in));
    assertHoldsNoPassword(status);
    JsonDocument st;
    TEST_ASSERT_TRUE(deserializeJson(st, status) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("station", st["wifi"]["mode"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("10.0.0.30", st["wifi"]["ip"].as<const char*>());
    TEST_ASSERT_TRUE(st["wifiConnected"].as<bool>());
    TEST_ASSERT_EQUAL_INT(-55, st["wifiRssi"].as<int>());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_first_boot_hosts_astropixels_at_192_168_4_1);
    RUN_TEST(test_a_saved_network_is_joined_with_no_astropixels_network_beside_it);
    RUN_TEST(test_the_builders_own_access_point_uses_the_saved_password);
    RUN_TEST(test_the_gesture_gives_recovery_on_the_default_password);
    RUN_TEST(test_in_station_mode_the_server_starts_once_the_dome_has_its_address);
    RUN_TEST(test_the_server_survives_a_lost_station_and_follows_the_new_address);
    RUN_TEST(test_station_trouble_never_gives_an_access_point_and_sets_last_error);
    RUN_TEST(test_a_disconnect_of_the_domes_own_making_leaves_the_last_error);
    RUN_TEST(test_a_join_with_no_address_within_15_s_is_no_address);
    RUN_TEST(test_a_station_that_stopped_trying_is_asked_to_join_again);
    RUN_TEST(test_station_events_in_the_access_point_posture_change_nothing);
    RUN_TEST(test_leaving_the_station_for_the_access_point_keeps_the_server_and_ends_mdns);
    RUN_TEST(test_wifi_trouble_reports_no_start_up_fault_a_server_that_could_not_start_does);
    RUN_TEST(test_each_mapped_reason_gives_its_word_and_an_unmapped_one_its_number);
    RUN_TEST(test_the_scan_route_never_scans_it_asks_and_answers_at_once);
    RUN_TEST(test_twelve_networks_at_their_longest_answer_in_under_1_kb);
    RUN_TEST(test_a_save_with_and_without_a_body_address);
    RUN_TEST(test_a_save_the_dome_cannot_use_answers_in_the_shared_table);
    RUN_TEST(test_switching_modes_tells_the_network_task_to_join);
    RUN_TEST(test_no_route_returns_a_stored_password);
    return UNITY_END();
}
