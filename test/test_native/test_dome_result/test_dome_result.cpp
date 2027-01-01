// =============================================================================
// test/test_native/test_dome_result/test_dome_result.cpp
//
// The dome's answer table (include/dome_result.h): every word spelt once, with
// spaces; status 200, `recognized` false only for `unknown`; `why` only with
// `blocked`.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "../../../astropixels/src/web/dome_web.h"
#include "dome_result.h"
#include "web_request_test_backend.h"

void setUp(void) {
}

void tearDown(void) {
}

void test_every_word_is_spelt_once_with_spaces(void) {
    const char* expected[] = {"ok", "unknown", "bad value", "too long", "asleep", "busy", "blocked"};
    TEST_ASSERT_EQUAL_UINT(7, kDomeResultWordCount);
    for (size_t i = 0; i < kDomeResultWordCount; i++) {
        TEST_ASSERT_EQUAL_STRING(expected[i], kDomeResultWords[i]);
        TEST_ASSERT_NULL(strchr(kDomeResultWords[i], '_'));
        for (size_t j = i + 1; j < kDomeResultWordCount; j++) {
            TEST_ASSERT_TRUE(strcmp(kDomeResultWords[i], kDomeResultWords[j]) != 0);
        }
    }
    for (size_t i = 1; i < kDomeWhyWordCount; i++) {
        TEST_ASSERT_NULL(strchr(kDomeWhyWords[i], '_'));
        for (size_t j = i + 1; j < kDomeWhyWordCount; j++) {
            TEST_ASSERT_TRUE(strcmp(kDomeWhyWords[i], kDomeWhyWords[j]) != 0);
        }
    }
}

void test_the_reply_is_200_and_only_unknown_is_unrecognized(void) {
    for (size_t i = 0; i < kDomeResultWordCount; i++) {
        const DomeResult result = (DomeResult)i;
        WebRequestTestBackend backend;
        WebRequest req(&backend);
        domeReply(req, result, result == DomeResult::kBlocked ? DomeWhy::kEstop : DomeWhy::kNone);
        TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
        TEST_ASSERT_EQUAL_STRING("application/json", backend.sentContentType);
        const bool unknown = result == DomeResult::kUnknown;
        TEST_ASSERT_NOT_NULL(strstr(backend.sentBody, unknown ? "\"recognized\":false"
                                                              : "\"recognized\":true"));
        char wordField[48];
        snprintf(wordField, sizeof(wordField), "\"result\":\"%s\"", kDomeResultWords[i]);
        TEST_ASSERT_NOT_NULL(strstr(backend.sentBody, wordField));
        TEST_ASSERT_NOT_NULL(strstr(backend.sentBody, result == DomeResult::kOk ? "\"ok\":true"
                                                                                : "\"ok\":false"));
    }
}

void test_why_appears_only_with_blocked(void) {
    char body[kDomeResultJsonMax];
    for (size_t i = 0; i < kDomeResultWordCount; i++) {
        TEST_ASSERT_GREATER_THAN(0, domeResultFormat(body, sizeof(body), (DomeResult)i, DomeWhy::kMemory));
        const bool blocked = (DomeResult)i == DomeResult::kBlocked;
        TEST_ASSERT_EQUAL(blocked, strstr(body, "\"why\":") != nullptr);
    }
    // Every reason fits the longest answer.
    for (size_t w = 1; w < kDomeWhyWordCount; w++) {
        TEST_ASSERT_GREATER_THAN(0, domeResultFormat(body, sizeof(body), DomeResult::kBlocked, (DomeWhy)w));
        char whyField[48];
        snprintf(whyField, sizeof(whyField), "\"why\":\"%s\"", kDomeWhyWords[w]);
        TEST_ASSERT_NOT_NULL(strstr(body, whyField));
    }
    // A refusal that cannot say why is not written as one.
    domeResultFormat(body, sizeof(body), DomeResult::kBlocked, DomeWhy::kNone);
    TEST_ASSERT_NULL(strstr(body, "\"why\":"));
    TEST_ASSERT_NOT_NULL(strstr(body, "\"result\":\"unknown\""));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_every_word_is_spelt_once_with_spaces);
    RUN_TEST(test_the_reply_is_200_and_only_unknown_is_unrecognized);
    RUN_TEST(test_why_appears_only_with_blocked);
    return UNITY_END();
}
