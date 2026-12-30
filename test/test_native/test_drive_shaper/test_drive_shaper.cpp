// =============================================================================
// test/test_native/test_drive_shaper/test_drive_shaper.cpp
//
// The Drive Shaper (include/drive_shaper.h, #626): Smooth Drive's ramps on
// speed and steer, one fixed 20 ms step per DriveTask tick. A safety stop is
// never ramped and driving after it starts from zero; a reversal passes
// through zero; the live speed limit wins at once; and with every Setting
// neutral - the three times at 0, the steering limit at 100 and the curve at 0
// - the output is the input. Before the ramps, the steering limit scales steer
// into its own range and the response curve softens both around the centre
// (#627).
// =============================================================================

#include <stdint.h>
#include <stdlib.h>

#include <unity.h>

#include "config.h"
#include "drive_arbiter.h"
#include "drive_arbiter_test_hooks.h"  // driveArbiterReset()
#include "drive_shaper.h"
#include "failsafe_gate.h"
#include "robot_state.h"

int mockMux = 0;

void setUp() {
    failsafeInit(&mockMux);
    driveArbiterInit(&mockMux);
    driveArbiterReset();
}

void tearDown() {
    failsafeClear(FailsafeLayer::SBUS_HW);
    failsafeClear(FailsafeLayer::SBUS_WATCHDOG);
    failsafeClear(FailsafeLayer::WEB_TIMEOUT);
    failsafeClearEstop();
}

namespace {

constexpr DriveShaperSettings kNeutral = {0, 0, 0};
// The ticket's starting values: time to speed, time to stop, time to full turn.
constexpr DriveShaperSettings kStarting = {800, 400, 500};
constexpr uint32_t kTick = DRIVE_FRAME_PERIOD_MS;

DriveShaped step(DriveShaper& shaper, int16_t speed, int16_t steer, int16_t limit,
                 const DriveShaperSettings& settings, bool reset = false) {
    return driveShaperStep(shaper, speed, steer, reset, limit, settings);
}

// Ticks of `speed` until the output first equals it; fails past `maxTicks`.
int ticksToReachSpeed(DriveShaper& shaper, int16_t speed, int16_t limit,
                      const DriveShaperSettings& settings, int maxTicks) {
    for (int tick = 1; tick <= maxTicks; ++tick) {
        if (step(shaper, speed, 0, limit, settings).speed == speed) {
            return tick;
        }
    }
    return -1;
}

}  // namespace

// --- Neutral ---------------------------------------------------------------

void test_with_every_setting_neutral_the_output_is_the_input_on_every_tick() {
    DriveShaper shaper = {};
    const int16_t speeds[] = {0, 600, -600, 600, 37, -1, 0, -600, 250};
    const int16_t steers[] = {0, -600, 600, 0, -37, 1, 600, 0, -250};
    for (unsigned i = 0; i < sizeof(speeds) / sizeof(speeds[0]); ++i) {
        const DriveShaped out = step(shaper, speeds[i], steers[i], 600, kNeutral);
        TEST_ASSERT_EQUAL_INT16(speeds[i], out.speed);
        TEST_ASSERT_EQUAL_INT16(steers[i], out.steer);
    }
    // A lowered limit, with the arbiter's clamped input, is still the input.
    const DriveShaped capped = step(shaper, 200, -200, 200, kNeutral);
    TEST_ASSERT_EQUAL_INT16(200, capped.speed);
    TEST_ASSERT_EQUAL_INT16(-200, capped.steer);
}

void test_a_zeroed_shaper_is_the_state_after_an_update() {
    // Value-initialised state is "stopped": nothing to ramp down from.
    DriveShaper shaper = {};
    const DriveShaped out = step(shaper, 0, 0, 600, kStarting);
    TEST_ASSERT_EQUAL_INT16(0, out.speed);
    TEST_ASSERT_EQUAL_INT16(0, out.steer);
}

// --- Ramps -----------------------------------------------------------------

void test_a_full_stick_step_reaches_the_top_speed_in_the_time_to_speed() {
    DriveShaper shaper = {};
    // 800 ms at 20 ms a tick is 40 ticks, and never sooner.
    TEST_ASSERT_EQUAL_INT(800 / kTick, ticksToReachSpeed(shaper, 600, 600, kStarting, 200));
    // Halfway there, half the speed.
    DriveShaper half = {};
    DriveShaped out = {};
    for (unsigned tick = 0; tick < 400 / kTick; ++tick) {
        out = step(half, 600, 0, 600, kStarting);
    }
    TEST_ASSERT_EQUAL_INT16(300, out.speed);
}

