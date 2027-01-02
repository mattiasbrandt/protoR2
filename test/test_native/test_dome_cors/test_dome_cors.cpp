// =============================================================================
// test/test_native/test_dome_cors/test_dome_cors.cpp
//
// The dome's allowed origins (astropixels/src/web/dome_origin.h): the linked
// body's origins, from the #PAID heard on the slip ring and the body address
// set on the dome's WiFi page, join the dome's own. An answer to an allowed
// origin carries Access-Control-Allow-Origin with that origin and Vary:
// Origin, on the status, the event stream (its 503 too) and the embedded
// /body/ files; a foreign GET is answered as before, without them; a foreign
// POST answers 403, does not act and is counted in web.originRefused.
// =============================================================================
#include <unity.h>

#include <stdio.h>
#include <string.h>

#include "../../../astropixels/src/web/dome_origin.h"
#include "../../../astropixels/src/web/dome_pages.h"
#include "../../../astropixels/src/web/dome_status.h"
#include "../../../astropixels/src/web/events.h"
#include "web_request.h"
#include "web_event_stream_test_hooks.h"
#include "web_request_test_backend.h"

namespace {

constexpr uint32_t ip(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    return a << 24 | b << 16 | c << 8 | d;
}

constexpr uint32_t kDomeIp = ip(192, 168, 50, 23);
constexpr uint32_t kBodyIp = ip(192, 168, 50, 10);
constexpr uint32_t kManualBodyIp = ip(192, 168, 50, 11);

uint8_t g_stored[16] = {1, 2, 3};
const DomePageEntry kTable[] = {
    {"/body/maintenance.js", "application/javascript", g_stored, sizeof(g_stored)},
    {"/body/shared/dome_words.js", "application/javascript", g_stored, sizeof(g_stored)},
};

unsigned g_acted = 0;

void act(WebRequest& req) {
    g_acted++;
    req.send(200, "application/json", "{\"ok\":true}");
}

void statusAnswer(WebRequest& req) {
    req.send(200, "application/json", "{\"firmware\":\"protor2astropixels\"}");
}

void pagesAnswer(WebRequest& req) {
    domePageAnswer(req, kTable, sizeof(kTable) / sizeof(kTable[0]));
}

DomeOrigins ownOnly() {
    DomeOrigins o = {};
    o.ownIp = kDomeIp;
    return o;
}

DomeOrigins withPaid(const char* host) {
    DomeOrigins o = ownOnly();
    o.paidBodyIp = kBodyIp;
    strncpy(o.paidBodyHost, host, sizeof(o.paidBodyHost) - 1);
    return o;
}

// The value staged for name, or null.
const char* staged(const WebRequestTestBackend& b, const char* name) {
    for (size_t i = 0; i < b.headerCount; i++) {
        if (strcmp(b.headers[i].name, name) == 0) {
            return b.headers[i].value;
        }
    }
    return nullptr;
}

void assertAllowedHeaders(const WebRequestTestBackend& b, const char* origin) {
    TEST_ASSERT_NOT_NULL(staged(b, "Access-Control-Allow-Origin"));
    TEST_ASSERT_EQUAL_STRING(origin, staged(b, "Access-Control-Allow-Origin"));
    TEST_ASSERT_NOT_NULL(staged(b, "Vary"));
    TEST_ASSERT_EQUAL_STRING("Origin", staged(b, "Vary"));
}

void assertNoCorsHeaders(const WebRequestTestBackend& b) {
    TEST_ASSERT_NULL(staged(b, "Access-Control-Allow-Origin"));
    TEST_ASSERT_NULL(staged(b, "Vary"));
}

struct Request {
    WebRequestTestParam headers[1];
    WebRequestTestBackend backend;
};

// A request from origin (null for none) for path.
void build(Request& r, const char* origin, const char* path, bool isGet) {
    r.headers[0] = {"Origin", origin};
    r.backend.requestHeaders = origin != nullptr ? r.headers : nullptr;
    r.backend.requestHeaderCount = origin != nullptr ? 1 : 0;
    r.backend.path = path;
    r.backend.isGet = isGet;
}

}  // namespace

void setUp(void) {
    g_acted = 0;
    g_test_event_stream_clients = 0;
}

void tearDown(void) {
}

