// =============================================================================
// include/drive_shaper.h
//
// The Drive Shaper (#626): Smooth Drive's ramps. One step per DriveTask tick,
// after the drive arbiter and before the Foot Drive backend
// (src/tasks/drive.cpp), on speed and steer before any Foot Mixer, so radio
// and web driving are shaped alike on every Foot Drive. Pure logic,
// header-only: no clock, no lock, no config read, no logging, no heap, so it
// runs on the Core 1 real-time path every tick.
//
// THE STEP, in this order (one call per DRIVE_FRAME_PERIOD_MS, a fixed step,
// never a measured one):
//   1. reset     a safety stop - any failsafe, and every stop now the arbiter
//                resolves (include/drive_arbiter.h: `failsafeActive ||
//                stopNow`) - zeroes both outputs and both states on this tick.
//                A safety stop is never ramped, and driving after it starts
//                from zero. A limit of 0 is the same.
//   2. clamp     both states, and both targets, to the live limit: a preset
//                lowered while driving wins on this tick, not over the time to
//                stop.
//   3. speed     moving away from zero ramps on the time to speed; towards
//                zero, or to the other sign, on the time to stop, and a
//                reversal halts at zero on that tick and starts the other way
//                on the next.
//   4. steer     the time to full turn, both ways.
// A time of 0 makes that move immediate, and a reversal with both speed times
// at 0 is one immediate move, so with all three at 0 the output is the input
// on every tick: a droid updated to this firmware drives as it did before.
//
// Ramps are set in time, not rate, as ADR 0052 does for body parts. A time is
// a full sweep of the LIVE limit, stop to top speed (or straight ahead to full
// turn): one tick's step is limit * DRIVE_FRAME_PERIOD_MS / time. At limit 1
// and 5000 ms that is 0.004 units a tick, so the state is kept in fixed point,
// and the step is rounded up: never 0, and a sweep lands in at most
// ceil(time / DRIVE_FRAME_PERIOD_MS) ticks, never later. The state lands on the
// target exactly, never past it, and the whole-unit output never steps away
// from it.
// =============================================================================
#pragma once

#include <stdint.h>

#include "config.h"  // SPEED_LIMIT_MAX, DRIVE_FRAME_PERIOD_MS

// The builder's three Smooth Drive Settings (src/config_settings.cpp, Drive
// section), in milliseconds; 0 is off for that move.
struct DriveShaperSettings {
    uint16_t timeToSpeedMs;     // stop to the limit
    uint16_t timeToStopMs;      // the limit to stop
    uint16_t timeToFullTurnMs;  // straight ahead to full steering
};

// Where the ramps are, in units of 1/65536, and the whole units last sent.
// Value-initialised it is stopped.
struct DriveShaper {
    int32_t speed;
    int32_t steer;
    int16_t lastSpeed;
    int16_t lastSteer;
};

struct DriveShaped {
    int16_t speed;
    int16_t steer;
};

namespace drive_shaper_detail {

constexpr int kFractionBits = 16;
constexpr int32_t kOne = (int32_t)1 << kFractionBits;

// The largest product the step takes: a full limit in fixed point times a tick.
static_assert((int64_t)SPEED_LIMIT_MAX * kOne * DRIVE_FRAME_PERIOD_MS <= INT32_MAX,
              "the Drive Shaper's step no longer fits an int32_t");

// One tick's step for a sweep of `bound` (already in fixed point) in `timeMs`,
// rounded up; 0 for a time of 0, which the caller takes as "immediate".
inline int32_t stepFor(int32_t bound, uint16_t timeMs) {
    if (timeMs == 0) {
        return 0;
    }
    const int32_t sweep = bound * (int32_t)DRIVE_FRAME_PERIOD_MS;
    return (sweep + timeMs - 1) / timeMs;
}

// `from` moved towards `to` by `step`, not past it; a step of 0 is immediate.
inline int32_t approach(int32_t from, int32_t to, int32_t step) {
    if (step == 0) {
        return to;
    }
    if (from < to) {
        return (to - from) > step ? from + step : to;
    }
    return (from - to) > step ? from - step : to;
}

inline int32_t clampTo(int32_t value, int32_t bound) {
    if (value > bound) {
        return bound;
    }
    return value < -bound ? -bound : value;
}

// The output in whole units, rounded away from `aim`, the target this tick's
// step moved the state towards. The state is never past its aim, so neither is
// the output, and it lands on the aim on the tick the state does: a ramp down
// at limit 1 reads 1 until it has taken its whole time, not 0 from the first
// tick. Then held between `last`, the whole units sent on the tick before
// (already within the live limit), and the aim: when the aim changes side of
// a state caught between two units, rounding away from the new aim would step
// the output one unit away from it - at limit 1, a stick let go after sending
// 0 would send -1 for most of the time to stop.
inline int16_t toUnits(int32_t fixed, int32_t aim, int32_t last) {
    int32_t whole = fixed / kOne;  // toward zero
    const int32_t rest = fixed % kOne;
    if (rest < 0 && fixed < aim) {
        whole -= 1;
    } else if (rest > 0 && fixed > aim) {
        whole += 1;
    }
    const int32_t aimUnits = aim / kOne;  // whole: every aim is a whole target or 0
    const int32_t low = last < aimUnits ? last : aimUnits;
    const int32_t high = last < aimUnits ? aimUnits : last;
    return (int16_t)(whole < low ? low : whole > high ? high : whole);
}

}  // namespace drive_shaper_detail