void test_reverse_ramps_up_on_the_time_to_speed_too() {
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT(800 / kTick, ticksToReachSpeed(shaper, -600, 600, kStarting, 200));
}

void test_the_time_is_a_sweep_of_the_live_limit() {
    // At a 200 limit the same 800 ms reaches 200, not a third of the way to 600.
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT(800 / kTick, ticksToReachSpeed(shaper, 200, 200, kStarting, 200));
}

void test_letting_go_slows_down_over_the_time_to_stop() {
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT(800 / kTick, ticksToReachSpeed(shaper, 600, 600, kStarting, 200));
    DriveShaped out = {};
    int ticks = 0;
    do {
        out = step(shaper, 0, 0, 600, kStarting);
        ++ticks;
        TEST_ASSERT_TRUE(out.speed >= 0);
    } while (out.speed != 0 && ticks < 200);
    TEST_ASSERT_EQUAL_INT(400 / kTick, ticks);
}

void test_steering_ramps_on_its_own_time_both_ways() {
    DriveShaper shaper = {};
    int toFullTurn = -1;
    for (int tick = 1; tick <= 200; ++tick) {
        const DriveShaped out = step(shaper, 600, 600, 600, kStarting);
        if (tick == (int)(800 / kTick)) {
            TEST_ASSERT_EQUAL_INT16(600, out.speed);
        }
        if (out.steer == 600 && toFullTurn < 0) {
            toFullTurn = tick;
        }
    }
    // Full turn in 500 ms while speed takes its own 800 ms.
    TEST_ASSERT_EQUAL_INT(500 / kTick, toFullTurn);

    // Full right to full left is twice the sweep, on the same time per sweep.
    int toFullLeft = -1;
    for (int tick = 1; tick <= 200; ++tick) {
        if (step(shaper, 600, -600, 600, kStarting).steer == -600) {
            toFullLeft = tick;
            break;
        }
    }
    TEST_ASSERT_EQUAL_INT(2 * 500 / kTick, toFullLeft);

    // And back to straight ahead on the same time.
    int toStraight = -1;
    for (int tick = 1; tick <= 200; ++tick) {
        if (step(shaper, 600, 0, 600, kStarting).steer == 0) {
            toStraight = tick;
            break;
        }
    }
    TEST_ASSERT_EQUAL_INT(500 / kTick, toStraight);
}

void test_a_time_of_zero_makes_only_that_move_immediate() {
    const DriveShaperSettings instantStart = {0, 400, 500};
    DriveShaper shaper = {};
    DriveShaped out = step(shaper, 600, 600, 600, instantStart);
    TEST_ASSERT_EQUAL_INT16(600, out.speed);
    TEST_ASSERT_TRUE(out.steer < 600);

    const DriveShaperSettings instantStop = {800, 0, 0};
    DriveShaper other = {};
    TEST_ASSERT_EQUAL_INT(800 / kTick, ticksToReachSpeed(other, 600, 600, instantStop, 200));
    out = step(other, 0, 0, 600, instantStop);
    TEST_ASSERT_EQUAL_INT16(0, out.speed);
}

// --- Reversal --------------------------------------------------------------

void test_forward_to_reverse_passes_through_zero_on_stop_then_speed() {
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT(800 / kTick, ticksToReachSpeed(shaper, 600, 600, kStarting, 200));

    int zeroAt = -1;
    int fullReverseAt = -1;
    int16_t previous = 600;
    for (int tick = 1; tick <= 200; ++tick) {
        const DriveShaped out = step(shaper, -600, 0, 600, kStarting);
        // Never skips zero: a sign change only ever comes from zero itself.
        TEST_ASSERT_FALSE((previous > 0 && out.speed < 0) || (previous < 0 && out.speed > 0));
        // Never speeds up while still going forward.
        if (out.speed > 0) {
            TEST_ASSERT_TRUE(out.speed < previous);
        }
        if (out.speed == 0 && zeroAt < 0) {
            zeroAt = tick;
        }
        if (out.speed == -600) {
            fullReverseAt = tick;
            break;
        }
        previous = out.speed;
    }
    // Down on the time to stop, then up the other way on the time to speed.
    TEST_ASSERT_EQUAL_INT(400 / kTick, zeroAt);
    TEST_ASSERT_EQUAL_INT(400 / kTick + 800 / kTick, fullReverseAt);
}

