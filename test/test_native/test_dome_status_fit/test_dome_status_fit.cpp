// =============================================================================
// test/test_native/test_dome_status_fit/test_dome_status_fit.cpp
//
// The dome's GET /api/status (astropixels/src/web/dome_status.h): every key at
// its longest, plus the room kept for the keys later changes add, fits the one
// buffer, and the document reads back with the body's memory and WiFi names.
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

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_every_key_at_its_longest_fits_with_the_room_kept);
    RUN_TEST(test_a_document_that_would_not_fit_is_refused_not_cut);
    RUN_TEST(test_the_keys_read_back_with_the_body_memory_names);
    RUN_TEST(test_the_wifi_keys_read_back_with_the_body_flat_names);
    return UNITY_END();
}