void test_the_paid_body_origin_gets_the_header_on_status_events_and_body_files(void) {
    const DomeOrigins origins = withPaid("artoo");
    const char* bodyOrigins[] = {"http://192.168.50.10", "http://artoo.local"};
    for (const char* origin : bodyOrigins) {
        Request status;
        build(status, origin, "/api/status", true);
        WebRequest statusReq(&status.backend);
        domeGetAnswered(statusReq, origins, statusAnswer);
        TEST_ASSERT_EQUAL_INT(200, status.backend.sentCode);
        assertAllowedHeaders(status.backend, origin);

        Request events;
        build(events, origin, "/api/events", true);
        WebRequest eventsReq(&events.backend);
        domeGetAnswered(eventsReq, origins, domeHandleEventsGet);
        TEST_ASSERT_TRUE(events.backend.eventStreamStarted);
        assertAllowedHeaders(events.backend, origin);

        const char* files[] = {"/body/maintenance.js", "/body/shared/dome_words.js"};
        for (const char* path : files) {
            Request file;
            build(file, origin, path, true);
            WebRequest fileReq(&file.backend);
            domeGetAnswered(fileReq, origins, pagesAnswer);
            TEST_ASSERT_TRUE(file.backend.sentChunked);
            assertAllowedHeaders(file.backend, origin);
            // The file's own headers still go with it.
            TEST_ASSERT_EQUAL_STRING("gzip", staged(file.backend, "Content-Encoding"));
            TEST_ASSERT_EQUAL_STRING("no-cache", staged(file.backend, "Cache-Control"));
        }
    }
}

void test_a_refusal_the_page_reads_carries_the_header_too(void) {
    // A third stream's busy, and a miss: without the header the page would
    // see a network failure instead of the answer.
    const DomeOrigins origins = withPaid("artoo");
    Request busy;
    build(busy, "http://artoo.local", "/api/events", true);
    g_test_event_stream_clients = kDomeEventStreamsMax;
    WebRequest busyReq(&busy.backend);
    domeGetAnswered(busyReq, origins, domeHandleEventsGet);
    TEST_ASSERT_EQUAL_INT(503, busy.backend.sentCode);
    assertAllowedHeaders(busy.backend, "http://artoo.local");

    Request miss;
    build(miss, "http://artoo.local", "/body/nothing.js", true);
    WebRequest missReq(&miss.backend);
    domeGetAnswered(missReq, origins, pagesAnswer);
    TEST_ASSERT_EQUAL_INT(404, miss.backend.sentCode);
    assertAllowedHeaders(miss.backend, "http://artoo.local");
}

void test_the_manual_body_ip_is_an_allowed_origin(void) {
    DomeOrigins origins = ownOnly();
    origins.manualBodyIp = kManualBodyIp;
    Request r;
    build(r, "http://192.168.50.11", "/api/status", true);
    WebRequest req(&r.backend);
    domeGetAnswered(req, origins, statusAnswer);
    assertAllowedHeaders(r.backend, "http://192.168.50.11");
}

void test_a_foreign_get_is_answered_as_before_without_the_header(void) {
    const DomeOrigins origins = withPaid("artoo");
    Request r;
    build(r, "http://evil.example", "/api/status", true);
    WebRequest req(&r.backend);
    domeGetAnswered(req, origins, statusAnswer);
    TEST_ASSERT_EQUAL_INT(200, r.backend.sentCode);
    assertNoCorsHeaders(r.backend);

    Request bare;
    build(bare, nullptr, "/api/status", true);
    WebRequest bareReq(&bare.backend);
    domeGetAnswered(bareReq, origins, statusAnswer);
    TEST_ASSERT_EQUAL_INT(200, bare.backend.sentCode);
    assertNoCorsHeaders(bare.backend);
}

void test_a_post_from_an_unknown_origin_answers_403_does_not_act_and_is_counted(void) {
    const DomeOrigins origins = withPaid("artoo");
    const uint32_t before = domeOriginRefusedCount();
    Request r;
    build(r, "http://evil.example", "/api/reboot", false);
    WebRequest req(&r.backend);
    domePostGuarded(req, origins, act);
    TEST_ASSERT_EQUAL_UINT(0, g_acted);
    TEST_ASSERT_EQUAL_INT(403, r.backend.sentCode);
    TEST_ASSERT_NOT_NULL(strstr(r.backend.sentBody, "\"result\":\"blocked\""));
    assertNoCorsHeaders(r.backend);
    TEST_ASSERT_EQUAL_UINT32(before + 1, domeOriginRefusedCount());

    // The status reports it as web.originRefused.
    static char status[kDomeStatusJsonBytes];
    DomeStatusInputs in = {};
    in.originRefused = domeOriginRefusedCount();
    TEST_ASSERT_TRUE(domeStatusFormat(status, sizeof(status), in));
    char expected[48];
    snprintf(expected, sizeof(expected), "\"web\":{\"originRefused\":%lu}",
             (unsigned long)domeOriginRefusedCount());
    TEST_ASSERT_NOT_NULL(strstr(status, expected));
}