void test_with_both_speed_times_zero_a_reversal_is_one_immediate_move() {
    const DriveShaperSettings turnOnly = {0, 0, 500};
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT16(600, step(shaper, 600, 0, 600, turnOnly).speed);
    TEST_ASSERT_EQUAL_INT16(-600, step(shaper, -600, 0, 600, turnOnly).speed);
}

// --- The cap ---------------------------------------------------------------

void test_the_output_never_exceeds_the_speed_limit() {
    DriveShaper shaper = {};
    srand(626);
    for (int tick = 0; tick < 5000; ++tick) {
        const int16_t limit = (int16_t)(rand() % (SPEED_LIMIT_MAX + 1));
        // Targets past the limit too, as a caller that did not clamp would send.
        const int16_t speed = (int16_t)(rand() % 2001 - 1000);
        const int16_t steer = (int16_t)(rand() % 2001 - 1000);
        const DriveShaperSettings settings = {(uint16_t)(rand() % 5001), (uint16_t)(rand() % 2001),
                                              (uint16_t)(rand() % 3001)};
        const DriveShaped out = step(shaper, speed, steer, limit, settings);
        TEST_ASSERT_TRUE(abs(out.speed) <= limit);
        TEST_ASSERT_TRUE(abs(out.steer) <= limit);
    }
}

void test_a_preset_lowered_while_driving_clamps_on_the_next_tick_and_so_does_the_state() {
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT(800 / kTick, ticksToReachSpeed(shaper, 600, 600, kStarting, 200));
    for (int tick = 0; tick < 30; ++tick) {
        step(shaper, 600, 600, 600, kStarting);
    }

    // The arbiter clamps the stick to the new limit; the shaper's output and
    // its own state follow on the same tick, not over the time to stop.
    DriveShaped out = step(shaper, 200, 200, 200, kStarting);
    TEST_ASSERT_EQUAL_INT16(200, out.speed);
    TEST_ASSERT_EQUAL_INT16(200, out.steer);

    // Raised again, it ramps up from 200, not from the 600 it held before.
    out = step(shaper, 600, 600, 600, kStarting);
    TEST_ASSERT_TRUE(out.speed > 200);
    TEST_ASSERT_TRUE(out.speed < 600);
    TEST_ASSERT_TRUE(out.steer > 200);
    TEST_ASSERT_TRUE(out.steer < 600);
}

void test_a_limit_of_zero_gives_zero() {
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT(800 / kTick, ticksToReachSpeed(shaper, 600, 600, kStarting, 200));
    const DriveShaped out = step(shaper, 600, 600, 0, kStarting);
    TEST_ASSERT_EQUAL_INT16(0, out.speed);
    TEST_ASSERT_EQUAL_INT16(0, out.steer);
}

// --- Small steps -----------------------------------------------------------

void test_the_lowest_limit_with_the_longest_time_still_reaches_the_limit() {
    // One unit in 5000 ms is 0.004 units a tick. It still gets there, on time.
    const DriveShaperSettings longest = {5000, 2000, 3000};
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT(5000 / kTick, ticksToReachSpeed(shaper, 1, 1, longest, 1000));

    int toStop = -1;
    for (int tick = 1; tick <= 1000; ++tick) {
        if (step(shaper, 0, 0, 1, longest).speed == 0) {
            toStop = tick;
            break;
        }
    }
    TEST_ASSERT_EQUAL_INT(2000 / kTick, toStop);

    int toFullTurn = -1;
    for (int tick = 1; tick <= 1000; ++tick) {
        if (step(shaper, 0, -1, 1, longest).steer == -1) {
            toFullTurn = tick;
            break;
        }
    }
    TEST_ASSERT_EQUAL_INT(3000 / kTick, toFullTurn);
}

void test_the_top_limit_with_the_longest_time_lands_on_time() {
    const DriveShaperSettings longest = {5000, 2000, 3000};
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT(5000 / kTick,
                          ticksToReachSpeed(shaper, SPEED_LIMIT_MAX, SPEED_LIMIT_MAX, longest, 1000));
}

// --- A target that changes direction mid-fraction ---------------------------
//
// At a low limit the state sits between two whole units for many ticks. The
// output must still never step away from where the target now is.

namespace {

constexpr DriveShaperSettings kLongest = {5000, 2000, 3000};

}  // namespace

