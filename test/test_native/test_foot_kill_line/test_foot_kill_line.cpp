// =============================================================================
// test/test_native/test_foot_kill_line/test_foot_kill_line.cpp
//
// The Foot Kill Line's rule (include/foot_kill_line.h, #542), fed from the real
// FailsafeGate: the line's estop input is robotState.estop, the mirror the gate
// writes, so the latch and its explicit clear are the gate's own behaviour and
// not a stand-in. The latch hook tests (an estop latch, or a radio loss) stand
// a fake pin in for the GPIO (the native build links no pin code) and never
// call the DriveTask rule, which is what "DriveTask not ticking" means here.
// The dome's half of a radio loss (domeHeldByKillLine(), #602) is fed from the
// same gate mirrors DomeRotationTask reads.
// =============================================================================
#include <cstring>
#include <unity.h>

#include "component_registry.h"  // componentPartById()
#include "failsafe_gate.h"
#include "foot_kill_line.h"
#include "robot_state.h"  // robotState, robotStateMux (defined in native_test_stubs.cpp)

static bool lineHigh(bool drivePathUp) {
    return footKillLineHigh(drivePathUp, robotState.estop, failsafeIsActive());
}

// The pin, as the last writer left it. Only the hook below writes it during a
// latch test, standing in for footKillLineForceLow().
static bool s_fakePinHigh = false;
static void fakeForceLow() {
    s_fakePinHigh = false;
}

void setUp() {
    memset(&robotState, 0, sizeof(RobotState));
    robotStateMux = 0;
    failsafeInit(&robotStateMux);
}

void tearDown() {
    failsafeSetLatchHook(nullptr);
    for (int i = 0; i < 5; ++i) {
        failsafeClear((FailsafeLayer)i);
    }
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
    for (int bits = 0; bits < 8; ++bits) {
        const bool pathUp = (bits & 1) != 0;
        const bool estop = (bits & 2) != 0;
        const bool failsafe = (bits & 4) != 0;
        TEST_ASSERT_EQUAL(pathUp && !estop && !failsafe,
                          footKillLineHigh(pathUp, estop, failsafe));
    }
}

void test_low_while_contact_is_lost_and_high_again_when_it_returns() {
    failsafeTrigger(FailsafeLayer::SBUS_WATCHDOG);
    TEST_ASSERT_FALSE(lineHigh(true));
    failsafeClear(FailsafeLayer::SBUS_WATCHDOG);
    TEST_ASSERT_TRUE(lineHigh(true));
}

void test_still_low_after_an_estop_until_it_is_cleared_when_contact_returns() {
    failsafeTrigger(FailsafeLayer::SBUS_WATCHDOG);
    failsafeTrigger(FailsafeLayer::ESTOP);
    failsafeClear(FailsafeLayer::SBUS_WATCHDOG);
    TEST_ASSERT_FALSE(lineHigh(true));
    failsafeClearEstop();
    TEST_ASSERT_TRUE(lineHigh(true));
}

void test_a_latch_drops_the_line_with_drivetask_not_ticking() {
    failsafeSetLatchHook(fakeForceLow);
    s_fakePinHigh = lineHigh(true);  // DriveTask's last write, then it stalls
    TEST_ASSERT_TRUE(s_fakePinHigh);
    failsafeTrigger(FailsafeLayer::ESTOP);
    TEST_ASSERT_FALSE(s_fakePinHigh);
}

void test_a_watchdog_reset_latch_drops_the_line_with_drivetask_not_ticking() {
    failsafeSetLatchHook(fakeForceLow);
    s_fakePinHigh = true;
    failsafeTrigger(FailsafeLayer::WATCHDOG_RESET);
    TEST_ASSERT_FALSE(s_fakePinHigh);
}

void test_a_radio_loss_drops_the_line_with_drivetask_not_ticking() {
    // The hook only drops the line; DriveTask's rule raises it again once
    // contact returns, as it does without the hook.
    failsafeSetLatchHook(fakeForceLow);
    s_fakePinHigh = lineHigh(true);
    TEST_ASSERT_TRUE(s_fakePinHigh);
    failsafeTrigger(FailsafeLayer::SBUS_WATCHDOG);
    TEST_ASSERT_FALSE(s_fakePinHigh);
    failsafeClear(FailsafeLayer::SBUS_WATCHDOG);
    TEST_ASSERT_TRUE(lineHigh(true));
}

