// =============================================================================
// test/test_native/test_dome_health_detail/test_dome_health_detail.cpp
//
// GET /api/health/detail on the dome (astropixels/src/health/detail.h): the
// body sent in 64 B chunks equals the body sent whole and parses as JSON; a
// live counter changed between two chunks does not change what is sent; every
// body key this slice reports is in its group, with the body's name; and GET
// /api/health carries the body's HealthSnapshot keys that apply.
// =============================================================================
#include <unity.h>

#include <ArduinoJson.h>
#include <string.h>

#include "../../../astropixels/src/health/detail.h"
#include "web_request_test_backend.h"

namespace {

// What the port reads from: the "live" sources of a test.
DomeHealthDetail g_live = {};
unsigned g_reads = 0;

void readLive(DomeHealthDetail* out) {
    g_reads++;
    *out = g_live;
}

const DomeHealthPort kPort = {readLive};

void setLive() {
    g_live = {};
    g_live.firmwareVersion = "v1.0.0";
    g_live.uptimeMs = 812345;
    g_live.resetReason = "BROWNOUT";
    g_live.heap = {61234, 40112, 31744};
    g_live.heapLargest8bit = 31744;
    g_live.allocBlocks = 402;
    g_live.fragRatio = 0.482f;
    g_live.failedAlloc.count = 2;
    g_live.failedAlloc.lastSize = 4096;
    g_live.failedAlloc.lastCaps = 0x1800;
    g_live.failedAlloc.lastMs = 812000;
    g_live.failedAlloc.btDepth = 2;
    g_live.failedAlloc.bt[0] = 0x400d1234;
    g_live.failedAlloc.bt[1] = 0x400d5678;
    g_live.loop.gapTimed = true;
    g_live.loop.busyPct = 7;
    g_live.loop.work = {900, 12000, 5012, 2100, 1800, 780000, {3, 700000}};
    g_live.loop.gap = {10100, 40000, 6000, 21000, 12000, 780000, {0, 0}};
    g_live.cpuRead = true;
    g_live.cpuPct[0] = 18;
    g_live.cpuPct[1] = 7;
    g_live.stacks[0] = {"loopTask", 8704, 3120, true};
    g_live.stacks[1] = {"httpd", 8192, 0, false};
    g_live.stacks[2] = {"WebEvents", 6144, 1296, true};
    g_live.stacks[3] = {"DomeNet", 5120, 900, true};
    g_live.stacks[4] = {"DomeLink", 4096, 1500, true};
    g_live.stacks[5] = {"ArduinoOTA", 4096, 0, false};
    g_live.queues[0] = {"ownerRequests", 0, 4, {0, 0}};
    g_live.queues[1] = {"netEvents", 1, 16, {3, 800000}};
    g_live.queueOverflowCount = 3;
    DomeWebReading& w = g_live.web;
    w.inflightRequests = 1;
    w.inflightRequestsPeak = 3;
    w.refusedHeapFloor = 2;
    w.acceptMinLargestBlockSeen = UINT32_MAX;
    w.httpSocketsOpen = 2;
    w.httpSocketsOpenPeak = 4;
    w.responseMaxMs = 180;
    w.sseClients = 1;
    w.lastRefusalMs = 800000;
    w.lastRefusalBy = DomeWebRefusal::kRefusedHeapFloor;
}

void sendDetail(WebRequestTestBackend& backend, size_t chunk) {
    backend.chunkCapacity = chunk;
    WebRequest req(&backend);
    domeHealthDetailGet(req, kPort);
}

void parse(JsonDocument& doc, const char* body) {
    const DeserializationError err = deserializeJson(doc, body);
    TEST_ASSERT_TRUE_MESSAGE(err == DeserializationError::Ok, err.c_str());
}

}  // namespace

void setUp(void) {
    setLive();
    g_reads = 0;
}

void tearDown(void) {
}

void test_sent_in_64_byte_chunks_it_equals_the_body_sent_whole(void) {
    static WebRequestTestBackend small;
    static WebRequestTestBackend whole;
    sendDetail(small, 64);
    sendDetail(whole, kWebRequestTestChunkMax);
    TEST_ASSERT_TRUE(small.sentChunked);
    TEST_ASSERT_EQUAL_INT(200, small.sentCode);
    TEST_ASSERT_EQUAL_STRING("application/json", small.sentContentType);
    TEST_ASSERT_GREATER_THAN_UINT32(64, (uint32_t)small.sentBodyLength);
    TEST_ASSERT_LESS_THAN_UINT32(sizeof(small.sentBody), (uint32_t)small.sentBodyLength);
    TEST_ASSERT_EQUAL_UINT32(whole.sentBodyLength, small.sentBodyLength);
    TEST_ASSERT_EQUAL_STRING(whole.sentBody, small.sentBody);
    JsonDocument doc;
    parse(doc, small.sentBody);
    TEST_ASSERT_EQUAL_STRING("protor2astropixels", doc["firmware"].as<const char*>());
}

