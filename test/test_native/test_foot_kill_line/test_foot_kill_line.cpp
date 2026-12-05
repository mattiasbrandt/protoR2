// =============================================================================
// test/test_native/test_foot_kill_line/test_foot_kill_line.cpp
//
// The Foot Kill Line's rule (include/foot_kill_line.h, #542), fed from the real
// FailsafeGate: the line's estop input is robotState.estop, the mirror the gate
// writes, so the latch and its explicit clear are the gate's own behaviour and
// not a stand-in.
// =============================================================================
#include <cstring>
#include <unity.h>

#include "failsafe_gate.h"
#include "foot_kill_line.h"
#include "robot_state.h"

// robotState and robotStateMux are provided by native_test_stubs.cpp
extern RobotState robotState;
extern portMUX_TYPE robotStateMux;

static bool lineHigh(bool drivePathUp) {
    return footKillLineHigh(drivePathUp, robotState.estop);
}

void setUp() {
    memset(&robotState, 0, sizeof(RobotState));
    robotStateMux = 0;
    failsafeInit(&robotStateMux);
}

void tearDown() {
    failsafeClearEstop();
}

void test_low_at_boot_until_the_drive_path_is_up() {
    TEST_ASSERT_FALSE(lineHigh(false));
    TEST_ASSERT_TRUE(lineHigh(true));
}

void test_low_on_estop_latch() {
    failsafeTrigger(FailsafeLayer::ESTOP);
    TEST_ASSERT_FALSE(lineHigh(true));
}

void test_low_after_a_watchdog_reset_boot() {
    failsafeTrigger(FailsafeLayer::WATCHDOG_RESET);
    TEST_ASSERT_FALSE(lineHigh(true));
}

void test_stays_low_until_the_estop_is_cleared() {
    failsafeTrigger(FailsafeLayer::ESTOP);
    failsafeClear(FailsafeLayer::ESTOP);  // a no-op: the estop latches
    TEST_ASSERT_FALSE(lineHigh(true));
    failsafeClearEstop();
    TEST_ASSERT_TRUE(lineHigh(true));
}

void test_high_only_while_driving_is_allowed() {
    TEST_ASSERT_FALSE(footKillLineHigh(false, false));
    TEST_ASSERT_FALSE(footKillLineHigh(false, true));
    TEST_ASSERT_FALSE(footKillLineHigh(true, true));
    TEST_ASSERT_TRUE(footKillLineHigh(true, false));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_low_at_boot_until_the_drive_path_is_up);
    RUN_TEST(test_low_on_estop_latch);
    RUN_TEST(test_low_after_a_watchdog_reset_boot);
    RUN_TEST(test_stays_low_until_the_estop_is_cleared);
    RUN_TEST(test_high_only_while_driving_is_allowed);
    return UNITY_END();
}
