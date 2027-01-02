// =============================================================================
// test/test_native/test_dome_health_counters/test_dome_health_counters.cpp
//
// The health seam's counter and timing (include/dome_health.h): a counter
// remembers when it last rose across a millis() wrap, a never-risen one never
// reads as recent, a minute's maximum is kept for exactly one more minute, and
// overBudget counts only the passes over the budget.
// =============================================================================
#include <unity.h>

#include <stdint.h>

#include "dome_health.h"

void setUp(void) {
}

void tearDown(void) {
}

void test_a_counter_never_risen_is_never_recent(void) {
    DomeCounter c = {};
    TEST_ASSERT_EQUAL_UINT32(0, c.count);
    TEST_ASSERT_FALSE(domeCounterRoseWithin(c, 0, 60000));
    TEST_ASSERT_FALSE(domeCounterRoseWithin(c, 1000, 60000));
    TEST_ASSERT_FALSE(domeCounterRoseWithin(c, UINT32_MAX, UINT32_MAX));
}

void test_a_rise_at_time_zero_still_reads_as_a_rise(void) {
    DomeCounter c = {};
    domeCounterBump(c, 0);
    TEST_ASSERT_EQUAL_UINT32(1, c.count);
    TEST_ASSERT_EQUAL_UINT32(1, c.lastRiseMs);
    TEST_ASSERT_TRUE(domeCounterRoseWithin(c, 1, 60000));
    TEST_ASSERT_TRUE(domeCounterRoseWithin(c, 60001, 60000));
}

void test_rose_within_holds_across_a_millis_wrap(void) {
    DomeCounter c = {};
    domeCounterBump(c, UINT32_MAX - 999);
    // 2,000 ms later millis() has wrapped to 1,000.
    TEST_ASSERT_TRUE(domeCounterRoseWithin(c, 1000, 2000));
    TEST_ASSERT_FALSE(domeCounterRoseWithin(c, 1000, 1999));
    TEST_ASSERT_TRUE(domeCounterRoseWithin(c, 59000, 60000));
    TEST_ASSERT_FALSE(domeCounterRoseWithin(c, 59001, 60000));
}

void test_each_bump_counts_and_moves_the_rise(void) {
    DomeCounter c = {};
    domeCounterBump(c, 100);
    domeCounterBump(c, 70000);
    TEST_ASSERT_EQUAL_UINT32(2, c.count);
    TEST_ASSERT_TRUE(domeCounterRoseWithin(c, 130000, 60000));
    TEST_ASSERT_FALSE(domeCounterRoseWithin(c, 130001, 60000));
}

void test_a_minute_maximum_is_kept_for_exactly_one_more_minute(void) {
    DomeTiming t = {};
    domeTimingRecord(t, 900, 10000, 1000);
    domeTimingRecord(t, 4000, 10000, 2000);
    domeTimingRecord(t, 1200, 10000, 3000);
    TEST_ASSERT_EQUAL_UINT32(4000, domeTimingRecentMaxUs(t, 3000));

    // The next minute: the first minute's maximum is still the recent one.
    domeTimingRecord(t, 800, 10000, 60000);
    TEST_ASSERT_EQUAL_UINT32(4000, domeTimingRecentMaxUs(t, 60000));
    TEST_ASSERT_EQUAL_UINT32(4000, domeTimingRecentMaxUs(t, 119999));

    // A minute later again it is gone, and only the second minute's is left.
    domeTimingRecord(t, 700, 10000, 120000);
    TEST_ASSERT_EQUAL_UINT32(800, domeTimingRecentMaxUs(t, 120000));
    domeTimingRecord(t, 600, 10000, 180000);
    TEST_ASSERT_EQUAL_UINT32(700, domeTimingRecentMaxUs(t, 180000));

    // The longest since start stays, with its time.
    TEST_ASSERT_EQUAL_UINT32(4000, t.maxUs);
    TEST_ASSERT_EQUAL_UINT32(2000, t.maxAtMs);
    TEST_ASSERT_EQUAL_UINT32(600, t.lastUs);
}

