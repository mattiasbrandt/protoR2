// =============================================================================
// test/test_native/test_dome_math/test_dome_math.cpp
//
// Native unit tests for dome ESC pulse mapping (domeSpeedToPulseUs), the
// SyRen 10's packet mapping and the Dome Bearing plan and calibration under it
// (#600), and the random-move pause per Mood (domeRndPauseMsForMood).
// Covers: neutral, full forward/reverse, speed limit, asymmetric neutral trim,
// clamping at boundaries; each Mood's pause window, unset Mood 0, the 1 s
// floor, and a window with pauseMax <= pauseMin.
// =============================================================================
#include <unity.h>

#include "dome_bearing.h"  // domeBearingTurnPlan(), domeTurnCalibrated()
#include "dome_math.h"

void setUp() {
}
void tearDown() {
}

void test_neutral_speed_gives_neutral_pulse() {
    TEST_ASSERT_EQUAL_UINT16(1500, domeSpeedToPulseUs(0.0f, 1500, 1000, 2000, 100));
}

void test_full_forward_gives_max_pulse() {
    TEST_ASSERT_EQUAL_UINT16(2000, domeSpeedToPulseUs(1.0f, 1500, 1000, 2000, 100));
}

void test_full_reverse_gives_min_pulse() {
    TEST_ASSERT_EQUAL_UINT16(1000, domeSpeedToPulseUs(-1.0f, 1500, 1000, 2000, 100));
}

void test_half_forward_gives_midpoint() {
    TEST_ASSERT_EQUAL_UINT16(1750, domeSpeedToPulseUs(0.5f, 1500, 1000, 2000, 100));
}

void test_half_reverse_gives_midpoint() {
    TEST_ASSERT_EQUAL_UINT16(1250, domeSpeedToPulseUs(-0.5f, 1500, 1000, 2000, 100));
}

void test_speed_limit_50pct_halves_forward_range() {
    uint16_t pulse = domeSpeedToPulseUs(1.0f, 1500, 1000, 2000, 50);
    TEST_ASSERT_EQUAL_UINT16(1750, pulse);
}

void test_speed_limit_50pct_halves_reverse_range() {
    uint16_t pulse = domeSpeedToPulseUs(-1.0f, 1500, 1000, 2000, 50);
    TEST_ASSERT_EQUAL_UINT16(1250, pulse);
}

void test_speed_limit_0pct_gives_neutral() {
    TEST_ASSERT_EQUAL_UINT16(1500, domeSpeedToPulseUs(1.0f, 1500, 1000, 2000, 0));
    TEST_ASSERT_EQUAL_UINT16(1500, domeSpeedToPulseUs(-1.0f, 1500, 1000, 2000, 0));
}

void test_speed_clamped_above_1() {
    TEST_ASSERT_EQUAL_UINT16(2000, domeSpeedToPulseUs(2.0f, 1500, 1000, 2000, 100));
}

void test_speed_clamped_below_minus_1() {
    TEST_ASSERT_EQUAL_UINT16(1000, domeSpeedToPulseUs(-2.0f, 1500, 1000, 2000, 100));
}

void test_asymmetric_neutral_forward_range() {
    uint16_t pulse = domeSpeedToPulseUs(1.0f, 1600, 1000, 2000, 100);
    TEST_ASSERT_EQUAL_UINT16(2000, pulse);
}

void test_asymmetric_neutral_reverse_range() {
    uint16_t pulse = domeSpeedToPulseUs(-1.0f, 1600, 1000, 2000, 100);
    TEST_ASSERT_EQUAL_UINT16(1000, pulse);
}

void test_asymmetric_neutral_half_forward() {
    uint16_t pulse = domeSpeedToPulseUs(0.5f, 1600, 1000, 2000, 100);
    TEST_ASSERT_EQUAL_UINT16(1800, pulse);
}

void test_asymmetric_neutral_half_reverse() {
    uint16_t pulse = domeSpeedToPulseUs(-0.5f, 1600, 1000, 2000, 100);
    TEST_ASSERT_EQUAL_UINT16(1300, pulse);
}