void test_letting_go_mid_fraction_never_steps_the_speed_away_from_zero() {
    DriveShaper shaper = {};
    // Reverse at limit 1: 100 ticks of 5000 ms leaves the state at -0.4.
    for (int tick = 0; tick < 100; ++tick) {
        TEST_ASSERT_EQUAL_INT16(0, step(shaper, -1, 0, 1, kLongest).speed);
    }
    for (int tick = 0; tick < 200; ++tick) {
        TEST_ASSERT_EQUAL_INT16(0, step(shaper, 0, 0, 1, kLongest).speed);
    }
}

void test_a_reversal_mid_fraction_never_steps_the_speed_the_old_way() {
    DriveShaper shaper = {};
    for (int tick = 0; tick < 100; ++tick) {
        step(shaper, 1, 0, 1, kLongest);
    }
    // Forward state +0.4, output 0: a reverse command must not send +1.
    for (int tick = 0; tick < 400; ++tick) {
        TEST_ASSERT_TRUE(step(shaper, -1, 0, 1, kLongest).speed <= 0);
    }
    TEST_ASSERT_EQUAL_INT16(-1, step(shaper, -1, 0, 1, kLongest).speed);
}

void test_letting_go_mid_fraction_never_steps_the_steer_away_from_straight() {
    DriveShaper shaper = {};
    for (int tick = 0; tick < 50; ++tick) {
        TEST_ASSERT_EQUAL_INT16(0, step(shaper, 0, 1, 1, kLongest).steer);
    }
    for (int tick = 0; tick < 200; ++tick) {
        TEST_ASSERT_EQUAL_INT16(0, step(shaper, 0, 0, 1, kLongest).steer);
    }
}

void test_a_turn_reversed_mid_fraction_never_steps_the_steer_the_old_way() {
    DriveShaper shaper = {};
    for (int tick = 0; tick < 50; ++tick) {
        step(shaper, 0, -1, 1, kLongest);
    }
    for (int tick = 0; tick < 400; ++tick) {
        TEST_ASSERT_TRUE(step(shaper, 0, 1, 1, kLongest).steer >= 0);
    }
    TEST_ASSERT_EQUAL_INT16(1, step(shaper, 0, 1, 1, kLongest).steer);
}

void test_a_random_walk_never_steps_away_from_the_target() {
    DriveShaper shaper = {};
    srand(6261);
    int16_t limit = 1;
    int16_t speedTo = 0;
    int16_t steerTo = 0;
    DriveShaped last = {};
    DriveShaperSettings settings = kLongest;
    for (int tick = 0; tick < 200000; ++tick) {
        bool limitChanged = false;
        if (rand() % 97 == 0) {
            limit = (int16_t)(1 + rand() % 8);
            settings = {(uint16_t)(rand() % 5001), (uint16_t)(rand() % 2001), (uint16_t)(rand() % 3001)};
            limitChanged = true;
        }
        if (limitChanged || rand() % 23 == 0) {
            speedTo = (int16_t)(rand() % (2 * limit + 1) - limit);
            steerTo = (int16_t)(rand() % (2 * limit + 1) - limit);
        }
        const DriveShaped out = step(shaper, speedTo, steerTo, limit, settings);
        TEST_ASSERT_TRUE(abs(out.speed) <= limit);
        TEST_ASSERT_TRUE(abs(out.steer) <= limit);
        if (!limitChanged) {
            // Never further from this tick's target than the tick before, and
            // never past it, on the tick the target changes as on any other.
            TEST_ASSERT_TRUE(abs(out.speed - speedTo) <= abs(last.speed - speedTo));
            TEST_ASSERT_TRUE(abs(out.steer - steerTo) <= abs(last.steer - steerTo));
            TEST_ASSERT_TRUE((last.speed - speedTo) * (out.speed - speedTo) >= 0);
            TEST_ASSERT_TRUE((last.steer - steerTo) * (out.steer - steerTo) >= 0);
        }
        last = out;
    }
}

// --- Reset -----------------------------------------------------------------

void test_a_reset_gives_zero_on_the_same_tick_and_driving_afterwards_starts_from_zero() {
    DriveShaper shaper = {};
    TEST_ASSERT_EQUAL_INT(800 / kTick, ticksToReachSpeed(shaper, 600, 600, kStarting, 200));

    DriveShaped out = step(shaper, 600, 600, 600, kStarting, true);
    TEST_ASSERT_EQUAL_INT16(0, out.speed);
    TEST_ASSERT_EQUAL_INT16(0, out.steer);

    // The first tick after is one step up from zero, never the old 600.
    out = step(shaper, 600, 600, 600, kStarting);
    TEST_ASSERT_EQUAL_INT16(600 * kTick / 800, out.speed);
    TEST_ASSERT_EQUAL_INT16(600 * kTick / 500, out.steer);
}

