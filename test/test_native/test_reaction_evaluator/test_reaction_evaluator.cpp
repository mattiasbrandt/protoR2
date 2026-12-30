// =============================================================================
// test/test_native/test_reaction_evaluator/test_reaction_evaluator.cpp
//
// When a Reaction fires (include/reaction_evaluator.h), through
// reactionEvaluatorTick() only: its quiet period, the droid-wide floor, a held
// press released when its binding is no longer read, and a Reaction's state
// kept by its place's change stamp (ADR 0070, amended 2026-10-10, #490); and
// a stop the droid did not make - contact lost - is not a hard stop or a
// rest; and a command the Foot Drive holds back is still driving (#630).
//
// The condition is RC_BINDING_DROID_SPEED - the resolved drive speed at or
// over the threshold - because it needs nothing but ReactionInputs.driveSpeed
// and the gate open. No firing here opens a body Part.
// =============================================================================

#include <unity.h>

#include <string.h>

#include "rc_binding_types.h"  // disabledRcTriggerBinding()
#include "reaction_evaluator.h"

namespace {

constexpr uint16_t kThreshold = 100;

struct Rig {
    ReactionEvaluator ev;
    RcTriggerBinding bindings[REACTION_SLOT_MAX];
    uint16_t stamps[REACTION_SLOT_MAX];
    ReactionOutput out;
    uint32_t nowMs;
    // What the next ticks read besides the speed: the sound module's state,
    // and whether the Foot Drive is holding a command back.
    uint8_t audioPlayState;
    bool commandHeld;
    // Whether arm 1's toggle counts as opening a body Part.
    bool arm1OpensPart;

    void begin() {
        reactionEvaluatorInit(&ev);
        for (size_t i = 0; i < REACTION_SLOT_MAX; ++i) {
            bindings[i] = disabledRcTriggerBinding();
            stamps[i] = 1;
        }
        out = {};
        nowMs = 1000;
        audioPlayState = 0;
        commandHeld = false;
        arm1OpensPart = false;
    }

    // One tick at this drive speed, REACTION_TICK_MS after the last. Every
    // press the action door is handed counts as carried out.
    void tick(int16_t speed, bool failsafeHold = false) {
        ReactionInputs in = {};
        in.nowMs = nowMs;
        in.driveSpeed = speed;
        in.failsafeHold = failsafeHold;
        in.audioPlayState = audioPlayState;
        in.driveCommandHeld = commandHeld;
        const bool armOpens = arm1OpensPart;
        reactionEvaluatorTick(
            &ev, bindings, stamps, REACTION_SLOT_MAX, in,
            [armOpens](RobotActionId target, const char*) {
                return armOpens && target == SERVO_ACTION_ARM1_TOGGLE;
            },
            &out);
        for (uint8_t i = 0; i < out.count; ++i) {
            reactionEvaluatorFired(&ev, out.firings[i]);
        }
        nowMs += REACTION_TICK_MS;
    }

    // Ticks at this speed until `ms` have passed.
    void hold(int16_t speed, uint32_t ms, bool failsafeHold = false) {
        for (uint32_t spent = 0; spent < ms; spent += REACTION_TICK_MS) {
            tick(speed, failsafeHold);
        }
    }

    bool pressed(size_t slot) const {
        for (uint8_t i = 0; i < out.count; ++i) {
            if (out.firings[i].slot == slot && out.firings[i].pressed) {
                return true;
            }
        }
        return false;
    }
};

RcTriggerBinding speedReaction(RobotActionId target, uint16_t threshold, uint16_t quietS) {
    return makeRcReactionBinding(RC_BINDING_DROID_SPEED, 1, target, nullptr, threshold, quietS);
}

}  // namespace

void setUp(void) {}

void tearDown(void) {}

// A Reaction fires once on its condition's rise, and again only after its own
// quiet period: a rise inside it - past the droid-wide floor - fires nothing.
void test_a_reaction_waits_out_its_quiet_period(void) {
    Rig rig;
    rig.begin();
    rig.bindings[0] = speedReaction(SOUND_ACTION_RANDOM_HAPPY, kThreshold, 2);
    rig.tick(0);  // armed, at rest
    rig.tick(200);
    TEST_ASSERT_TRUE_MESSAGE(rig.pressed(0), "the first rise fires");

    rig.hold(0, 500);  // past the floor, inside the 2 s quiet period
    rig.tick(200);
    TEST_ASSERT_FALSE_MESSAGE(rig.pressed(0), "a rise inside the quiet period fired");

    rig.hold(0, 2000);
    rig.tick(200);
    TEST_ASSERT_TRUE_MESSAGE(rig.pressed(0), "a rise after the quiet period fires");
    TEST_ASSERT_EQUAL_UINT16(2, rig.ev.slots[0].fires);
}