void test_a_counter_changed_between_chunks_does_not_change_the_output(void) {
    static WebRequestTestBackend whole;
    sendDetail(whole, kWebRequestTestChunkMax);
    TEST_ASSERT_EQUAL_UINT(1, g_reads);

    // The same answer, taken chunk by chunk, with the live sources moving
    // after the first chunk: every later byte still comes from the copy.
    static char assembled[16384];
    uint8_t chunk[64];
    size_t offset = domeHealthDetailFill(chunk, sizeof(chunk), 0);
    memcpy(assembled, chunk, offset);
    g_live.heap.free = 7;
    g_live.failedAlloc.count = 123456789;
    g_live.web.refusedHeapFloor = 4000000000u;
    g_live.stacks[0].freeBytes = 1;
    g_live.uptimeMs = 999999999;
    for (;;) {
        const size_t n = domeHealthDetailFill(chunk, sizeof(chunk), offset);
        if (n == 0) {
            break;
        }
        memcpy(assembled + offset, chunk, n);
        offset += n;
    }
    assembled[offset] = '\0';
    TEST_ASSERT_EQUAL_UINT(1, g_reads);
    TEST_ASSERT_EQUAL_UINT32(whole.sentBodyLength, offset);
    TEST_ASSERT_EQUAL_STRING(whole.sentBody, assembled);
}

