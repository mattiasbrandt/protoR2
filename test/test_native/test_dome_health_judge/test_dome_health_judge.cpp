// =============================================================================
// test/test_native/test_dome_health_judge/test_dome_health_judge.cpp
//
// The core judge of the dome's own readings (astropixels/src/health/judge.h):
// memory, loop, stacks and web, each green, amber and red at its starting
// values and one byte or microsecond either side, grey when not read; the
// summary's worst and codes; and the web refusal tracker.
// =============================================================================
#include <unity.h>

#include "../../../astropixels/src/health/judge.h"

namespace {

constexpr uint32_t kNowMs = 1000000;

DomeCoreReading healthy() {
    DomeCoreReading r = {};
    r.memoryRead = true;
    r.heapLargestBlock = 40000;
    r.loopRead = true;
    r.loopGapRecentMaxUs = 10500;
    r.stacksRead = true;
    r.stackLeastFreeBytes = 1500;
    r.webRead = true;
    return r;
}

struct Judged {
    DomeHealthSignal s[kDomeCoreSignalCount];
};

Judged judge(const DomeCoreReading& r, uint32_t nowMs = kNowMs) {
    Judged j = {};
    domeHealthJudgeCore(r, nowMs, j.s);
    return j;
}

void assertSignal(const DomeHealthSignal& s, const char* id, DomeHealthState state, DomeHealthCode code) {
    TEST_ASSERT_EQUAL_STRING(id, s.id);
    TEST_ASSERT_EQUAL_STRING(domeHealthStateWord(state), domeHealthStateWord(s.state));
    TEST_ASSERT_EQUAL_STRING(domeHealthCodeName(code), domeHealthCodeName(s.code));
}

enum { kMemory, kLoop, kStacks, kWeb };

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

void test_a_healthy_dome_is_green_on_every_row(void) {
    const Judged j = judge(healthy());
    assertSignal(j.s[kMemory], "memory", DomeHealthState::kOk, DomeHealthCode::ok);
    assertSignal(j.s[kLoop], "loop", DomeHealthState::kOk, DomeHealthCode::ok);
    assertSignal(j.s[kStacks], "stacks", DomeHealthState::kOk, DomeHealthCode::ok);
    assertSignal(j.s[kWeb], "web", DomeHealthState::kOk, DomeHealthCode::ok);
}

void test_nothing_read_is_grey_never_green(void) {
    const Judged j = judge(DomeCoreReading{});
    assertSignal(j.s[kMemory], "memory", DomeHealthState::kOff, DomeHealthCode::not_read);
    assertSignal(j.s[kLoop], "loop", DomeHealthState::kOff, DomeHealthCode::not_read);
    assertSignal(j.s[kStacks], "stacks", DomeHealthState::kOff, DomeHealthCode::not_read);
    assertSignal(j.s[kWeb], "web", DomeHealthState::kOff, DomeHealthCode::not_read);
}

void test_memory_low_at_and_under_its_floor(void) {
    DomeCoreReading r = healthy();
    r.heapLargestBlock = kDomeHealthHeapLowBytes + 1;
    assertSignal(judge(r).s[kMemory], "memory", DomeHealthState::kOk, DomeHealthCode::ok);
    r.heapLargestBlock = kDomeHealthHeapLowBytes;
    assertSignal(judge(r).s[kMemory], "memory", DomeHealthState::kWarn, DomeHealthCode::heap_low);
    r.heapLargestBlock = kDomeHealthHeapLowBytes - 1;
    assertSignal(judge(r).s[kMemory], "memory", DomeHealthState::kWarn, DomeHealthCode::heap_low);
}

void test_memory_critical_at_and_under_its_floor(void) {
    DomeCoreReading r = healthy();
    r.heapLargestBlock = kDomeHealthHeapCriticalBytes + 1;
    assertSignal(judge(r).s[kMemory], "memory", DomeHealthState::kWarn, DomeHealthCode::heap_low);
    r.heapLargestBlock = kDomeHealthHeapCriticalBytes;
    assertSignal(judge(r).s[kMemory], "memory", DomeHealthState::kFail, DomeHealthCode::heap_critical);
    r.heapLargestBlock = kDomeHealthHeapCriticalBytes - 1;
    assertSignal(judge(r).s[kMemory], "memory", DomeHealthState::kFail, DomeHealthCode::heap_critical);
}

void test_the_starting_memory_floors_are_the_bodys(void) {
    TEST_ASSERT_EQUAL_UINT32(16000, kDomeHealthHeapLowBytes);
    TEST_ASSERT_EQUAL_UINT32(12000, kDomeHealthHeapCriticalBytes);
}

void test_a_failed_allocation_is_red_for_ten_minutes_then_clears(void) {
    DomeCoreReading r = healthy();
    r.failedAllocs = 1;
    r.failedAllocLastMs = kNowMs;
    assertSignal(judge(r, kNowMs).s[kMemory], "memory", DomeHealthState::kFail, DomeHealthCode::alloc_failed);
    assertSignal(judge(r, kNowMs + kDomeHealthAllocFailedWindowMs - 1).s[kMemory], "memory",
                 DomeHealthState::kFail, DomeHealthCode::alloc_failed);
    assertSignal(judge(r, kNowMs + kDomeHealthAllocFailedWindowMs).s[kMemory], "memory",
                 DomeHealthState::kFail, DomeHealthCode::alloc_failed);
    assertSignal(judge(r, kNowMs + kDomeHealthAllocFailedWindowMs + 1).s[kMemory], "memory",
                 DomeHealthState::kOk, DomeHealthCode::ok);
    TEST_ASSERT_EQUAL_UINT32(600000, kDomeHealthAllocFailedWindowMs);
}

void test_a_failed_allocation_across_the_millis_wrap(void) {
    DomeCoreReading r = healthy();
    r.failedAllocs = 3;
    r.failedAllocLastMs = UINT32_MAX - 1000;
    assertSignal(judge(r, 5000).s[kMemory], "memory", DomeHealthState::kFail, DomeHealthCode::alloc_failed);
}

void test_a_failed_allocation_outranks_a_thin_heap(void) {
    DomeCoreReading r = healthy();
    r.heapLargestBlock = kDomeHealthHeapCriticalBytes;
    r.failedAllocs = 1;
    r.failedAllocLastMs = kNowMs - 10;
    assertSignal(judge(r).s[kMemory], "memory", DomeHealthState::kFail, DomeHealthCode::alloc_failed);
    r.failedAllocLastMs = kNowMs - kDomeHealthAllocFailedWindowMs - 1;
    assertSignal(judge(r).s[kMemory], "memory", DomeHealthState::kFail, DomeHealthCode::heap_critical);
}

void test_loop_slow_over_fifty_milliseconds(void) {
    DomeCoreReading r = healthy();
    r.loopGapRecentMaxUs = kDomeHealthLoopSlowGapUs;
    assertSignal(judge(r).s[kLoop], "loop", DomeHealthState::kOk, DomeHealthCode::ok);
    r.loopGapRecentMaxUs = kDomeHealthLoopSlowGapUs + 1;
    assertSignal(judge(r).s[kLoop], "loop", DomeHealthState::kWarn, DomeHealthCode::loop_slow);
    TEST_ASSERT_EQUAL_UINT32(50000, kDomeHealthLoopSlowGapUs);
}

void test_loop_stalled_over_one_second(void) {
    DomeCoreReading r = healthy();
    r.loopGapRecentMaxUs = kDomeHealthLoopStalledGapUs;
    assertSignal(judge(r).s[kLoop], "loop", DomeHealthState::kWarn, DomeHealthCode::loop_slow);
    r.loopGapRecentMaxUs = kDomeHealthLoopStalledGapUs + 1;
    assertSignal(judge(r).s[kLoop], "loop", DomeHealthState::kFail, DomeHealthCode::loop_stalled);
    TEST_ASSERT_EQUAL_UINT32(1000000, kDomeHealthLoopStalledGapUs);
}

void test_stack_low_at_and_under_its_floor(void) {
    DomeCoreReading r = healthy();
    r.stackLeastFreeBytes = kDomeHealthStackLowBytes + 1;
    assertSignal(judge(r).s[kStacks], "stacks", DomeHealthState::kOk, DomeHealthCode::ok);
    r.stackLeastFreeBytes = kDomeHealthStackLowBytes;
    assertSignal(judge(r).s[kStacks], "stacks", DomeHealthState::kWarn, DomeHealthCode::stack_low);
    r.stackLeastFreeBytes = kDomeHealthStackCriticalBytes + 1;
    assertSignal(judge(r).s[kStacks], "stacks", DomeHealthState::kWarn, DomeHealthCode::stack_low);
    TEST_ASSERT_EQUAL_UINT32(512, kDomeHealthStackLowBytes);
}

void test_stack_critical_at_and_under_its_floor(void) {
    DomeCoreReading r = healthy();
    r.stackLeastFreeBytes = kDomeHealthStackCriticalBytes;
    assertSignal(judge(r).s[kStacks], "stacks", DomeHealthState::kFail, DomeHealthCode::stack_critical);
    r.stackLeastFreeBytes = kDomeHealthStackCriticalBytes - 1;
    assertSignal(judge(r).s[kStacks], "stacks", DomeHealthState::kFail, DomeHealthCode::stack_critical);
    r.stackLeastFreeBytes = 0;
    assertSignal(judge(r).s[kStacks], "stacks", DomeHealthState::kFail, DomeHealthCode::stack_critical);
    TEST_ASSERT_EQUAL_UINT32(256, kDomeHealthStackCriticalBytes);
}

void test_web_refused_is_amber_for_sixty_seconds(void) {
    DomeCoreReading r = healthy();
    r.webLastRefusalMs = kNowMs;
    assertSignal(judge(r, kNowMs).s[kWeb], "web", DomeHealthState::kWarn, DomeHealthCode::web_refused);
    assertSignal(judge(r, kNowMs + kDomeHealthWebRefusedWindowMs).s[kWeb], "web", DomeHealthState::kWarn,
                 DomeHealthCode::web_refused);
    assertSignal(judge(r, kNowMs + kDomeHealthWebRefusedWindowMs + 1).s[kWeb], "web", DomeHealthState::kOk,
                 DomeHealthCode::ok);
    TEST_ASSERT_EQUAL_UINT32(60000, kDomeHealthWebRefusedWindowMs);
}

void test_the_summary_is_the_worst_with_red_codes_first(void) {
    DomeCoreReading r = healthy();
    r.heapLargestBlock = kDomeHealthHeapLowBytes;            // amber
    r.stackLeastFreeBytes = kDomeHealthStackCriticalBytes;   // red
    r.webLastRefusalMs = kNowMs;                             // amber
    const Judged j = judge(r);
    const DomeHealthSummary s = domeHealthSummarize(j.s, kDomeCoreSignalCount);
    TEST_ASSERT_TRUE(s.judged);
    TEST_ASSERT_EQUAL_STRING("fail", domeHealthStateWord(s.worst));
    TEST_ASSERT_EQUAL_UINT8(3, s.codeCount);
    TEST_ASSERT_EQUAL_STRING("stack_critical", domeHealthCodeName(s.codes[0]));
    TEST_ASSERT_EQUAL_STRING("heap_low", domeHealthCodeName(s.codes[1]));
    TEST_ASSERT_EQUAL_STRING("web_refused", domeHealthCodeName(s.codes[2]));
}

void test_the_summary_of_a_healthy_dome_is_ok_with_no_codes(void) {
    const Judged j = judge(healthy());
    const DomeHealthSummary s = domeHealthSummarize(j.s, kDomeCoreSignalCount);
    TEST_ASSERT_TRUE(s.judged);
    TEST_ASSERT_EQUAL_STRING("ok", domeHealthStateWord(s.worst));
    TEST_ASSERT_EQUAL_UINT8(0, s.codeCount);
}

void test_grey_rows_raise_nothing_and_alone_are_not_ok(void) {
    DomeCoreReading r = healthy();
    r.loopRead = false;
    const Judged j = judge(r);
    const DomeHealthSummary partly = domeHealthSummarize(j.s, kDomeCoreSignalCount);
    TEST_ASSERT_EQUAL_STRING("ok", domeHealthStateWord(partly.worst));
    TEST_ASSERT_EQUAL_UINT8(0, partly.codeCount);

    const Judged none = judge(DomeCoreReading{});
    const DomeHealthSummary nothing = domeHealthSummarize(none.s, kDomeCoreSignalCount);
    TEST_ASSERT_TRUE(nothing.judged);
    TEST_ASSERT_EQUAL_STRING("off", domeHealthStateWord(nothing.worst));
    TEST_ASSERT_EQUAL_UINT8(0, nothing.codeCount);
}

void test_the_summary_keeps_four_codes_once_each(void) {
    const DomeHealthSignal signals[] = {
        {"a", DomeHealthState::kWarn, DomeHealthCode::heap_low},
        {"b", DomeHealthState::kWarn, DomeHealthCode::heap_low},
        {"c", DomeHealthState::kWarn, DomeHealthCode::loop_slow},
        {"d", DomeHealthState::kWarn, DomeHealthCode::stack_low},
        {"e", DomeHealthState::kWarn, DomeHealthCode::web_refused},
        {"f", DomeHealthState::kFail, DomeHealthCode::loop_stalled},
    };
    const DomeHealthSummary s = domeHealthSummarize(signals, sizeof(signals) / sizeof(signals[0]));
    TEST_ASSERT_EQUAL_UINT8(kDomeHealthCodesMax, s.codeCount);
    TEST_ASSERT_EQUAL_STRING("loop_stalled", domeHealthCodeName(s.codes[0]));
    TEST_ASSERT_EQUAL_STRING("heap_low", domeHealthCodeName(s.codes[1]));
    TEST_ASSERT_EQUAL_STRING("loop_slow", domeHealthCodeName(s.codes[2]));
    TEST_ASSERT_EQUAL_STRING("stack_low", domeHealthCodeName(s.codes[3]));
}

void test_the_refusal_tracker_keeps_the_time_and_the_counter_that_rose(void) {
    DomeWebRefusalTrack t = {};
    DomeWebRefusals now = {};
    domeWebRefusalTrack(t, now, 1000);
    TEST_ASSERT_EQUAL_UINT32(0, t.lastRiseMs);
    TEST_ASSERT_EQUAL_STRING("", domeWebRefusalKey(t.lastRiseBy));

    now.refusedHeapFloor = 2;
    domeWebRefusalTrack(t, now, 2000);
    TEST_ASSERT_EQUAL_UINT32(2000, t.lastRiseMs);
    TEST_ASSERT_EQUAL_STRING("refusedHeapFloor", domeWebRefusalKey(t.lastRiseBy));

    // No rise: the time stays.
    domeWebRefusalTrack(t, now, 3000);
    TEST_ASSERT_EQUAL_UINT32(2000, t.lastRiseMs);

    now.responseDeadlineClosures = 1;
    now.tcpAcceptRejectRate = 4;
    domeWebRefusalTrack(t, now, 4000);
    TEST_ASSERT_EQUAL_UINT32(4000, t.lastRiseMs);
    TEST_ASSERT_EQUAL_STRING("tcpAcceptRejectRate", domeWebRefusalKey(t.lastRiseBy));
}

void test_a_refusal_before_the_first_look_still_counts(void) {
    DomeWebRefusalTrack t = {};
    DomeWebRefusals now = {};
    now.refusedInflightCap = 1;
    domeWebRefusalTrack(t, now, 0);
    TEST_ASSERT_EQUAL_UINT32(1, t.lastRiseMs);
    TEST_ASSERT_EQUAL_STRING("refusedInflightCap", domeWebRefusalKey(t.lastRiseBy));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_healthy_dome_is_green_on_every_row);
    RUN_TEST(test_nothing_read_is_grey_never_green);
    RUN_TEST(test_memory_low_at_and_under_its_floor);
    RUN_TEST(test_memory_critical_at_and_under_its_floor);
    RUN_TEST(test_the_starting_memory_floors_are_the_bodys);
    RUN_TEST(test_a_failed_allocation_is_red_for_ten_minutes_then_clears);
    RUN_TEST(test_a_failed_allocation_across_the_millis_wrap);
    RUN_TEST(test_a_failed_allocation_outranks_a_thin_heap);
    RUN_TEST(test_loop_slow_over_fifty_milliseconds);
    RUN_TEST(test_loop_stalled_over_one_second);
    RUN_TEST(test_stack_low_at_and_under_its_floor);
    RUN_TEST(test_stack_critical_at_and_under_its_floor);
    RUN_TEST(test_web_refused_is_amber_for_sixty_seconds);
    RUN_TEST(test_the_summary_is_the_worst_with_red_codes_first);
    RUN_TEST(test_the_summary_of_a_healthy_dome_is_ok_with_no_codes);
    RUN_TEST(test_grey_rows_raise_nothing_and_alone_are_not_ok);
    RUN_TEST(test_the_summary_keeps_four_codes_once_each);
    RUN_TEST(test_the_refusal_tracker_keeps_the_time_and_the_counter_that_rose);
    RUN_TEST(test_a_refusal_before_the_first_look_still_counts);
    return UNITY_END();
}