// Any two Reactions are REACTION_FLOOR_MS apart, whichever two: a second
// Reaction rising inside the floor fires nothing, and rising after it fires.
void test_two_reactions_keep_the_droid_wide_floor(void) {
    Rig rig;
    rig.begin();
    rig.bindings[0] = speedReaction(SOUND_ACTION_RANDOM_HAPPY, kThreshold, 1);
    rig.bindings[1] = speedReaction(SOUND_ACTION_RANDOM_SAD, 3 * kThreshold, 1);
    rig.tick(0);
    rig.tick(2 * kThreshold);
    TEST_ASSERT_TRUE(rig.pressed(0));
    rig.tick(4 * kThreshold);  // REACTION_TICK_MS later: inside the floor
    TEST_ASSERT_FALSE_MESSAGE(rig.pressed(1), "a second Reaction fired inside the floor");

    rig.hold(2 * kThreshold, REACTION_FLOOR_MS);  // the second's condition clears
    rig.tick(4 * kThreshold);
    TEST_ASSERT_TRUE_MESSAGE(rig.pressed(1), "the second Reaction fires once the floor passed");
}

// A switch action holds its press while the condition holds. When the RC Map's
// rules leave the binding still - its stamp unchanged - the press is released,
// for the action it pressed.
void test_a_held_press_is_released_when_its_binding_is_no_longer_read(void) {
    Rig rig;
    rig.begin();
    rig.bindings[0] = speedReaction(SERVO_ACTION_ARM1_TOGGLE, kThreshold, 1);
    rig.tick(0);
    rig.tick(200);
    TEST_ASSERT_TRUE(rig.pressed(0));
    TEST_ASSERT_TRUE(rig.ev.slots[0].pressHeld);

    rig.bindings[0] = disabledRcTriggerBinding();
    rig.tick(200);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(1, rig.out.count, "the held press is released");
    TEST_ASSERT_FALSE(rig.out.firings[0].pressed);
    TEST_ASSERT_EQUAL_UINT8(0, rig.out.firings[0].slot);
    TEST_ASSERT_EQUAL(SERVO_ACTION_ARM1_TOGGLE, rig.out.firings[0].target);
}

// A Reaction whose place's stamp moved was edited - here saved again with
// nothing different to see, so only the stamp says so - and starts afresh: its
// quiet period and its counts go, and its next rise fires.
void test_an_edited_reaction_starts_afresh(void) {
    Rig rig;
    rig.begin();
    rig.bindings[0] = speedReaction(SOUND_ACTION_RANDOM_HAPPY, kThreshold, 60);
    rig.tick(0);
    rig.tick(200);
    TEST_ASSERT_TRUE(rig.pressed(0));
    rig.hold(0, 500);

    rig.stamps[0]++;
    rig.tick(0);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, rig.ev.slots[0].fires, "an edited Reaction kept its counts");
    rig.tick(200);
    TEST_ASSERT_TRUE_MESSAGE(rig.pressed(0), "an edited Reaction is still in its quiet period");
}

// A save that leaves a Reaction unchanged keeps it in its place with its stamp,
// while another place's stamp moves: it keeps its quiet period and its counts.
void test_an_unchanged_reaction_keeps_its_quiet_period_across_a_save(void) {
    Rig rig;
    rig.begin();
    rig.bindings[0] = speedReaction(SOUND_ACTION_RANDOM_HAPPY, kThreshold, 60);
    rig.tick(0);
    rig.tick(200);
    TEST_ASSERT_TRUE(rig.pressed(0));
    rig.hold(0, 500);

    // The save: a radio cue added in the next place.
    rig.bindings[1] = makeRcTriggerBinding(RC_BINDING_SBUS1, 5, SOUND_ACTION_RANDOM_SAD, nullptr,
                                           RC_SBUS_DEFAULT_MIN, RC_SBUS_DEFAULT_CENTER,
                                           RC_SBUS_DEFAULT_MAX, 0, false);
    rig.stamps[1]++;
    rig.hold(0, 500);
    rig.tick(200);
    TEST_ASSERT_FALSE_MESSAGE(rig.pressed(0), "an unchanged Reaction lost its quiet period");
    TEST_ASSERT_EQUAL_UINT16(1, rig.ev.slots[0].fires);
}