// -----------------------------------------------------------------------------
// driveShaperStep()
// The step above. `targetSpeed` and `targetSteer` are this tick's resolved
// output; `reset` is `failsafeActive || stopNow`; `speedLimitMax` is the live
// drive.speedLimitMax the arbiter clamped with, held to 0..SPEED_LIMIT_MAX
// here too, so a caller that got it wrong still cannot lift the output past
// the DriveTask speed cap.
// thread-safe: no (one shaper per caller; DriveTask owns its only one)
// -----------------------------------------------------------------------------
inline DriveShaped driveShaperStep(DriveShaper& shaper, int16_t targetSpeed, int16_t targetSteer,
                                   bool reset, int16_t speedLimitMax,
                                   const DriveShaperSettings& settings) {
    using namespace drive_shaper_detail;

    const int32_t limit = speedLimitMax < 0 ? 0
                          : speedLimitMax > SPEED_LIMIT_MAX ? SPEED_LIMIT_MAX
                                                            : speedLimitMax;
    if (reset || limit == 0) {
        shaper = {};
        return {0, 0};
    }

    const int32_t bound = limit * kOne;
    shaper.speed = clampTo(shaper.speed, bound);
    shaper.steer = clampTo(shaper.steer, bound);
    const int32_t lastSpeed = clampTo(shaper.lastSpeed, limit);
    const int32_t lastSteer = clampTo(shaper.lastSteer, limit);
    const int32_t speedTo = clampTo((int32_t)targetSpeed * kOne, bound);
    const int32_t steerTo = clampTo((int32_t)targetSteer * kOne, bound);

    // Not reversing, the state and the target are on one side of zero (or
    // one of them is zero), so "away from zero" is the larger magnitude.
    const bool reversing = (shaper.speed > 0 && speedTo < 0) || (shaper.speed < 0 && speedTo > 0);
    const int32_t toSpeed = stepFor(bound, settings.timeToSpeedMs);
    const int32_t toStop = stepFor(bound, settings.timeToStopMs);
    int32_t speedAim = speedTo;
    int32_t speedStep = toStop;
    if (reversing && !(toStop == 0 && toSpeed == 0)) {
        speedAim = 0;  // halt at zero; the other way starts on the next tick
    } else if (reversing) {
        speedStep = 0;  // both legs immediate: one immediate move
    } else if ((speedTo < 0 ? -speedTo : speedTo) > (shaper.speed < 0 ? -shaper.speed : shaper.speed)) {
        speedStep = toSpeed;
    }
    shaper.speed = approach(shaper.speed, speedAim, speedStep);
    shaper.steer = approach(shaper.steer, steerTo, stepFor(bound, settings.timeToFullTurnMs));

    shaper.lastSpeed = toUnits(shaper.speed, speedAim, lastSpeed);
    shaper.lastSteer = toUnits(shaper.steer, steerTo, lastSteer);
    return {shaper.lastSpeed, shaper.lastSteer};
}