// A set out of order has no range to map into, and clamping into it anyway made
// speed 0 drive the ESC (min 1800, neutral 1500, max 1200 put out 1200 us for
// every speed, #417). Whatever is asked, it answers neutral - inverted, and
// with neutral outside an otherwise ordered pair.
void test_an_out_of_order_set_answers_neutral_for_every_speed() {
    const float speeds[] = {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f};
    for (float speed : speeds) {
        TEST_ASSERT_EQUAL_UINT16(1500, domeSpeedToPulseUs(speed, 1500, 1800, 1200, 100));
        TEST_ASSERT_EQUAL_UINT16(1500, domeSpeedToPulseUs(speed, 1500, 1000, 1400, 100));
        TEST_ASSERT_EQUAL_UINT16(1500, domeSpeedToPulseUs(speed, 1500, 1600, 2000, 100));
    }
}

// --- Random-move pause per Mood (#452) ---------------------------------------
// randomValue 0 lands on the window's low end, a value one short of the range
// on its high end, so each case pins both ends of the scaled window.

// Smallest turn (#504): speed 0 is still neutral, the smallest non-zero speed
// starts one us past the offset on either side, and an offset of 0 is today's
// mapping.
void test_smallest_turn_keeps_speed_zero_at_neutral() {
    TEST_ASSERT_EQUAL_UINT16(1500, domeSpeedToPulseUs(0.0f, 1500, 1000, 2000, 100, 60));
}

void test_smallest_turn_starts_every_non_zero_turn_past_the_offset() {
    TEST_ASSERT_EQUAL_UINT16(1561, domeSpeedToPulseUs(0.0001f, 1500, 1000, 2000, 100, 60));
    TEST_ASSERT_EQUAL_UINT16(1439, domeSpeedToPulseUs(-0.0001f, 1500, 1000, 2000, 100, 60));
    TEST_ASSERT_EQUAL_UINT16(2000, domeSpeedToPulseUs(1.0f, 1500, 1000, 2000, 100, 60));
    TEST_ASSERT_EQUAL_UINT16(1000, domeSpeedToPulseUs(-1.0f, 1500, 1000, 2000, 100, 60));
}

void test_smallest_turn_of_zero_reproduces_the_plain_mapping() {
    const float speeds[] = {-1.0f, -0.37f, -0.0001f, 0.0f, 0.0001f, 0.5f, 0.83f, 1.0f};
    for (float speed : speeds) {
        TEST_ASSERT_EQUAL_UINT16(domeSpeedToPulseUs(speed, 1600, 1000, 2000, 60),
                                 domeSpeedToPulseUs(speed, 1600, 1000, 2000, 60, 0));
    }
}