// --- From the arbiter ------------------------------------------------------
//
// The DriveTask seam (src/tasks/drive.cpp): the arbiter resolves, the shaper
// shapes with reset = failsafeActive || stopNow. Each safety stop below is
// reached at full speed, gives zero on its own tick, and the drive that
// follows starts from zero.

namespace {

struct Seam {
    DriveArbiterConfig cfg;
    DriveShaper shaper;
    uint32_t nowMs;

    DriveShaped tick() {
        nowMs += kTick;
        const DriveOutput out = driveArbiterResolve(cfg, nowMs);
        return driveShaperStep(shaper, out.speed, out.steer, out.failsafeActive || out.stopNow,
                               cfg.speedLimitMax, kStarting);
    }
};

Seam seam(bool webControlEnabled) {
    Seam s = {};
    s.cfg = {.speedLimitMax = 600, .webDriveTimeoutMs = 500, .rcDriveTimeoutMs = 300,
             .webControlEnabled = webControlEnabled};
    s.nowMs = 10000;
    return s;
}

void radioToFullSpeed(Seam& s) {
    DriveShaped out = {};
    for (int tick = 0; tick < 100; ++tick) {
        driveArbiterSubmit(DriveSource::RC, 600, 0, s.nowMs + kTick);
        out = s.tick();
    }
    TEST_ASSERT_EQUAL_INT16(600, out.speed);
}

void webToFullSpeed(Seam& s) {
    DriveShaped out = {};
    for (int tick = 0; tick < 100; ++tick) {
        driveArbiterSubmit(DriveSource::RC, 0, 0, s.nowMs + kTick);
        driveArbiterSubmit(DriveSource::WEB_API, 600, 0, s.nowMs + kTick);
        out = s.tick();
    }
    TEST_ASSERT_EQUAL_INT16(600, out.speed);
}

// One tick of the radio at full stick: the first step up from zero.
void radioDrivesFromZero(Seam& s) {
    driveArbiterSubmit(DriveSource::RC, 600, 0, s.nowMs + kTick);
    TEST_ASSERT_EQUAL_INT16(600 * kTick / 800, s.tick().speed);
}

}  // namespace

void test_a_lost_radio_stops_at_once_and_driving_afterwards_starts_from_zero() {
    Seam s = seam(false);
    radioToFullSpeed(s);

    failsafeTrigger(FailsafeLayer::SBUS_HW);
    driveArbiterSubmit(DriveSource::RC, 600, 0, s.nowMs + kTick);
    TEST_ASSERT_EQUAL_INT16(0, s.tick().speed);

    failsafeClear(FailsafeLayer::SBUS_HW);
    radioDrivesFromZero(s);
}

void test_a_radio_commanded_stop_stops_at_once_and_driving_afterwards_starts_from_zero() {
    Seam s = seam(false);
    radioToFullSpeed(s);

    driveArbiterSubmitStop(DriveSource::RC, s.nowMs + kTick);
    TEST_ASSERT_EQUAL_INT16(0, s.tick().speed);

    radioDrivesFromZero(s);
}

void test_a_web_commanded_stop_stops_at_once_and_driving_afterwards_starts_from_zero() {
    Seam s = seam(true);
    webToFullSpeed(s);

    driveArbiterSubmit(DriveSource::RC, 0, 0, s.nowMs + kTick);
    driveArbiterSubmitStop(DriveSource::WEB_API, s.nowMs + kTick);
    TEST_ASSERT_EQUAL_INT16(0, s.tick().speed);

    driveArbiterSubmit(DriveSource::RC, 0, 0, s.nowMs + kTick);
    driveArbiterSubmit(DriveSource::WEB_API, 600, 0, s.nowMs + kTick);
    TEST_ASSERT_EQUAL_INT16(600 * kTick / 800, s.tick().speed);
}