void test_every_body_key_is_in_its_group(void) {
    static WebRequestTestBackend b;
    sendDetail(b, 64);
    JsonDocument doc;
    parse(doc, b.sentBody);

    const char* top[] = {"firmware", "firmwareVersion", "uptimeMs", "resetReason", "queueOverflowCount"};
    for (const char* key : top) {
        TEST_ASSERT_FALSE_MESSAGE(doc[key].isNull(), key);
    }
    const char* memory[] = {"heapFree",     "heapMin",   "heapLargestBlock", "heapLargest8bit", "allocBlocks",
                            "fragRatio",    "failedAllocs", "failedAllocAgeMs", "lastFail"};
    for (const char* key : memory) {
        TEST_ASSERT_FALSE_MESSAGE(doc["memory"][key].isNull(), key);
    }
    const char* web[] = {"inflightRequests",    "inflightRequestsPeak",   "refusedInflightCap",
                         "refusedHeapFloor",    "refusedHeapFloorDiag",   "busyRecoveryPagesServed",
                         "tcpAcceptRejectHeap", "tcpAcceptRejectRate",    "tcpAcceptRejectAgeMs",
                         "acceptGuardLastUs",   "acceptGuardMaxUs",       "acceptRejectLargestBlock",
                         "acceptMinLargestBlockSeen", "httpSocketsAccepted", "httpSocketsOpen",
                         "httpSocketsOpenPeak", "httpSocketsUntracked",   "httpRequestsServed",
                         "responseDeadlineClosures", "responseDeadlineAgeMs", "responseLastMs",
                         "responseMaxMs",       "sendRetriesWindow",      "sendRetriesMemory",
                         "sendRetryMaxMs",      "sseClients",             "sseClientsPeak",
                         "refusedSseCap",       "sseEvicted",             "sseEvictAgeMs",
                         "originRefused",       "lastRefusalBy",          "lastRefusalAgeMs"};
    for (const char* key : web) {
        TEST_ASSERT_FALSE_MESSAGE(doc["web"][key].isNull(), key);
    }
    const char* loop[] = {"lastUs", "maxUs", "maxAtMs", "recentMaxUs", "gapRecentMaxUs", "gapMaxUs", "busyPct"};
    for (const char* key : loop) {
        TEST_ASSERT_FALSE_MESSAGE(doc["loop"][key].isNull(), key);
    }
    TEST_ASSERT_EQUAL_UINT32(18, doc["cpu"]["core0"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(7, doc["cpu"]["core1"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(kDomeTaskCount, doc["stacks"].size());
    TEST_ASSERT_EQUAL_UINT32(kDomeQueueCount, doc["queues"].size());
    TEST_ASSERT_TRUE(doc["sources"].is<JsonObject>());
    TEST_ASSERT_TRUE(doc["signals"].is<JsonArray>());

    // The values go out under the body's meanings.
    TEST_ASSERT_EQUAL_UINT32(61234, doc["memory"]["heapFree"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(345, doc["memory"]["failedAllocAgeMs"].as<uint32_t>());
    TEST_ASSERT_EQUAL_STRING("0x400d1234", doc["memory"]["lastFail"]["bt"][0].as<const char*>());
    TEST_ASSERT_EQUAL_INT(-1, doc["web"]["acceptMinLargestBlockSeen"].as<int>());
    TEST_ASSERT_EQUAL_INT(-1, doc["web"]["tcpAcceptRejectAgeMs"].as<int>());
    TEST_ASSERT_EQUAL_STRING("refusedHeapFloor", doc["web"]["lastRefusalBy"].as<const char*>());
    TEST_ASSERT_EQUAL_UINT32(12345, doc["web"]["lastRefusalAgeMs"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(3, doc["queues"][1]["drops"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(12345, doc["queues"][1]["dropAgeMs"].as<uint32_t>());
    TEST_ASSERT_EQUAL_INT(-1, doc["queues"][0]["dropAgeMs"].as<int>());
}

void test_a_task_not_running_reads_as_not_read_never_as_zero_free(void) {
    static WebRequestTestBackend b;
    sendDetail(b, 64);
    JsonDocument doc;
    parse(doc, b.sentBody);
    TEST_ASSERT_EQUAL_STRING("httpd", doc["stacks"][1]["name"].as<const char*>());
    TEST_ASSERT_TRUE(doc["stacks"][1]["freeBytes"].isNull());
    TEST_ASSERT_EQUAL_UINT32(8192, doc["stacks"][1]["stackBytes"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(3120, doc["stacks"][0]["freeBytes"].as<uint32_t>());
}

void test_the_signals_are_judged_from_the_copy(void) {
    static WebRequestTestBackend b;
    sendDetail(b, 64);
    JsonDocument doc;
    parse(doc, b.sentBody);
    JsonArray signals = doc["signals"].as<JsonArray>();
    TEST_ASSERT_EQUAL_UINT32(kDomeCoreSignalCount, signals.size());
    TEST_ASSERT_EQUAL_STRING("memory", signals[0]["id"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("fail", signals[0]["state"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("alloc_failed", signals[0]["code"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("loop", signals[1]["id"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("ok", signals[1]["code"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("stacks", signals[2]["id"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("ok", signals[2]["code"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("web", signals[3]["id"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("warn", signals[3]["state"].as<const char*>());
    TEST_ASSERT_EQUAL_STRING("web_refused", signals[3]["code"].as<const char*>());
}

void test_no_failure_yet_leaves_out_the_last_failure_and_no_cpu_yet_is_null(void) {
    g_live.failedAlloc = {};
    g_live.cpuRead = false;
    static WebRequestTestBackend b;
    sendDetail(b, 64);
    JsonDocument doc;
    parse(doc, b.sentBody);
    TEST_ASSERT_EQUAL_UINT32(0, doc["memory"]["failedAllocs"].as<uint32_t>());
    TEST_ASSERT_EQUAL_INT(-1, doc["memory"]["failedAllocAgeMs"].as<int>());
    TEST_ASSERT_FALSE(doc["memory"]["lastFail"].is<JsonObject>());
    TEST_ASSERT_TRUE(doc["cpu"].isNull());
}

void test_text_from_outside_is_escaped(void) {
    g_live.firmwareVersion = "v1\"2\\3";
    static WebRequestTestBackend b;
    sendDetail(b, 64);
    JsonDocument doc;
    parse(doc, b.sentBody);
    TEST_ASSERT_EQUAL_STRING("v1\"2\\3", doc["firmwareVersion"].as<const char*>());
}

void test_health_carries_the_body_keys_that_apply(void) {
    DomeHealthBrief brief = {};
    brief.wifiConnected = true;
    brief.wifiClientConnected = false;
    brief.wifiRssi = -61;
    brief.heap = {61234, 40112, 31744};
    brief.heapLargest8bit = 31000;
    brief.allocBlocks = 402;
    brief.httpSocketsOpen = 2;
    brief.sseClients = 1;
    brief.uptimeMs = 812345;
    brief.resetReason = "POWERON";
    char out[kDomeHealthJsonBytes];
    TEST_ASSERT_TRUE(domeHealthBriefFormat(out, sizeof(out), brief));
    JsonDocument doc;
    parse(doc, out);
    const char* keys[] = {"wifiConnected", "wifiClientConnected", "wifiRssi", "heapFree", "heapMin",
                          "heapLargestBlock", "heapLargest8bit", "allocBlocks", "httpSocketsOpen", "sseClients",
                          "uptimeMs", "resetReason"};
    for (const char* key : keys) {
        TEST_ASSERT_FALSE_MESSAGE(doc[key].isNull(), key);
    }
    TEST_ASSERT_EQUAL_UINT32(12, doc.as<JsonObject>().size());
    TEST_ASSERT_EQUAL_INT(-61, doc["wifiRssi"].as<int>());
    TEST_ASSERT_EQUAL_UINT32(31744, doc["heapLargestBlock"].as<uint32_t>());
    TEST_ASSERT_TRUE(doc["littleFsReady"].isNull());
    TEST_ASSERT_TRUE(doc["sbusSignalLost"].isNull());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_sent_in_64_byte_chunks_it_equals_the_body_sent_whole);
    RUN_TEST(test_a_counter_changed_between_chunks_does_not_change_the_output);
    RUN_TEST(test_every_body_key_is_in_its_group);
    RUN_TEST(test_a_task_not_running_reads_as_not_read_never_as_zero_free);
    RUN_TEST(test_the_signals_are_judged_from_the_copy);
    RUN_TEST(test_no_failure_yet_leaves_out_the_last_failure_and_no_cpu_yet_is_null);
    RUN_TEST(test_text_from_outside_is_escaped);
    RUN_TEST(test_health_carries_the_body_keys_that_apply);
    return UNITY_END();
}