void test_full_awake_and_unset_mood_draw_from_the_stored_window() {
    TEST_ASSERT_EQUAL_UINT32(6000, domeRndPauseMsForMood(6, 12, 11, 0));
    TEST_ASSERT_EQUAL_UINT32(11999, domeRndPauseMsForMood(6, 12, 11, 5999));
    TEST_ASSERT_EQUAL_UINT32(6000, domeRndPauseMsForMood(6, 12, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(11999, domeRndPauseMsForMood(6, 12, 0, 5999));
}

void test_mid_awake_draws_from_one_and_a_half_times_the_window() {
    TEST_ASSERT_EQUAL_UINT32(9000, domeRndPauseMsForMood(6, 12, 13, 0));
    TEST_ASSERT_EQUAL_UINT32(17999, domeRndPauseMsForMood(6, 12, 13, 8999));
    // The widest stored window still fits: 120 s x 1.5.
    TEST_ASSERT_EQUAL_UINT32(179999, domeRndPauseMsForMood(1, 120, 13, 178499));
}

void test_awake_plus_draws_from_half_the_window_in_ms() {
    TEST_ASSERT_EQUAL_UINT32(3000, domeRndPauseMsForMood(6, 12, 14, 0));
    TEST_ASSERT_EQUAL_UINT32(5999, domeRndPauseMsForMood(6, 12, 14, 2999));
    // Halved in ms, not in whole seconds: 7 s is 3500 ms.
    TEST_ASSERT_EQUAL_UINT32(3500, domeRndPauseMsForMood(7, 9, 14, 0));
}

void test_awake_plus_never_pauses_under_one_second() {
    // 1-2 s halves to 0.5-1 s; both ends floor to 1 s.
    TEST_ASSERT_EQUAL_UINT32(1000, domeRndPauseMsForMood(1, 2, 14, 0));
    TEST_ASSERT_EQUAL_UINT32(1000, domeRndPauseMsForMood(1, 2, 14, 12345));
    // 1-4 s: the low end floors, the high end (2 s) does not.
    TEST_ASSERT_EQUAL_UINT32(1000, domeRndPauseMsForMood(1, 4, 14, 0));
    TEST_ASSERT_EQUAL_UINT32(1999, domeRndPauseMsForMood(1, 4, 14, 999));
}

void test_quiet_starts_no_move() {
    TEST_ASSERT_FALSE(domeRndMoodStartsMoves(10));
    TEST_ASSERT_TRUE(domeRndMoodStartsMoves(0));
    TEST_ASSERT_TRUE(domeRndMoodStartsMoves(11));
    TEST_ASSERT_TRUE(domeRndMoodStartsMoves(13));
    TEST_ASSERT_TRUE(domeRndMoodStartsMoves(14));
    TEST_ASSERT_EQUAL_UINT32(0, domeRndPauseMsForMood(6, 12, 10, 1234));
}

void test_a_window_with_max_not_above_min_gives_the_scaled_min() {
    TEST_ASSERT_EQUAL_UINT32(8000, domeRndPauseMsForMood(8, 8, 11, 777));
    TEST_ASSERT_EQUAL_UINT32(8000, domeRndPauseMsForMood(8, 3, 11, 777));
    TEST_ASSERT_EQUAL_UINT32(12000, domeRndPauseMsForMood(8, 3, 13, 777));
    TEST_ASSERT_EQUAL_UINT32(4000, domeRndPauseMsForMood(8, 3, 14, 777));
}

// -----------------------------------------------------------------------------
// The SyRen 10's packet mapping, and the Dome Bearing under it (#600)
// -----------------------------------------------------------------------------

// A calibration as a droid with a SyRen bound would hold it: a recorded full
// turn and direction, and whatever the hidden Dome ESC pulse Settings say.
static DomeTurnCalibration packetCalibration(uint16_t minUs, uint16_t neutralUs, uint16_t maxUs,
                                             uint16_t smallestTurnUs) {
    DomeTurnCalibration cal = {};
    cal.neutralUs = neutralUs;
    cal.minPulseUs = minUs;
    cal.maxPulseUs = maxUs;
    cal.fullTurnMs = 4000;
    cal.fullTurnPct = 50;
    cal.positiveTurn = DOME_TURN_DIR_CW;
    cal.smallestTurnUs = smallestTurnUs;
    cal.shareMapping = DomeShareMapping::PacketPower;
    return cal;
}

// The Codex case: min 1000, neutral 1500, max 2000, Smallest turn 250 us,
// limit 50 %, timed at 50 %, Go home from 90. Through the ESC mapping the
// pulse is 1250, inside the dead band, and the plan is a stop; the SyRen turns
// at power -63, so the plan is a full-speed turn timed on 63/127 of full output.
void test_packet_mapping_plans_the_codex_case_as_a_turn() {
    DomeTurnCalibration cal = packetCalibration(1000, 1500, 2000, 250);
    const DomeTurnPlan plan = domeBearingTurnPlan(90.0f, 0.0f, cal, 50);
    TEST_ASSERT_EQUAL_FLOAT(-1.0f, plan.speed);
    // 90 deg at (63/127) / 0.5 of 360 deg per 4000 ms: 1000 * 127 / 126 ms.
    TEST_ASSERT_EQUAL_UINT32(1008, plan.durationMs);

    cal.shareMapping = DomeShareMapping::EscPulse;
    TEST_ASSERT_EQUAL_UINT32(0, domeBearingTurnPlan(90.0f, 0.0f, cal, 50).durationMs);
}

void test_packet_share_truncates_toward_zero_at_each_limit() {
    const DomePacketOutput half = domeSpeedToPacket(1.0f, 50);  // 63.5
    TEST_ASSERT_EQUAL_INT16(63, half.power);
    TEST_ASSERT_EQUAL_FLOAT(63.0f / 127.0f, half.share);
    const DomePacketOutput halfBack = domeSpeedToPacket(-1.0f, 50);
    TEST_ASSERT_EQUAL_INT16(-63, halfBack.power);
    TEST_ASSERT_EQUAL_FLOAT(-63.0f / 127.0f, halfBack.share);

    TEST_ASSERT_EQUAL_INT16(127, domeSpeedToPacket(1.0f, 100).power);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, domeSpeedToPacket(1.0f, 100).share);
    TEST_ASSERT_EQUAL_INT16(20, domeSpeedToPacket(0.5f, 33).power);   // 20.955
    TEST_ASSERT_EQUAL_INT16(1, domeSpeedToPacket(1.0f, 1).power);     // 1.27
    TEST_ASSERT_EQUAL_INT16(0, domeSpeedToPacket(0.3f, 2).power);     // 0.762
    TEST_ASSERT_EQUAL_FLOAT(0.0f, domeSpeedToPacket(0.3f, 2).share);
    // Clamped before the mapping: a speed past full and a limit past 100.
    TEST_ASSERT_EQUAL_INT16(-127, domeSpeedToPacket(-2.0f, 150).power);
}

void test_packet_mapping_calibration_ignores_the_pulse_set() {
    // Out of order: no Dome ESC could use it.
    DomeTurnCalibration cal = packetCalibration(1800, 1500, 1200, 0);
    TEST_ASSERT_TRUE(domeTurnCalibrated(cal));
    TEST_ASSERT_NOT_EQUAL(0, domeBearingTurnPlan(0.0f, 90.0f, cal, 100).durationMs);

    cal.fullTurnMs = 0;
    TEST_ASSERT_FALSE(domeTurnCalibrated(cal));

    cal.fullTurnMs = 4000;
    cal.shareMapping = DomeShareMapping::EscPulse;
    TEST_ASSERT_FALSE(domeTurnCalibrated(cal));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_neutral_speed_gives_neutral_pulse);
    RUN_TEST(test_full_forward_gives_max_pulse);
    RUN_TEST(test_full_reverse_gives_min_pulse);
    RUN_TEST(test_half_forward_gives_midpoint);
    RUN_TEST(test_half_reverse_gives_midpoint);
    RUN_TEST(test_speed_limit_50pct_halves_forward_range);
    RUN_TEST(test_speed_limit_50pct_halves_reverse_range);
    RUN_TEST(test_speed_limit_0pct_gives_neutral);
    RUN_TEST(test_speed_clamped_above_1);
    RUN_TEST(test_speed_clamped_below_minus_1);
    RUN_TEST(test_asymmetric_neutral_forward_range);
    RUN_TEST(test_asymmetric_neutral_reverse_range);
    RUN_TEST(test_asymmetric_neutral_half_forward);
    RUN_TEST(test_asymmetric_neutral_half_reverse);
    RUN_TEST(test_an_out_of_order_set_answers_neutral_for_every_speed);
    RUN_TEST(test_smallest_turn_keeps_speed_zero_at_neutral);
    RUN_TEST(test_smallest_turn_starts_every_non_zero_turn_past_the_offset);
    RUN_TEST(test_smallest_turn_of_zero_reproduces_the_plain_mapping);
    RUN_TEST(test_packet_mapping_plans_the_codex_case_as_a_turn);
    RUN_TEST(test_packet_share_truncates_toward_zero_at_each_limit);
    RUN_TEST(test_packet_mapping_calibration_ignores_the_pulse_set);
    RUN_TEST(test_full_awake_and_unset_mood_draw_from_the_stored_window);
    RUN_TEST(test_mid_awake_draws_from_one_and_a_half_times_the_window);
    RUN_TEST(test_awake_plus_draws_from_half_the_window_in_ms);
    RUN_TEST(test_awake_plus_never_pauses_under_one_second);
    RUN_TEST(test_quiet_starts_no_move);
    RUN_TEST(test_a_window_with_max_not_above_min_gives_the_scaled_min);
    return UNITY_END();
}