void test_a_post_without_an_origin_acts(void) {
    const uint32_t before = domeOriginRefusedCount();
    Request r;
    build(r, nullptr, "/api/reboot", false);
    WebRequest req(&r.backend);
    domePostGuarded(req, ownOnly(), act);
    TEST_ASSERT_EQUAL_UINT(1, g_acted);
    TEST_ASSERT_EQUAL_INT(200, r.backend.sentCode);
    TEST_ASSERT_EQUAL_UINT32(before, domeOriginRefusedCount());
}

void test_a_post_from_the_linked_body_acts_with_the_header(void) {
    Request r;
    build(r, "http://artoo.local", "/upload/firmware", false);
    WebRequest req(&r.backend);
    domePostGuarded(req, withPaid("artoo"), act);
    TEST_ASSERT_EQUAL_UINT(1, g_acted);
    assertAllowedHeaders(r.backend, "http://artoo.local");
}

void test_before_any_paid_or_manual_ip_only_the_domes_own_origins_are_allowed(void) {
    const DomeOrigins origins = ownOnly();
    TEST_ASSERT_EQUAL(DomeOriginKind::kOwn, domeOriginJudge("http://192.168.50.23", origins));
    TEST_ASSERT_EQUAL(DomeOriginKind::kOwn, domeOriginJudge("http://192.168.4.1", origins));
    TEST_ASSERT_EQUAL(DomeOriginKind::kOwn, domeOriginJudge("http://astropixelsplus.local", origins));
    TEST_ASSERT_EQUAL(DomeOriginKind::kForeign, domeOriginJudge("http://192.168.50.10", origins));
    TEST_ASSERT_EQUAL(DomeOriginKind::kForeign, domeOriginJudge("http://artoo.local", origins));
    // Any other host on the LAN is foreign, the dome's UDP peer included. That
    // a #PAID by UDP or /api/cmd never sets the body's address is the line
    // table's, proven in test_dome_body_link
    // (test_paid_counts_only_from_the_slip_ring_with_from_body).
    TEST_ASSERT_EQUAL(DomeOriginKind::kForeign, domeOriginJudge("http://192.168.50.99", origins));
    TEST_ASSERT_EQUAL(DomeOriginKind::kAbsent, domeOriginJudge(nullptr, origins));
    TEST_ASSERT_EQUAL(DomeOriginKind::kAbsent, domeOriginJudge("", origins));
}

void test_the_body_host_name_is_matched_strictly(void) {
    // The #PAID host may arrive in any case; a browser's Origin is lower case.
    const DomeOrigins upper = withPaid("Artoo");
    TEST_ASSERT_EQUAL(DomeOriginKind::kLinkedBody, domeOriginJudge("http://artoo.local", upper));
    TEST_ASSERT_EQUAL(DomeOriginKind::kLinkedBody, domeOriginJudge("http://ARTOO.LOCAL", upper));

    const DomeOrigins origins = withPaid("artoo");
    const char* foreign[] = {
        "http://artoo.local.",         // a trailing dot is another origin
        "http://artoo.local:80",       // a browser never writes the default port
        "http://artoo.local:8080",
        "https://artoo.local",
        "http://artoo.local/",
        "http://artoo",
        "http://xartoo.local",
        "http://artoo.local.evil.example",
        "http://192.168.50.10:80",
        "http://192.168.50.10.evil.example",
        "http://192.168.050.10",
    };
    for (const char* origin : foreign) {
        TEST_ASSERT_EQUAL_MESSAGE(DomeOriginKind::kForeign, domeOriginJudge(origin, origins), origin);
    }

    // A #PAID with no host, and an address of 0, add no origin.
    DomeOrigins noHost = ownOnly();
    noHost.paidBodyIp = kBodyIp;
    TEST_ASSERT_EQUAL(DomeOriginKind::kForeign, domeOriginJudge("http://.local", noHost));
    TEST_ASSERT_EQUAL(DomeOriginKind::kLinkedBody, domeOriginJudge("http://192.168.50.10", noHost));
    DomeOrigins none = {};
    TEST_ASSERT_EQUAL(DomeOriginKind::kForeign, domeOriginJudge("http://0.0.0.0", none));
    TEST_ASSERT_EQUAL(DomeOriginKind::kOwn, domeOriginJudge("http://192.168.4.1", none));
}

