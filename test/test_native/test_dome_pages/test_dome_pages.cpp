// =============================================================================
// test/test_native/test_dome_pages/test_dome_pages.cpp
//
// The dome's embedded web route (astropixels/src/web/dome_pages.h): an entry
// over 2,048 B goes out in chunks of at most 2,048 B with Content-Encoding:
// gzip, and the joined chunks are the stored bytes.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "../../../astropixels/src/web/dome_pages.h"
#include "web_request_test_backend.h"

namespace {

uint8_t g_stored[5000];
const DomePageEntry kTable[] = {
    {"/index.html", "text/html", g_stored, sizeof(g_stored)},
    {"/body/shared/dome_words.js", "application/javascript", g_stored, 7},
};

}  // namespace

void setUp(void) {
    for (size_t i = 0; i < sizeof(g_stored); i++) {
        g_stored[i] = (uint8_t)(i * 31u + 7u);
    }
}

void tearDown(void) {
}

void test_a_large_entry_goes_out_gzip_encoded_in_chunks_that_join_to_it(void) {
    WebRequestTestBackend backend;
    backend.path = "/";
    WebRequest req(&backend);
    domePageAnswer(req, kTable, 2);
    TEST_ASSERT_TRUE(backend.sentChunked);
    TEST_ASSERT_EQUAL_STRING("text/html", backend.sentContentType);
    TEST_ASSERT_EQUAL_STRING("Content-Encoding", backend.headers[0].name);
    TEST_ASSERT_EQUAL_STRING("gzip", backend.headers[0].value);
    TEST_ASSERT_EQUAL_UINT(sizeof(g_stored), backend.sentBodyLength);
    TEST_ASSERT_EQUAL_MEMORY(g_stored, backend.sentBody, sizeof(g_stored));
}

void test_no_chunk_is_over_2048_bytes_whatever_room_is_offered(void) {
    WebRequestTestBackend backend;
    backend.path = "/index.html";
    backend.chunkCapacity = kWebRequestTestChunkMax;
    WebRequest req(&backend);
    domePageAnswer(req, kTable, 2);
    TEST_ASSERT_EQUAL_UINT(2048, backend.largestChunk);
    TEST_ASSERT_EQUAL_UINT(sizeof(g_stored), backend.sentBodyLength);
    TEST_ASSERT_EQUAL_MEMORY(g_stored, backend.sentBody, sizeof(g_stored));
}

void test_a_miss_and_a_post_answer_404_unknown(void) {
    WebRequestTestBackend miss;
    miss.path = "/nothing.html";
    WebRequest missReq(&miss);
    domePageAnswer(missReq, kTable, 2);
    TEST_ASSERT_EQUAL_INT(404, miss.sentCode);
    TEST_ASSERT_NOT_NULL(strstr(miss.sentBody, "\"result\":\"unknown\""));

    WebRequestTestBackend post;
    post.path = "/index.html";
    post.isGet = false;
    WebRequest postReq(&post);
    domePageAnswer(postReq, kTable, 2);
    TEST_ASSERT_EQUAL_INT(404, post.sentCode);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_large_entry_goes_out_gzip_encoded_in_chunks_that_join_to_it);
    RUN_TEST(test_no_chunk_is_over_2048_bytes_whatever_room_is_offered);
    RUN_TEST(test_a_miss_and_a_post_answer_404_unknown);
    return UNITY_END();
}
