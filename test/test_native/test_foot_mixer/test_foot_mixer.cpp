// =============================================================================
// test/test_native/test_foot_mixer/test_foot_mixer.cpp
//
// The Foot Mixer (include/foot_mixer.h, #541): a zero frame stays zero in every
// setting combination, each setting does its one thing on its own, and no
// input lifts a foot past the cap.
// =============================================================================

#include <stdint.h>

#include <unity.h>

#include "foot_mixer.h"

void setUp() {}

void tearDown() {}

namespace {

FootMixSettings settingsOf(unsigned combination) {
    return {(combination & 1u) != 0, (combination & 2u) != 0, (combination & 4u) != 0};
}

constexpr FootMixSettings kNone = {false, false, false};

}  // namespace

void test_a_zero_frame_mixes_to_zero_on_both_feet_in_every_setting_combination() {
    for (unsigned c = 0; c < 8; ++c) {
        const FootMix out = footMix(0, 0, SPEED_LIMIT_MAX, settingsOf(c));
        TEST_ASSERT_EQUAL_INT16_MESSAGE(0, out.left, "left");
        TEST_ASSERT_EQUAL_INT16_MESSAGE(0, out.right, "right");
    }
}

void test_no_setting_mixes_speed_plus_and_minus_steer_and_saturates_each_foot() {
    FootMix out = footMix(300, 100, SPEED_LIMIT_MAX, kNone);
    TEST_ASSERT_EQUAL_INT16(400, out.left);
    TEST_ASSERT_EQUAL_INT16(200, out.right);

    // The worked example in the header: the outer foot pins at the cap.
    out = footMix(500, 300, 600, kNone);
    TEST_ASSERT_EQUAL_INT16(600, out.left);
    TEST_ASSERT_EQUAL_INT16(200, out.right);
}

void test_reverse_left_alone_negates_the_left_foot_only() {
    const FootMix out = footMix(300, 100, SPEED_LIMIT_MAX, {true, false, false});
    TEST_ASSERT_EQUAL_INT16(-400, out.left);
    TEST_ASSERT_EQUAL_INT16(200, out.right);
}

void test_reverse_right_alone_negates_the_right_foot_only() {
    const FootMix out = footMix(300, 100, SPEED_LIMIT_MAX, {false, true, false});
    TEST_ASSERT_EQUAL_INT16(400, out.left);
    TEST_ASSERT_EQUAL_INT16(-200, out.right);
}

void test_swap_alone_exchanges_the_feet() {
    const FootMix out = footMix(300, 100, SPEED_LIMIT_MAX, {false, false, true});
    TEST_ASSERT_EQUAL_INT16(200, out.left);
    TEST_ASSERT_EQUAL_INT16(400, out.right);
}

void test_swap_comes_before_reverse_so_reverse_left_acts_on_what_ends_up_left() {
    const FootMix out = footMix(300, 100, SPEED_LIMIT_MAX, {true, false, true});
    TEST_ASSERT_EQUAL_INT16(-200, out.left);
    TEST_ASSERT_EQUAL_INT16(400, out.right);
}

void test_no_input_lifts_a_foot_past_the_limit_or_the_speed_cap() {
    const int16_t inputs[] = {INT16_MIN, -1000, -601, -600, -1, 0, 1, 600, 601, 1000, INT16_MAX};
    const int16_t limits[] = {-1, 0, 250, SPEED_LIMIT_MAX, SPEED_LIMIT_MAX + 1, 1000};
    for (int16_t limit : limits) {
        const int32_t bound = limit < 0 ? 0 : (limit > SPEED_LIMIT_MAX ? SPEED_LIMIT_MAX : limit);
        for (int16_t speed : inputs) {
            for (int16_t steer : inputs) {
                for (unsigned c = 0; c < 8; ++c) {
                    const FootMix out = footMix(speed, steer, limit, settingsOf(c));
                    TEST_ASSERT_INT32_WITHIN(bound, 0, out.left);
                    TEST_ASSERT_INT32_WITHIN(bound, 0, out.right);
                }
            }
        }
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_a_zero_frame_mixes_to_zero_on_both_feet_in_every_setting_combination);
    RUN_TEST(test_no_setting_mixes_speed_plus_and_minus_steer_and_saturates_each_foot);
    RUN_TEST(test_reverse_left_alone_negates_the_left_foot_only);
    RUN_TEST(test_reverse_right_alone_negates_the_right_foot_only);
    RUN_TEST(test_swap_alone_exchanges_the_feet);
    RUN_TEST(test_swap_comes_before_reverse_so_reverse_left_acts_on_what_ends_up_left);
    RUN_TEST(test_no_input_lifts_a_foot_past_the_limit_or_the_speed_cap);
    return UNITY_END();
}
