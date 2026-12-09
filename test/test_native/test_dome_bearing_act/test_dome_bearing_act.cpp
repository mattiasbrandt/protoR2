// =============================================================================
// test/test_native/test_dome_bearing_act/test_dome_bearing_act.cpp
//
// The radio hold in domeBearingActRefusal() (include/dome_bearing_act.h, #603):
// while lost radio contact holds the dome (domeHeldByKillLine(), #602), Front is
// here and a turn are refused for it, as they are under the estop, rather than
// sent to a DomeRotationTask that discards them. The header is pure, so the
// hold is passed in; the native build's artoo-esp32 capabilities could never
// raise it through the callers.
// =============================================================================
#include <unity.h>

#include "dome_bearing_act.h"

void setUp() {}
void tearDown() {}

// A halt first, in the order a builder can act on it: the estop, then the radio
// hold, then everything after them. With every later input refusing too, the
// hold still names itself, and the estop still beats it.
void test_the_radio_hold_comes_right_after_the_estop() {
    const DomeBearingAct acts[] = {DOME_BEARING_ACT_FRONT_IS_HERE, DOME_BEARING_ACT_TURN};
    for (DomeBearingAct act : acts) {
        // estop, radioHold, sleepMode, domeOn, calibrated, believed
        TEST_ASSERT_EQUAL(DOME_BEARING_ESTOP,
                          domeBearingActRefusal(act, true, true, true, false, false, false));
        TEST_ASSERT_EQUAL(DOME_BEARING_RADIO_HOLD,
                          domeBearingActRefusal(act, false, true, true, false, false, false));
        TEST_ASSERT_EQUAL(DOME_BEARING_ASLEEP,
                          domeBearingActRefusal(act, false, false, true, false, false, false));
    }
}

// Both acts are refused for the hold with the dome otherwise ready, and are
// exactly as before without it. A bearing step is the turn act, so the
// Coordinator's plan reports the hold and sends nothing.
void test_the_radio_hold_refuses_both_acts() {
    TEST_ASSERT_EQUAL(DOME_BEARING_RADIO_HOLD,
                      domeBearingActRefusal(DOME_BEARING_ACT_FRONT_IS_HERE, false, true, false,
                                            true, true, true));
    TEST_ASSERT_EQUAL(DOME_BEARING_RADIO_HOLD,
                      domeBearingActRefusal(DOME_BEARING_ACT_TURN, false, true, false, true, true,
                                            true));
    TEST_ASSERT_EQUAL(DOME_BEARING_OK,
                      domeBearingActRefusal(DOME_BEARING_ACT_FRONT_IS_HERE, false, false, false,
                                            true, true, false));
    TEST_ASSERT_EQUAL(DOME_BEARING_OK,
                      domeBearingActRefusal(DOME_BEARING_ACT_TURN, false, false, false, true, true,
                                            true));

    // target, radioHold, domeOn, calibrated, believed
    const DomeBearingStepPlan held = domeBearingStepPlan(DOME_BEARING_TARGET_FRONT, true, true,
                                                         true, true);
    TEST_ASSERT_FALSE(held.turn);
    TEST_ASSERT_EQUAL(domeBearingRefusalReason(DOME_BEARING_RADIO_HOLD), held.reason);
    const DomeBearingStepPlan free = domeBearingStepPlan(DOME_BEARING_TARGET_FRONT, false, true,
                                                         true, true);
    TEST_ASSERT_TRUE(free.turn);
    TEST_ASSERT_EQUAL(CONSOLE_REASON_NONE, free.reason);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_the_radio_hold_comes_right_after_the_estop);
    RUN_TEST(test_the_radio_hold_refuses_both_acts);
    return UNITY_END();
}