void test_a_receiver_failsafe_drops_the_line_with_drivetask_not_ticking() {
    failsafeSetLatchHook(fakeForceLow);
    s_fakePinHigh = true;
    failsafeTrigger(FailsafeLayer::SBUS_HW);
    TEST_ASSERT_FALSE(s_fakePinHigh);
    failsafeClear(FailsafeLayer::SBUS_HW);
    TEST_ASSERT_TRUE(lineHigh(true));
}

// The member binding (#573): footKillLineBegin() claims the pin for the
// member these rows resolve to, read from the registry table the bound member
// points into. The native build has neither backend's gate, so the rows are
// present but not selectable; the check reads the id alone.
void test_the_line_serves_the_sabertooth_and_the_flipsky_only() {
    const ComponentPartEntry* sabertooth = componentPartById("sabertooth_2x32");
    const ComponentPartEntry* flipsky = componentPartById("flipsky_vesc");
    const ComponentPartEntry* hoverboard = componentPartById("hoverboard");
    TEST_ASSERT_NOT_NULL(sabertooth);
    TEST_ASSERT_NOT_NULL(flipsky);
    TEST_ASSERT_NOT_NULL(hoverboard);
    TEST_ASSERT_TRUE(footKillLineServesMember(sabertooth->id));
    TEST_ASSERT_TRUE(footKillLineServesMember(flipsky->id));
    TEST_ASSERT_FALSE(footKillLineServesMember(hoverboard->id));
    TEST_ASSERT_FALSE(footKillLineServesMember(nullptr));
}

// --- The web drive timeout with a SyRen on the drive wire (#599) ---
// The line as DriveTask gathers it, from the real gate: DriveOutput's
// failsafeActive is the gate or the arbiter's own web timeout
// (src/drive_arbiter.cpp), and the web timeout is synced into the gate's
// WEB_TIMEOUT layer as DriveTask does each tick.
static bool lineHighOnWire(bool drivePathUp, bool webTimedOut, bool syrenOnWire) {
    failsafeUpdateWebTimeout(webTimedOut);
    const bool driveFailsafe = failsafeIsActive() || webTimedOut;
    return footKillLineHigh(
        drivePathUp, robotState.estop,
        footKillLineFailsafe(driveFailsafe, failsafeIsActiveExceptWebTimeout(),
                             robotState.sbusSignalLost || robotState.sbusHwFailsafe,
                             syrenOnWire));
}

void test_a_web_timeout_leaves_the_line_high_with_a_syren() {
    TEST_ASSERT_TRUE(lineHighOnWire(true, true, true));
}

void test_a_web_timeout_drops_the_line_without_a_syren() {
    TEST_ASSERT_FALSE(lineHighOnWire(true, true, false));
    TEST_ASSERT_TRUE(lineHighOnWire(true, false, false));
}

void test_with_a_syren_every_other_reason_still_drops_the_line() {
    // Boot: the drive path is not up yet.
    TEST_ASSERT_FALSE(lineHighOnWire(false, false, true));
    TEST_ASSERT_FALSE(lineHighOnWire(false, true, true));

    // The Latching Estop and lost radio contact, each with and without a web
    // timeout held beside it.
    const FailsafeLayer reasons[] = {FailsafeLayer::ESTOP, FailsafeLayer::WATCHDOG_RESET,
                                     FailsafeLayer::SBUS_WATCHDOG, FailsafeLayer::SBUS_HW};
    for (FailsafeLayer layer : reasons) {
        failsafeTrigger(layer);
        TEST_ASSERT_FALSE(lineHighOnWire(true, false, true));
        TEST_ASSERT_FALSE(lineHighOnWire(true, true, true));
        failsafeClear(layer);
        failsafeClearEstop();
        TEST_ASSERT_TRUE(lineHighOnWire(true, true, true));
    }
}

