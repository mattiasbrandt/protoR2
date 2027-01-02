// =============================================================================
// test/test_native/test_dome_origin/test_dome_origin.cpp
//
// The Origin rule for the dome's POSTs (astropixels/src/web/dome_origin.h): a
// foreign Origin answers 403 and does not act, even when Host names the dome;
// the dome's own origins, or no Origin at all, act. The linked body's origins
// are test_dome_cors's.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "../../../astropixels/src/web/dome_origin.h"
#include "web_request.h"
#include "web_request_test_backend.h"

namespace {

// The dome at 192.168.50.23, with no body heard yet.
constexpr DomeOrigins kOrigins = {192u << 24 | 168u << 16 | 50u << 8 | 23u, 0, {}, 0};
unsigned g_acted = 0;

void act(WebRequest& req) {
    g_acted++;
    req.send(200, "application/json", "{\"ok\":true}");
}

WebRequestTestBackend post(const WebRequestTestParam* headers, size_t count) {
    WebRequestTestBackend backend;
    backend.requestHeaders = headers;
    backend.requestHeaderCount = count;
    return backend;
}

void assertActs(WebRequestTestBackend& backend) {
    WebRequest req(&backend);
    g_acted = 0;
    domePostGuarded(req, kOrigins, act);
    TEST_ASSERT_EQUAL_UINT(1, g_acted);
    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
}

void assertRefused(WebRequestTestBackend& backend) {
    WebRequest req(&backend);
    g_acted = 0;
    domePostGuarded(req, kOrigins, act);
    TEST_ASSERT_EQUAL_UINT(0, g_acted);
    TEST_ASSERT_EQUAL_INT(403, backend.sentCode);
    TEST_ASSERT_EQUAL_UINT(1, backend.sendCalls);
    TEST_ASSERT_NOT_NULL(strstr(backend.sentBody, "\"result\":\"blocked\""));
}

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

void test_a_foreign_origin_is_refused_even_when_host_names_the_dome(void) {
    const WebRequestTestParam headers[] = {{"Origin", "http://evil.example"},
                                           {"Host", "192.168.4.1"}};
    WebRequestTestBackend backend = post(headers, 2);
    assertRefused(backend);
}

void test_a_rebinding_page_is_refused(void) {
    // A DNS-rebinding page's origin is its own name, whatever address it now
    // resolves to, and its Host header names the dome.
    const WebRequestTestParam headers[] = {{"Origin", "http://rebind.example:80"},
                                           {"Host", "192.168.50.23"}};
    WebRequestTestBackend backend = post(headers, 2);
    assertRefused(backend);
}

void test_an_origin_that_only_starts_like_the_domes_is_refused(void) {
    const WebRequestTestParam prefix[] = {{"Origin", "http://192.168.4.1.evil.example"}};
    WebRequestTestBackend backend = post(prefix, 1);
    assertRefused(backend);

    char longOrigin[kDomeOriginMax + 20];
    memset(longOrigin, 'a', sizeof(longOrigin) - 1);
    longOrigin[sizeof(longOrigin) - 1] = '\0';
    memcpy(longOrigin, "http://192.168.4.1", 18);
    const WebRequestTestParam tooLong[] = {{"Origin", longOrigin}};
    WebRequestTestBackend longBackend = post(tooLong, 1);
    assertRefused(longBackend);
}

void test_the_domes_own_origins_act(void) {
    const char* own[] = {"http://192.168.4.1", "http://astropixelsplus.local",
                         "http://192.168.50.23"};
    for (const char* origin : own) {
        const WebRequestTestParam headers[] = {{"Origin", origin}, {"Host", "anything"}};
        WebRequestTestBackend backend = post(headers, 2);
        assertActs(backend);
    }
}

void test_a_post_without_an_origin_acts(void) {
    const WebRequestTestParam headers[] = {{"Host", "192.168.4.1"}};
    WebRequestTestBackend backend = post(headers, 1);
    assertActs(backend);
    WebRequestTestBackend bare = post(nullptr, 0);
    assertActs(bare);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_foreign_origin_is_refused_even_when_host_names_the_dome);
    RUN_TEST(test_a_rebinding_page_is_refused);
    RUN_TEST(test_an_origin_that_only_starts_like_the_domes_is_refused);
    RUN_TEST(test_the_domes_own_origins_act);
    RUN_TEST(test_a_post_without_an_origin_acts);
    return UNITY_END();
}
