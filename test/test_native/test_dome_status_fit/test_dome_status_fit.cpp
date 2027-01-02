// =============================================================================
// test/test_native/test_dome_status_fit/test_dome_status_fit.cpp
//
// The dome's GET /api/status (astropixels/src/web/dome_status.h): every key at
// its longest, plus the room kept for the keys later changes add, fits the one
// buffer, and the document reads back with the body's memory and WiFi names,
// the protoR2link readings and the health summary, whose keys at their widest
// stay inside the room kept for them.
// =============================================================================
#include <unity.h>

#include <ArduinoJson.h>
#include <limits.h>
#include <string.h>

#include "../../../astropixels/src/web/dome_status.h"
#include "reset_reason.h"

namespace {

char g_version[STATUS_VERSION_STAMP_MAX];
char g_previousVersion[STATUS_VERSION_STAMP_MAX];

const char* longestResetReason() {
    const char* longest = "";
    for (int reason = -1; reason <= 32; reason++) {
        if (strlen(resetReasonName(reason)) > strlen(longest)) {
            longest = resetReasonName(reason);
        }
    }
    return longest;
}

// The four longest codes there are, under a four-letter worst: the widest
// healthWorst and healthCodes, whatever codes a later source appends.
DomeHealthSummary widestHealth() {
    DomeHealthSummary h = {};
    h.judged = true;
    h.worst = DomeHealthState::kFail;
    bool taken[(size_t)DomeHealthCode::kCount] = {};
    for (size_t slot = 0; slot < kDomeHealthCodesMax; slot++) {
        size_t longest = 0;
        bool found = false;
        for (size_t c = 0; c < (size_t)DomeHealthCode::kCount; c++) {
            if (!taken[c] && (!found || strlen(domeHealthCodeName((DomeHealthCode)c)) >
                                            strlen(domeHealthCodeName((DomeHealthCode)longest)))) {
                longest = c;
                found = true;
            }
        }
        taken[longest] = true;
        h.codes[h.codeCount++] = (DomeHealthCode)longest;
    }
    return h;
}

DomeStatusInputs widestInputs() {
    memset(g_version, 'v', sizeof(g_version) - 1);
    g_version[sizeof(g_version) - 1] = '\0';
    memset(g_previousVersion, 'p', sizeof(g_previousVersion) - 1);
    g_previousVersion[sizeof(g_previousVersion) - 1] = '\0';
    DomeStatusInputs in = {};
    in.firmwareVersion = g_version;
    in.uptimeMs = UINT32_MAX;
    in.resetReason = longestResetReason();
    in.heapFree = UINT32_MAX;
    in.heapMin = UINT32_MAX;
    in.heapLargestBlock = UINT32_MAX;
    in.heapLargest8bit = UINT32_MAX;
    in.failedAllocs = UINT32_MAX;
    in.httpSocketsOpen = INT_MIN;
    in.sseClients = UINT32_MAX;
    in.sseClientsPeak = UINT32_MAX;
    in.sseEvicted = UINT32_MAX;
    in.refusedSseCap = UINT32_MAX;
    in.refusedHeapFloor = UINT32_MAX;
    in.refusedHeapFloorDiag = UINT32_MAX;
    in.tcpAcceptRejectRate = UINT32_MAX;
    in.tcpAcceptRejectHeap = UINT32_MAX;
    in.refusedInflightCap = UINT32_MAX;
    in.busyRecoveryPagesServed = UINT32_MAX;
    in.responseDeadlineClosures = UINT32_MAX;
    in.originRefused = UINT32_MAX;
    in.acceptMinLargestBlockSeen = 0x80000000u;  // the widest of the body's signed form
    in.health = widestHealth();
    in.loopMaxMs = UINT32_MAX;
    in.loopOverruns = UINT32_MAX;
    // The longest of pending, proven and unknown, and false over true.
    in.updateState = "pending";
    in.previousVersion = g_previousVersion;
    in.canGoBack = false;
    // The longest posture word, a name of 32 bytes that each escape to six
    // characters, the longest address, signal and error word, and false over
    // true.
    in.wifi.posture = DomeWifiPosture::kRecovery;
    memset(in.wifi.ssid, 0x01, kDomeSsidMax);
    in.wifi.ssid[kDomeSsidMax] = '\0';
    in.wifi.ip = domeIpPack(255, 255, 255, 255);
    in.wifi.rssi = INT8_MIN;
    in.wifi.lastError = DomeWifiError::kWrongPassword;
    in.wifi.apPasswordIsDefault = false;
    in.wifi.reconnects = UINT32_MAX;
    in.wifi.wifiConnected = false;
    in.wifi.wifiClientConnected = false;
    // The longest transport and peer-source words, the longest address and
    // host name, and every counter at its widest.
    in.link.transport = DOME_LINK_TRANSPORT_DISCONNECTED;
    in.link.bodyIp = domeIpPack(255, 255, 255, 255);
    memset(in.link.bodyHost, 'h', kDomeLinkHostMax);
    in.link.bodyHost[kDomeLinkHostMax] = '\0';
    in.link.peerSource = DomeLinkPeerSource::kManual;
    in.link.hbRxSerial = UINT32_MAX;
    in.link.hbRxUdp = UINT32_MAX;
    in.link.rxOverflow = UINT32_MAX;
    in.link.rxUnrecognised = UINT32_MAX;
    in.link.mdnsLookupFails = UINT32_MAX;
    in.link.cmdBadLine = UINT32_MAX;
    in.link.txDropped = UINT32_MAX;
    in.link.shareReceived = UINT32_MAX;
    in.link.shareDropped = UINT32_MAX;
    return in;
}

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

void test_every_key_at_its_longest_fits_with_the_room_kept(void) {
    static char unbounded[8192];
    static char bounded[kDomeStatusJsonBytes];
    DomeStatusInputs widest = widestInputs();
    size_t worst = 0;
    const DomeLinkTransport transports[] = {DOME_LINK_TRANSPORT_DISCONNECTED, DOME_LINK_TRANSPORT_UART,
                                            DOME_LINK_TRANSPORT_WIFI};
    const DomeLinkPeerSource sources[] = {DomeLinkPeerSource::kNone, DomeLinkPeerSource::kManual,
                                          DomeLinkPeerSource::kPaid, DomeLinkPeerSource::kSender,
                                          DomeLinkPeerSource::kMdns};
    for (DomeLinkTransport transport : transports) {
        DomeStatusInputs in = widest;
        in.link.transport = transport;
        TEST_ASSERT_TRUE(domeStatusFormat(unbounded, sizeof(unbounded), in));
        if (strlen(unbounded) > worst) {
            worst = strlen(unbounded);
            widest.link.transport = transport;
        }
    }
    for (DomeLinkPeerSource source : sources) {
        DomeStatusInputs in = widest;
        in.link.peerSource = source;
        TEST_ASSERT_TRUE(domeStatusFormat(unbounded, sizeof(unbounded), in));
        if (strlen(unbounded) > worst) {
            worst = strlen(unbounded);
            widest.link.peerSource = source;
        }
    }
    const DomeUploadOutcome outcomes[] = {DomeUploadOutcome::kNone, DomeUploadOutcome::kComplete,
                                          DomeUploadOutcome::kOversize, DomeUploadOutcome::kFailed,
                                          DomeUploadOutcome::kNoImage,
                                          DomeUploadOutcome::kWrongFirmware};
    for (DomeUploadOutcome outcome : outcomes) {
        DomeStatusInputs in = widest;
        in.uploadOutcome = outcome;
        TEST_ASSERT_TRUE(domeStatusFormat(unbounded, sizeof(unbounded), in));
        if (strlen(unbounded) > worst) {
            worst = strlen(unbounded);
            widest.uploadOutcome = outcome;
        }
    }
    char message[128];
    snprintf(message, sizeof(message), "widest document %u B + %u B kept for later keys",
             (unsigned)worst,
             (unsigned)(kDomeStatusReservedHealthBytes + kDomeStatusReservedSleepEstopBytes));
    TEST_ASSERT_LESS_THAN_UINT32_MESSAGE(
        (uint32_t)kDomeStatusJsonBytes,
        (uint32_t)(worst + kDomeStatusReservedHealthBytes + kDomeStatusReservedSleepEstopBytes),
        message);
    TEST_ASSERT_TRUE(domeStatusFormat(unbounded, sizeof(unbounded), widest));
    TEST_ASSERT_TRUE(domeStatusFormat(bounded, sizeof(bounded), widest));
    TEST_ASSERT_EQUAL_STRING(unbounded, bounded);
}

void test_the_health_keys_at_their_widest_fit_the_room_kept_for_them(void) {
    static char out[kDomeStatusJsonBytes];
    const DomeStatusInputs in = widestInputs();
    TEST_ASSERT_TRUE(domeStatusFormat(out, sizeof(out), in));
    const char* start = strstr(out, ",\"acceptMinLargestBlockSeen\"");
    TEST_ASSERT_NOT_NULL(start);
    // From the first of the three keys to the document's closing brace.
    const size_t used = strlen(start) - 1;
    char message[96];
    snprintf(message, sizeof(message), "the health keys take %u B at their widest", (unsigned)used);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32_MESSAGE(415, (uint32_t)used, message);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32_MESSAGE((uint32_t)kDomeStatusHealthKeysBytes, (uint32_t)used, message);
    TEST_ASSERT_EQUAL_UINT32(415, (uint32_t)(kDomeStatusHealthKeysBytes + kDomeStatusReservedHealthBytes));
}

void test_the_health_keys_read_back(void) {
    static char out[kDomeStatusJsonBytes];
    DomeStatusInputs in = widestInputs();
    in.acceptMinLargestBlockSeen = 9716;
    in.health = {};
    in.health.judged = true;
    in.health.worst = DomeHealthState::kWarn;
    in.health.codes[in.health.codeCount++] = DomeHealthCode::heap_low;
    in.health.codes[in.health.codeCount++] = DomeHealthCode::web_refused;
    TEST_ASSERT_TRUE(domeStatusFormat(out, sizeof(out), in));
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, out) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_INT32(9716, doc["acceptMinLargestBlockSeen"].as<int32_t>());
    TEST_ASSERT_EQUAL_STRING("warn", doc["healthWorst"].as<const char*>());
    TEST_ASSERT_EQUAL_UINT32(2, doc["healthCodes"].size());
    TEST_ASSERT_EQUAL_STRING("heap_low", doc["healthCodes"][0].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("web_refused", doc["healthCodes"][1].as<const char*>());

    // A healthy dome: ok and no codes.
    in.health = {};
    in.health.judged = true;
    in.health.worst = DomeHealthState::kOk;
    TEST_ASSERT_TRUE(domeStatusFormat(out, sizeof(out), in));
    JsonDocument ok;
    TEST_ASSERT_TRUE(deserializeJson(ok, out) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("ok", ok["healthWorst"].as<const char*>());
    TEST_ASSERT_EQUAL_UINT32(0, ok["healthCodes"].size());
    TEST_ASSERT_TRUE(ok["healthCodes"].is<JsonArray>());
}

void test_before_the_first_judging_there_is_no_health_key_not_an_ok(void) {
    static char out[kDomeStatusJsonBytes];
    DomeStatusInputs in = widestInputs();
    in.acceptMinLargestBlockSeen = UINT32_MAX;
    in.health = {};
    TEST_ASSERT_TRUE(domeStatusFormat(out, sizeof(out), in));
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, out) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_INT32(-1, doc["acceptMinLargestBlockSeen"].as<int32_t>());
    TEST_ASSERT_TRUE(doc["healthWorst"].isNull());
    TEST_ASSERT_TRUE(doc["healthCodes"].isNull());
}

void test_a_document_that_would_not_fit_is_refused_not_cut(void) {
    char tiny[64];
    TEST_ASSERT_FALSE(domeStatusFormat(tiny, sizeof(tiny), widestInputs()));
    TEST_ASSERT_EQUAL_STRING("", tiny);
}

void test_the_keys_read_back_with_the_body_memory_names(void) {
    static char out[kDomeStatusJsonBytes];
    DomeStatusInputs in = widestInputs();
    in.firmwareVersion = "v1.11.1-52-gc49214af";
    in.heapFree = 101;
    in.heapMin = 102;
    in.heapLargestBlock = 103;
    in.heapLargest8bit = 104;
    in.failedAllocs = 5;
    in.httpSocketsOpen = 3;
    in.uploadOutcome = DomeUploadOutcome::kNoImage;
    in.updateState = "proven";
    in.previousVersion = "v1.11.0";
    in.canGoBack = true;
    TEST_ASSERT_TRUE(domeStatusFormat(out, sizeof(out), in));
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, out) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("protor2astropixels", doc["firmware"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("v1.11.1-52-gc49214af", doc["firmwareVersion"].as<const char*>());
    TEST_ASSERT_EQUAL_UINT32(101, doc["heapFree"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(102, doc["heapMin"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(103, doc["heapLargestBlock"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(104, doc["heapLargest8bit"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(5, doc["failedAllocs"].as<uint32_t>());
    TEST_ASSERT_EQUAL_INT(3, doc["httpSocketsOpen"].as<int>());
    TEST_ASSERT_EQUAL_STRING("no image", doc["uploadOutcome"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("proven", doc["update"]["state"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("v1.11.0", doc["update"]["previousVersion"].as<const char*>());
    TEST_ASSERT_TRUE(doc["update"]["canGoBack"].as<bool>());
    const char* keys[] = {"uptimeMs", "resetReason", "sseClients", "sseClientsPeak", "sseEvicted",
                          "refusedSseCap", "refusedHeapFloor",
                          "refusedHeapFloorDiag", "tcpAcceptRejectRate", "tcpAcceptRejectHeap",
                          "refusedInflightCap", "busyRecoveryPagesServed",
                          "responseDeadlineClosures", "loopMaxMs", "loopOverruns"};
    for (const char* key : keys) {
        TEST_ASSERT_FALSE_MESSAGE(doc[key].isNull(), key);
    }
}

void test_the_wifi_keys_read_back_with_the_body_flat_names(void) {
    static char out[kDomeStatusJsonBytes];
    DomeStatusInputs in = widestInputs();
    in.wifi.posture = DomeWifiPosture::kStation;
    strcpy(in.wifi.ssid, "Shop \"north\"");
    in.wifi.ip = domeIpPack(10, 0, 0, 30);
    in.wifi.rssi = -67;
    in.wifi.lastError = DomeWifiError::kOther;
    in.wifi.lastReason = 205;
    in.wifi.apPasswordIsDefault = true;
    in.wifi.reconnects = 3;
    in.wifi.wifiConnected = true;
    TEST_ASSERT_TRUE(domeStatusFormat(out, sizeof(out), in));
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, out) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("station", doc["wifi"]["mode"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("Shop \"north\"", doc["wifi"]["ssid"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("10.0.0.30", doc["wifi"]["ip"].as<const char*>());
    TEST_ASSERT_EQUAL_INT(-67, doc["wifi"]["rssi"].as<int>());
    TEST_ASSERT_EQUAL_STRING("205", doc["wifi"]["lastError"].as<const char*>());
    TEST_ASSERT_TRUE(doc["wifi"]["apPasswordIsDefault"].as<bool>());
    TEST_ASSERT_EQUAL_UINT32(3, doc["wifi"]["reconnects"].as<uint32_t>());
    TEST_ASSERT_TRUE(doc["wifiConnected"].as<bool>());
    TEST_ASSERT_FALSE(doc["wifiClientConnected"].as<bool>());
    TEST_ASSERT_EQUAL_INT(-67, doc["wifiRssi"].as<int>());

    // No address: an empty ip.
    in.wifi.ip = 0;
    TEST_ASSERT_TRUE(domeStatusFormat(out, sizeof(out), in));
    JsonDocument none;
    TEST_ASSERT_TRUE(deserializeJson(none, out) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("", none["wifi"]["ip"].as<const char*>());
}

void test_the_link_keys_read_back(void) {
    static char out[kDomeStatusJsonBytes];
    DomeStatusInputs in = widestInputs();
    in.link.transport = DOME_LINK_TRANSPORT_UART;
    in.link.bodyIp = domeIpPack(10, 0, 0, 20);
    strcpy(in.link.bodyHost, "artoo");
    in.link.peerSource = DomeLinkPeerSource::kPaid;
    in.link.hbRxSerial = 11;
    in.link.hbRxUdp = 12;
    in.link.rxOverflow = 13;
    in.link.rxUnrecognised = 14;
    in.link.mdnsLookupFails = 15;
    in.link.cmdBadLine = 16;
    in.link.txDropped = 17;
    in.link.shareReceived = 18;
    in.link.shareDropped = 19;
    TEST_ASSERT_TRUE(domeStatusFormat(out, sizeof(out), in));
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, out) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("uart", doc["link"]["transport"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("10.0.0.20", doc["link"]["bodyIp"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("artoo", doc["link"]["bodyHost"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("paid", doc["link"]["peerSource"].as<const char*>());
    TEST_ASSERT_EQUAL_UINT32(11, doc["link"]["hbRxSerial"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(12, doc["link"]["hbRxUdp"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(13, doc["link"]["rxOverflow"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(14, doc["link"]["rxUnrecognised"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(15, doc["link"]["mdnsLookupFails"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(16, doc["cmd"]["badLine"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(17, doc["link"]["txDropped"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(18, doc["wifiShare"]["received"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(19, doc["wifiShare"]["dropped"].as<uint32_t>());

    // No body known: an empty address and host.
    in.link.bodyIp = 0;
    in.link.bodyHost[0] = '\0';
    in.link.peerSource = DomeLinkPeerSource::kNone;
    TEST_ASSERT_TRUE(domeStatusFormat(out, sizeof(out), in));
    JsonDocument none;
    TEST_ASSERT_TRUE(deserializeJson(none, out) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("", none["link"]["bodyIp"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("", none["link"]["bodyHost"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("none", none["link"]["peerSource"].as<const char*>());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_every_key_at_its_longest_fits_with_the_room_kept);
    RUN_TEST(test_the_health_keys_at_their_widest_fit_the_room_kept_for_them);
    RUN_TEST(test_the_health_keys_read_back);
    RUN_TEST(test_before_the_first_judging_there_is_no_health_key_not_an_ok);
    RUN_TEST(test_a_document_that_would_not_fit_is_refused_not_cut);
    RUN_TEST(test_the_keys_read_back_with_the_body_memory_names);
    RUN_TEST(test_the_wifi_keys_read_back_with_the_body_flat_names);
    RUN_TEST(test_the_link_keys_read_back);
    return UNITY_END();
}