void test_the_failsafe_rule_leaves_out_the_web_timeout_only_with_a_syren() {
    for (int bits = 0; bits < 16; ++bits) {
        const bool failsafe = (bits & 1) != 0;
        const bool exceptWeb = (bits & 2) != 0;
        const bool radioLost = (bits & 4) != 0;
        const bool syren = (bits & 8) != 0;
        const bool expected = radioLost || (syren ? exceptWeb : failsafe);
        TEST_ASSERT_EQUAL(expected, footKillLineFailsafe(failsafe, exceptWeb, radioLost, syren));
    }
}

// The dome's half of a radio loss (#602): with the SyRen bound on a board that
// has the line, lost radio contact holds Dome Rotation as the estop does. Fed
// from the gate's radio mirrors, as DomeRotationTask reads them.
static bool domeHeld(bool killLineBuilt, bool syrenBound) {
    return domeHeldByKillLine(killLineBuilt, syrenBound,
                              robotState.sbusSignalLost || robotState.sbusHwFailsafe);
}

void test_a_radio_loss_holds_the_dome_only_with_a_syren_on_the_line() {
    // Contact: nothing holds the dome.
    TEST_ASSERT_FALSE(domeHeld(true, true));
    TEST_ASSERT_FALSE(domeHeld(true, false));

    // The watchdog layer is also the boot hold before the first radio frame.
    const FailsafeLayer losses[] = {FailsafeLayer::SBUS_WATCHDOG, FailsafeLayer::SBUS_HW};
    for (FailsafeLayer layer : losses) {
        failsafeTrigger(layer);
        TEST_ASSERT_TRUE(domeHeld(true, true));
        TEST_ASSERT_FALSE(domeHeld(true, false));   // no SyRen: as before
        TEST_ASSERT_FALSE(domeHeld(false, true));   // no line (artoo-esp32): as before
        TEST_ASSERT_FALSE(domeHeld(false, false));
        failsafeClear(layer);
        TEST_ASSERT_FALSE(domeHeld(true, true));    // contact back: released
    }
}

void test_the_dome_rule_is_independent_of_the_estop() {
    // The estop holds the dome through the task's own estop input, not this
    // rule: a latch alone is not a radio hold, and clearing it does not end one.
    failsafeTrigger(FailsafeLayer::ESTOP);
    TEST_ASSERT_TRUE(robotState.estop);
    TEST_ASSERT_FALSE(domeHeld(true, true));
    failsafeTrigger(FailsafeLayer::SBUS_WATCHDOG);
    TEST_ASSERT_TRUE(domeHeld(true, true));
    failsafeClearEstop();
    TEST_ASSERT_FALSE(robotState.estop);
    TEST_ASSERT_TRUE(domeHeld(true, true));
    failsafeClear(FailsafeLayer::SBUS_WATCHDOG);
    TEST_ASSERT_FALSE(domeHeld(true, true));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_low_at_boot_until_the_drive_path_is_up);
    RUN_TEST(test_low_on_estop_latch);
    RUN_TEST(test_low_after_a_watchdog_reset_boot);
    RUN_TEST(test_stays_low_until_the_estop_is_cleared);
    RUN_TEST(test_high_only_while_driving_is_allowed);
    RUN_TEST(test_low_while_contact_is_lost_and_high_again_when_it_returns);
    RUN_TEST(test_still_low_after_an_estop_until_it_is_cleared_when_contact_returns);
    RUN_TEST(test_a_latch_drops_the_line_with_drivetask_not_ticking);
    RUN_TEST(test_a_watchdog_reset_latch_drops_the_line_with_drivetask_not_ticking);
    RUN_TEST(test_a_radio_loss_drops_the_line_with_drivetask_not_ticking);
    RUN_TEST(test_a_receiver_failsafe_drops_the_line_with_drivetask_not_ticking);
    RUN_TEST(test_the_line_serves_the_sabertooth_and_the_flipsky_only);
    RUN_TEST(test_a_web_timeout_leaves_the_line_high_with_a_syren);
    RUN_TEST(test_a_web_timeout_drops_the_line_without_a_syren);
    RUN_TEST(test_with_a_syren_every_other_reason_still_drops_the_line);
    RUN_TEST(test_the_failsafe_rule_leaves_out_the_web_timeout_only_with_a_syren);
    RUN_TEST(test_a_radio_loss_holds_the_dome_only_with_a_syren_on_the_line);
    RUN_TEST(test_the_dome_rule_is_independent_of_the_estop);
    return UNITY_END();
}