void test_a_reading_with_no_record_since_ages_out_too(void) {
    DomeTiming t = {};
    domeTimingRecord(t, 5000, 10000, 1000);
    TEST_ASSERT_EQUAL_UINT32(5000, domeTimingRecentMaxUs(t, 59999));
    // Its minute ended: it is the previous minute's now, still recent.
    TEST_ASSERT_EQUAL_UINT32(5000, domeTimingRecentMaxUs(t, 60000));
    TEST_ASSERT_EQUAL_UINT32(5000, domeTimingRecentMaxUs(t, 119999));
    // Two minutes on, nothing is recent.
    TEST_ASSERT_EQUAL_UINT32(0, domeTimingRecentMaxUs(t, 120000));

    // A record after a silence of two minutes or more starts clean.
    domeTimingRecord(t, 300, 10000, 200000);
    TEST_ASSERT_EQUAL_UINT32(300, domeTimingRecentMaxUs(t, 200000));
    domeTimingRecord(t, 200, 10000, 260000);
    TEST_ASSERT_EQUAL_UINT32(300, domeTimingRecentMaxUs(t, 260000));
}

void test_the_window_holds_across_a_millis_wrap(void) {
    DomeTiming t = {};
    domeTimingRecord(t, 100, 10000, UINT32_MAX - 30000);
    domeTimingRecord(t, 9000, 10000, UINT32_MAX - 20000);
    // Still the same minute, past the wrap.
    domeTimingRecord(t, 200, 10000, 20000);
    TEST_ASSERT_EQUAL_UINT32(9000, domeTimingRecentMaxUs(t, 20000));
    // The next minute, from 40,000, keeps it; the one after drops it.
    domeTimingRecord(t, 300, 10000, 40000);
    TEST_ASSERT_EQUAL_UINT32(9000, domeTimingRecentMaxUs(t, 40000));
    TEST_ASSERT_EQUAL_UINT32(9000, domeTimingRecentMaxUs(t, 99999));
    domeTimingRecord(t, 400, 10000, 100000);
    TEST_ASSERT_EQUAL_UINT32(400, domeTimingRecentMaxUs(t, 100000));
}

void test_over_budget_counts_only_passes_over_the_budget(void) {
    DomeTiming t = {};
    domeTimingRecord(t, 9999, 10000, 10);
    domeTimingRecord(t, 10000, 10000, 20);
    TEST_ASSERT_EQUAL_UINT32(0, t.overBudget.count);
    TEST_ASSERT_FALSE(domeCounterRoseWithin(t.overBudget, 20, 60000));
    domeTimingRecord(t, 10001, 10000, 30);
    TEST_ASSERT_EQUAL_UINT32(1, t.overBudget.count);
    TEST_ASSERT_EQUAL_UINT32(30, t.overBudget.lastRiseMs);
    domeTimingRecord(t, 50000, 10000, 40);
    domeTimingRecord(t, 10, 10000, 50);
    TEST_ASSERT_EQUAL_UINT32(2, t.overBudget.count);
    TEST_ASSERT_EQUAL_UINT32(40, t.overBudget.lastRiseMs);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_counter_never_risen_is_never_recent);
    RUN_TEST(test_a_rise_at_time_zero_still_reads_as_a_rise);
    RUN_TEST(test_rose_within_holds_across_a_millis_wrap);
    RUN_TEST(test_each_bump_counts_and_moves_the_rise);
    RUN_TEST(test_a_minute_maximum_is_kept_for_exactly_one_more_minute);
    RUN_TEST(test_a_reading_with_no_record_since_ages_out_too);
    RUN_TEST(test_the_window_holds_across_a_millis_wrap);
    RUN_TEST(test_over_budget_counts_only_passes_over_the_budget);
    return UNITY_END();
}