void test_a_quiet_browser_stops_at_once_and_driving_afterwards_starts_from_zero() {
    Seam s = seam(true);
    webToFullSpeed(s);

    // The browser goes quiet over centred sticks. Its last command drives on
    // until the web control timeout, then the dead-man stop is a stop now.
    DriveShaped out = {};
    int ticks = 0;
    do {
        driveArbiterSubmit(DriveSource::RC, 0, 0, s.nowMs + kTick);
        out = s.tick();
        ++ticks;
    } while (out.speed == 600 && ticks < 100);
    TEST_ASSERT_EQUAL_INT16(0, out.speed);

    radioDrivesFromZero(s);
}

void test_no_valid_source_stops_at_once_and_driving_afterwards_starts_from_zero() {
    Seam s = seam(false);
    radioToFullSpeed(s);

    // Every command goes stale: the radio's timeout passes with nothing heard.
    DriveShaped out = {};
    int ticks = 0;
    do {
        out = s.tick();
        ++ticks;
    } while (out.speed == 600 && ticks < 100);
    TEST_ASSERT_EQUAL_INT16(0, out.speed);

    radioDrivesFromZero(s);
}

void test_a_latched_estop_stops_at_once_and_driving_afterwards_starts_from_zero() {
    Seam s = seam(false);
    radioToFullSpeed(s);

    failsafeTrigger(FailsafeLayer::ESTOP);
    for (int tick = 0; tick < 10; ++tick) {
        driveArbiterSubmit(DriveSource::RC, 600, 0, s.nowMs + kTick);
        TEST_ASSERT_EQUAL_INT16(0, s.tick().speed);
    }

    failsafeClearEstop();
    radioDrivesFromZero(s);
}

// --- Steering limit and response curve (#627) ------------------------------

namespace {

DriveShaperSettings shaping(uint16_t speedMs, uint16_t stopMs, uint16_t turnMs, uint8_t steeringPct,
                            uint8_t curvePct) {
    DriveShaperSettings settings = {speedMs, stopMs, turnMs};
    settings.steeringLimitPct = steeringPct;
    settings.responseCurvePct = curvePct;
    return settings;
}

// The output once the ramps have settled on a held stick.
DriveShaped settled(int16_t speed, int16_t steer, int16_t limit, const DriveShaperSettings& settings) {
    DriveShaper shaper = {};
    DriveShaped out = {};
    for (int tick = 0; tick < 400; ++tick) {
        out = step(shaper, speed, steer, limit, settings);
    }
    return out;
}

const DriveShaperSettings kRampsOffAndOn[] = {kNeutral, kStarting};

}  // namespace

void test_the_steering_limit_lowers_steer_and_leaves_speed_alone() {
    for (const DriveShaperSettings& ramps : kRampsOffAndOn) {
        const DriveShaperSettings half =
            shaping(ramps.timeToSpeedMs, ramps.timeToStopMs, ramps.timeToFullTurnMs, 50, 0);
        // Full stick gives exactly the steering range, half stick half of it.
        DriveShaped out = settled(600, 600, 600, half);
        TEST_ASSERT_EQUAL_INT16(600, out.speed);
        TEST_ASSERT_EQUAL_INT16(300, out.steer);
        out = settled(-300, -300, 600, half);
        TEST_ASSERT_EQUAL_INT16(-300, out.speed);
        TEST_ASSERT_EQUAL_INT16(-150, out.steer);
        // Scaled to the live limit's range, not cut off at it.
        out = settled(200, -200, 200, half);
        TEST_ASSERT_EQUAL_INT16(200, out.speed);
        TEST_ASSERT_EQUAL_INT16(-100, out.steer);
    }
}

void test_the_response_curve_is_softer_at_the_centre_and_exact_at_full_stick() {
    for (const DriveShaperSettings& ramps : kRampsOffAndOn) {
        const DriveShaperSettings curved =
            shaping(ramps.timeToSpeedMs, ramps.timeToStopMs, ramps.timeToFullTurnMs, 100, 30);
        // Full stick reaches full output, both ways, on speed and on steer.
        DriveShaped out = settled(600, -600, 600, curved);
        TEST_ASSERT_EQUAL_INT16(600, out.speed);
        TEST_ASSERT_EQUAL_INT16(-600, out.steer);
        // Half stick is softer: 300 * (70 + 30 / 4) / 100 = 232.5, rounded out.
        out = settled(300, 300, 600, curved);
        TEST_ASSERT_EQUAL_INT16(233, out.speed);
        TEST_ASSERT_EQUAL_INT16(233, out.steer);
        out = settled(-300, -300, 600, curved);
        TEST_ASSERT_EQUAL_INT16(-233, out.speed);
        TEST_ASSERT_EQUAL_INT16(-233, out.steer);
    }
}