void test_the_header_echoes_the_request_origin_and_never_a_star(void) {
    // An Origin longer than any allowed one is foreign, whatever it starts with.
    char longOrigin[kDomeOriginMax + 20];
    memset(longOrigin, 'a', sizeof(longOrigin) - 1);
    longOrigin[sizeof(longOrigin) - 1] = '\0';
    memcpy(longOrigin, "http://artoo.local", 18);
    Request r;
    build(r, longOrigin, "/api/status", true);
    WebRequest req(&r.backend);
    domeGetAnswered(req, withPaid("artoo"), statusAnswer);
    assertNoCorsHeaders(r.backend);

    Request upper;
    build(upper, "http://ARTOO.LOCAL", "/api/status", true);
    WebRequest upperReq(&upper.backend);
    domeGetAnswered(upperReq, withPaid("artoo"), statusAnswer);
    assertAllowedHeaders(upper.backend, "http://ARTOO.LOCAL");
}

// The upload judges its Origin at the first chunk, before any byte reaches
// the flash; its completion answers by that verdict, whatever the list of
// origins has become since (a new #PAID mid-upload).
void test_an_upload_completion_answers_by_its_first_chunks_verdict(void) {
    DomeUploadGate gate = {};
    domeUploadGateChunk(gate, 0, false, false, false);
    domeUploadGateChunk(gate, 4096, true, false, false);
    DomeUploadVerdict done = domeUploadGateDone(gate, true);
    TEST_ASSERT_FALSE(done.refused);
    TEST_ASSERT_FALSE(done.busy);

    domeUploadGateChunk(gate, 0, false, true, false);
    domeUploadGateChunk(gate, 4096, true, true, false);
    done = domeUploadGateDone(gate, false);
    TEST_ASSERT_TRUE(done.refused);

    domeUploadGateChunk(gate, 0, true, false, true);
    done = domeUploadGateDone(gate, false);
    TEST_ASSERT_FALSE(done.refused);
    TEST_ASSERT_TRUE(done.busy);
}

void test_an_upload_with_no_chunk_is_judged_at_its_completion(void) {
    DomeUploadGate gate = {};
    TEST_ASSERT_TRUE(domeUploadGateDone(gate, true).refused);
    TEST_ASSERT_FALSE(domeUploadGateDone(gate, false).refused);
}

void test_an_aborted_upload_leaves_no_verdict_for_the_next(void) {
    // Foreign and cut off before its final chunk: its completion never ran.
    DomeUploadGate gate = {};
    domeUploadGateChunk(gate, 0, false, true, true);
    DomeUploadVerdict next = domeUploadGateDone(gate, false);
    TEST_ASSERT_FALSE(next.refused);
    TEST_ASSERT_FALSE(next.busy);

    // Allowed and cut off: a foreign request that carries no chunk is still refused.
    domeUploadGateChunk(gate, 0, false, false, false);
    TEST_ASSERT_TRUE(domeUploadGateDone(gate, true).refused);
    // And the gate is clear after every completion.
    TEST_ASSERT_FALSE(domeUploadGateDone(gate, false).refused);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_the_paid_body_origin_gets_the_header_on_status_events_and_body_files);
    RUN_TEST(test_a_refusal_the_page_reads_carries_the_header_too);
    RUN_TEST(test_the_manual_body_ip_is_an_allowed_origin);
    RUN_TEST(test_a_foreign_get_is_answered_as_before_without_the_header);
    RUN_TEST(test_a_post_from_an_unknown_origin_answers_403_does_not_act_and_is_counted);
    RUN_TEST(test_a_post_without_an_origin_acts);
    RUN_TEST(test_a_post_from_the_linked_body_acts_with_the_header);
    RUN_TEST(test_before_any_paid_or_manual_ip_only_the_domes_own_origins_are_allowed);
    RUN_TEST(test_the_body_host_name_is_matched_strictly);
    RUN_TEST(test_the_header_echoes_the_request_origin_and_never_a_star);
    RUN_TEST(test_an_upload_completion_answers_by_its_first_chunks_verdict);
    RUN_TEST(test_an_upload_with_no_chunk_is_judged_at_its_completion);
    RUN_TEST(test_an_aborted_upload_leaves_no_verdict_for_the_next);
    return UNITY_END();
}