// The droid driving at speed comes to zero. When the zero came with contact
// lost - a browser gone quiet, the Foot Drive holding the feet - and that
// stays so, neither the hard stop nor the at-rest Reaction fires. A stop the
// operator commanded fires both.
void test_a_stop_with_contact_lost_is_neither_a_hard_stop_nor_rest(void) {
    for (int lost = 1; lost >= 0; --lost) {
        Rig rig;
        rig.begin();
        rig.bindings[0] = makeRcReactionBinding(RC_BINDING_DROID_HARD_STOP, 1, SOUND_ACTION_RANDOM_SAD,
                                                nullptr, 300, 1);
        rig.bindings[1] = makeRcReactionBinding(RC_BINDING_DROID_REST, 1, SOUND_ACTION_RANDOM_HAPPY,
                                                nullptr, 5, 1);
        rig.tick(0);
        rig.hold(400, 500);
        uint16_t fires[2] = {0, 0};
        for (uint32_t spent = 0; spent < 2000; spent += REACTION_TICK_MS) {
            rig.tick(0, lost != 0);
            fires[0] += rig.pressed(0) ? 1 : 0;
            fires[1] += rig.pressed(1) ? 1 : 0;
        }
        if (lost) {
            TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, fires[0], "contact lost fired the hard stop");
            TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, fires[1], "contact lost fired the rest");
        } else {
            TEST_ASSERT_EQUAL_UINT16_MESSAGE(1, fires[0], "a commanded stop did not fire the hard stop");
            TEST_ASSERT_EQUAL_UINT16_MESSAGE(1, fires[1], "a commanded stop did not fire the rest");
        }
    }
}

// A command the Foot Drive holds back (the feet held at zero while VESC UART
// waits for an ESC) counts as driving for as long as it is held, the output
// reading zero all the while, and for DRIVE_SETTLE_MS after it.
void test_a_command_held_back_counts_as_driving(void) {
    DriveMotion motion = {};
    DriveMotionReading held = {};
    held.commandHeld = true;
    const DriveMotionReading idle = {};
    uint32_t t = 1000;
    for (; t < 1000 + 3 * DRIVE_SETTLE_MS; t += REACTION_TICK_MS) {
        TEST_ASSERT_TRUE_MESSAGE(driveMotionIsDriving(&motion, held, t), "a held command is not driving");
    }
    const uint32_t lastHeld = t - REACTION_TICK_MS;
    for (; t < lastHeld + DRIVE_SETTLE_MS; t += REACTION_TICK_MS) {
        TEST_ASSERT_TRUE_MESSAGE(driveMotionIsDriving(&motion, idle, t), "the settle after it ended early");
    }
    TEST_ASSERT_FALSE(driveMotionIsDriving(&motion, idle, t));
}

// A Reaction that opens a body Part does not fire while a command is held
// back, however long past DRIVE_SETTLE_MS: when the hold ends the droid drives
// off. With the feet held and no command it fires.
void test_a_body_part_stays_shut_while_a_command_is_held_back(void) {
    for (int commanded = 1; commanded >= 0; --commanded) {
        Rig rig;
        rig.begin();
        rig.arm1OpensPart = true;
        rig.bindings[0] = makeRcReactionBinding(RC_BINDING_DROID_TRACK, 1, SERVO_ACTION_ARM1_TOGGLE,
                                                nullptr, 0, 1);
        rig.tick(0);
        rig.commandHeld = commanded != 0;
        rig.hold(0, DRIVE_SETTLE_MS + 1000);
        rig.audioPlayState = 1;
        rig.tick(0);
        if (commanded) {
            TEST_ASSERT_FALSE_MESSAGE(rig.pressed(0), "a body Part opened under a held command");
            TEST_ASSERT_EQUAL_UINT16(1, rig.ev.slots[0].refusals);
        } else {
            TEST_ASSERT_TRUE_MESSAGE(rig.pressed(0), "with no command the Reaction did not fire");
        }
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_a_reaction_waits_out_its_quiet_period);
    RUN_TEST(test_two_reactions_keep_the_droid_wide_floor);
    RUN_TEST(test_a_held_press_is_released_when_its_binding_is_no_longer_read);
    RUN_TEST(test_an_edited_reaction_starts_afresh);
    RUN_TEST(test_an_unchanged_reaction_keeps_its_quiet_period_across_a_save);
    RUN_TEST(test_a_stop_with_contact_lost_is_neither_a_hard_stop_nor_rest);
    RUN_TEST(test_a_command_held_back_counts_as_driving);
    RUN_TEST(test_a_body_part_stays_shut_while_a_command_is_held_back);
    return UNITY_END();
}