void test_the_response_curve_never_falls_as_the_stick_moves_out_and_is_the_same_both_ways() {
    const uint8_t curves[] = {1, 30, 50, 100};
    const int16_t limits[] = {1, 7, 200, 600};
    for (uint8_t curve : curves) {
        for (int16_t limit : limits) {
            const DriveShaperSettings curved = shaping(0, 0, 0, 100, curve);
            DriveShaped previous = {};
            for (int16_t stick = 0; stick <= limit; ++stick) {
                DriveShaper forward = {};
                DriveShaper backward = {};
                const DriveShaped out = step(forward, stick, stick, limit, curved);
                const DriveShaped mirror = step(backward, (int16_t)-stick, (int16_t)-stick, limit, curved);
                TEST_ASSERT_TRUE(out.speed >= previous.speed);
                TEST_ASSERT_TRUE(out.steer >= previous.steer);
                TEST_ASSERT_TRUE(out.speed <= stick);
                TEST_ASSERT_EQUAL_INT16(-out.speed, mirror.speed);
                TEST_ASSERT_EQUAL_INT16(-out.steer, mirror.steer);
                previous = out;
            }
            TEST_ASSERT_EQUAL_INT16(limit, previous.speed);
            TEST_ASSERT_EQUAL_INT16(limit, previous.steer);
        }
    }
}

void test_the_output_never_exceeds_the_speed_limit_nor_the_steering_range() {
    DriveShaper shaper = {};
    srand(627);
    for (int tick = 0; tick < 20000; ++tick) {
        const int16_t limit = (int16_t)(rand() % (SPEED_LIMIT_MAX + 1));
        const int16_t speed = (int16_t)(rand() % 2001 - 1000);
        const int16_t steer = (int16_t)(rand() % 2001 - 1000);
        const bool rampsOn = rand() % 2 == 0;
        const DriveShaperSettings settings =
            shaping(rampsOn ? (uint16_t)(rand() % 5001) : 0, rampsOn ? (uint16_t)(rand() % 2001) : 0,
                    rampsOn ? (uint16_t)(rand() % 3001) : 0, (uint8_t)(10 + rand() % 91),
                    (uint8_t)(rand() % 101));
        int32_t range = (limit * settings.steeringLimitPct + 50) / 100;
        if (limit > 0 && range < 1) {
            range = 1;
        }
        const DriveShaped out = step(shaper, speed, steer, limit, settings);
        TEST_ASSERT_TRUE(abs(out.speed) <= limit);
        TEST_ASSERT_TRUE(abs(out.steer) <= range);
    }
}

void test_with_both_neutral_the_output_is_the_ramps_alone_over_a_random_walk() {
    DriveShaper shaped = {};
    DriveShaper rampsAlone = {};
    srand(6270);
    int16_t limit = 600;
    int16_t speedTo = 0;
    int16_t steerTo = 0;
    DriveShaperSettings settings = kStarting;
    for (int tick = 0; tick < 100000; ++tick) {
        bool limitChanged = false;
        if (rand() % 97 == 0) {
            limit = (int16_t)(1 + rand() % SPEED_LIMIT_MAX);
            settings = {(uint16_t)(rand() % 5001), (uint16_t)(rand() % 2001), (uint16_t)(rand() % 3001)};
            limitChanged = true;
        }
        // The ramps alone take targets the step has already held to the limit.
        if (limitChanged || rand() % 13 == 0) {
            speedTo = (int16_t)(rand() % (2 * limit + 1) - limit);
            steerTo = (int16_t)(rand() % (2 * limit + 1) - limit);
        }
        const DriveShaped out = step(shaped, speedTo, steerTo, limit, settings);
        const DriveShaped ramp =
            drive_shaper_detail::ramp(rampsAlone, speedTo, steerTo, limit, limit, settings);
        TEST_ASSERT_EQUAL_INT16(ramp.speed, out.speed);
        TEST_ASSERT_EQUAL_INT16(ramp.steer, out.steer);
    }
}

void test_the_lowest_speed_limit_with_the_lowest_steering_limit_still_steers_at_full_stick() {
    for (const DriveShaperSettings& ramps : kRampsOffAndOn) {
        const DriveShaperSettings lowest =
            shaping(ramps.timeToSpeedMs, ramps.timeToStopMs, ramps.timeToFullTurnMs, 10, 100);
        TEST_ASSERT_EQUAL_INT16(1, settled(0, 1, 1, lowest).steer);
        TEST_ASSERT_EQUAL_INT16(-1, settled(0, -1, 1, lowest).steer);
    }
}

