// =============================================================================
// test/test_native/test_dome_events/test_dome_events.cpp
//
// The dome's GET /api/events (astropixels/src/web/events.h): `status` goes out
// when the snapshot changes, at most twice a second and at least every 5 s; a
// third stream answers 503 `busy` before any upgrade; and a client that stops
// reading is evicted by the deadline the body's stream uses.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "../../../astropixels/src/web/events.h"
#include "web_event_stream.h"
#include "web_request_test_backend.h"

extern size_t g_test_event_stream_clients;

namespace {

constexpr uint32_t kTickMs = kDomeEventsTickMs;

// Runs the status clock for `forMs`, one decision a tick, with `changes(now)`
// saying whether the snapshot changed since the last send. Returns how many
// went out, and the shortest and longest gap between two.
struct Sent {
    unsigned count;
    uint32_t minGapMs;
    uint32_t maxGapMs;
};

template <typename Changes>
Sent runClock(uint32_t forMs, Changes changes) {
    DomeStatusEventClock clock = {};
    Sent sent = {0, UINT32_MAX, 0};
    for (uint32_t now = 1000; now < 1000 + forMs; now += kTickMs) {
        const bool wasSent = clock.sent;
        const uint32_t last = clock.lastSentMs;
        if (domeStatusEventDue(clock, changes(now), now)) {
            if (wasSent) {
                const uint32_t gap = now - last;
                if (gap < sent.minGapMs) sent.minGapMs = gap;
                if (gap > sent.maxGapMs) sent.maxGapMs = gap;
            }
            clock.sent = true;
            clock.lastSentMs = now;
            sent.count++;
        }
    }
    return sent;
}

}  // namespace

void setUp(void) {
    g_test_event_stream_clients = 0;
    g_webRefusedSseCap = 0;
}

void tearDown(void) {
}

void test_status_is_sent_on_change_at_most_twice_a_second(void) {
    const Sent sent = runClock(10000, [](uint32_t) { return true; });
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(kDomeStatusEventMinGapMs, sent.minGapMs);
    TEST_ASSERT_LESS_OR_EQUAL_UINT(21, sent.count);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT(19, sent.count);
}

void test_status_is_sent_at_least_every_5_s_without_a_change(void) {
    const Sent sent = runClock(30000, [](uint32_t) { return false; });
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(kDomeStatusEventMaxGapMs, sent.maxGapMs);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(kDomeStatusEventMaxGapMs, sent.minGapMs);
}

void test_a_change_after_a_quiet_spell_goes_out_at_once(void) {
    DomeStatusEventClock clock = {true, 1000};
    TEST_ASSERT_FALSE(domeStatusEventDue(clock, false, 3000));
    TEST_ASSERT_TRUE(domeStatusEventDue(clock, true, 3000));
    // The first status for a stream is never held back.
    DomeStatusEventClock fresh = {};
    TEST_ASSERT_TRUE(domeStatusEventDue(fresh, false, 1000));
}

void test_a_third_stream_answers_503_busy(void) {
    WebRequestTestBackend backend;
    WebRequest req(&backend);
    g_test_event_stream_clients = 2;
    domeHandleEventsGet(req);
    TEST_ASSERT_EQUAL_INT(503, backend.sentCode);
    TEST_ASSERT_NOT_NULL(strstr(backend.sentBody, "\"result\":\"busy\""));
    TEST_ASSERT_FALSE(backend.eventStreamStarted);
    TEST_ASSERT_EQUAL_UINT32(1, g_webRefusedSseCap);

    WebRequestTestBackend second;
    WebRequest ok(&second);
    g_test_event_stream_clients = 1;
    domeHandleEventsGet(ok);
    TEST_ASSERT_TRUE(second.eventStreamStarted);
    TEST_ASSERT_EQUAL_INT(0, second.sentCode);
}

void test_a_stalled_client_is_evicted_by_the_shared_deadline(void) {
    TEST_ASSERT_EQUAL_UINT32(250, PA_SSE_SEND_DEADLINE_MS);
    TEST_ASSERT_EQUAL_INT((int)WebEventSendVerdict::kContinue,
                          (int)webEventSendDecide(WebEventWriteResult::kWouldBlock,
                                                  PA_SSE_SEND_DEADLINE_MS - 1, PA_SSE_SEND_DEADLINE_MS));
    TEST_ASSERT_EQUAL_INT((int)WebEventSendVerdict::kEvictDeadline,
                          (int)webEventSendDecide(WebEventWriteResult::kWouldBlock,
                                                  PA_SSE_SEND_DEADLINE_MS, PA_SSE_SEND_DEADLINE_MS));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_status_is_sent_on_change_at_most_twice_a_second);
    RUN_TEST(test_status_is_sent_at_least_every_5_s_without_a_change);
    RUN_TEST(test_a_change_after_a_quiet_spell_goes_out_at_once);
    RUN_TEST(test_a_third_stream_answers_503_busy);
    RUN_TEST(test_a_stalled_client_is_evicted_by_the_shared_deadline);
    return UNITY_END();
}