void test_the_time_to_full_turn_holds_at_a_steering_limit_of_half() {
    const DriveShaperSettings half = shaping(800, 400, 500, 50, 0);
    DriveShaper shaper = {};
    int toFullTurn = -1;
    for (int tick = 1; tick <= 200; ++tick) {
        const DriveShaped out = step(shaper, 0, 600, 600, half);
        TEST_ASSERT_TRUE(out.steer <= 300);
        if (out.steer == 300) {
            toFullTurn = tick;
            break;
        }
    }
    // Straight ahead to the full steering range in 500 ms, not in half of it.
    TEST_ASSERT_EQUAL_INT(500 / kTick, toFullTurn);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_with_every_setting_neutral_the_output_is_the_input_on_every_tick);
    RUN_TEST(test_a_zeroed_shaper_is_the_state_after_an_update);
    RUN_TEST(test_a_full_stick_step_reaches_the_top_speed_in_the_time_to_speed);
    RUN_TEST(test_reverse_ramps_up_on_the_time_to_speed_too);
    RUN_TEST(test_the_time_is_a_sweep_of_the_live_limit);
    RUN_TEST(test_letting_go_slows_down_over_the_time_to_stop);
    RUN_TEST(test_steering_ramps_on_its_own_time_both_ways);
    RUN_TEST(test_a_time_of_zero_makes_only_that_move_immediate);
    RUN_TEST(test_forward_to_reverse_passes_through_zero_on_stop_then_speed);
    RUN_TEST(test_with_both_speed_times_zero_a_reversal_is_one_immediate_move);
    RUN_TEST(test_the_output_never_exceeds_the_speed_limit);
    RUN_TEST(test_a_preset_lowered_while_driving_clamps_on_the_next_tick_and_so_does_the_state);
    RUN_TEST(test_a_limit_of_zero_gives_zero);
    RUN_TEST(test_the_lowest_limit_with_the_longest_time_still_reaches_the_limit);
    RUN_TEST(test_the_top_limit_with_the_longest_time_lands_on_time);
    RUN_TEST(test_letting_go_mid_fraction_never_steps_the_speed_away_from_zero);
    RUN_TEST(test_a_reversal_mid_fraction_never_steps_the_speed_the_old_way);
    RUN_TEST(test_letting_go_mid_fraction_never_steps_the_steer_away_from_straight);
    RUN_TEST(test_a_turn_reversed_mid_fraction_never_steps_the_steer_the_old_way);
    RUN_TEST(test_a_random_walk_never_steps_away_from_the_target);
    RUN_TEST(test_a_reset_gives_zero_on_the_same_tick_and_driving_afterwards_starts_from_zero);
    RUN_TEST(test_a_lost_radio_stops_at_once_and_driving_afterwards_starts_from_zero);
    RUN_TEST(test_a_radio_commanded_stop_stops_at_once_and_driving_afterwards_starts_from_zero);
    RUN_TEST(test_a_web_commanded_stop_stops_at_once_and_driving_afterwards_starts_from_zero);
    RUN_TEST(test_a_quiet_browser_stops_at_once_and_driving_afterwards_starts_from_zero);
    RUN_TEST(test_no_valid_source_stops_at_once_and_driving_afterwards_starts_from_zero);
    RUN_TEST(test_a_latched_estop_stops_at_once_and_driving_afterwards_starts_from_zero);
    RUN_TEST(test_the_steering_limit_lowers_steer_and_leaves_speed_alone);
    RUN_TEST(test_the_response_curve_is_softer_at_the_centre_and_exact_at_full_stick);
    RUN_TEST(test_the_response_curve_never_falls_as_the_stick_moves_out_and_is_the_same_both_ways);
    RUN_TEST(test_the_output_never_exceeds_the_speed_limit_nor_the_steering_range);
    RUN_TEST(test_with_both_neutral_the_output_is_the_ramps_alone_over_a_random_walk);
    RUN_TEST(test_the_lowest_speed_limit_with_the_lowest_steering_limit_still_steers_at_full_stick);
    RUN_TEST(test_the_time_to_full_turn_holds_at_a_steering_limit_of_half);
    return UNITY_END();
}
