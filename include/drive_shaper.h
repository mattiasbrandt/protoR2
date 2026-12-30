// =============================================================================
// include/drive_shaper.h
//
// The Drive Shaper (#626, #627): Smooth Drive's steering limit, response curve
// and ramps. One step per DriveTask tick, after the drive arbiter and before
// the Foot Drive backend (src/tasks/drive.cpp), on speed and steer before any
// Foot Mixer, so radio and web driving are shaped alike on every Foot Drive.
// Pure logic, header-only: no clock, no lock, no config read, no logging, no
// heap, so it runs on the Core 1 real-time path every tick.
//
// THE STEP, in this order (one call per DRIVE_FRAME_PERIOD_MS, a fixed step,
// never a measured one):
//   1. reset     a safety stop - any failsafe, and every stop now the arbiter
//                resolves (include/drive_arbiter.h: `failsafeActive ||
//                stopNow`) - zeroes both outputs and both states on this tick.
//                A safety stop is never ramped, and driving after it starts
//                from zero. A limit of 0 is the same, and so is a Foot Drive
//                that held the feet at zero (DriveBackend::feetHeld(),
//                include/drive_backend.h): the ramp starts from zero when
//                the hold ends.
//   2. clamp     both targets to the live limit.
//   3. steering  the steering limit (#627): the steering range is
//      limit     limit * percent / 100, rounded, never below 1, and the steer
//                target is scaled into it, not cut off at it, so the whole
//                stick stays useful and full stick gives exactly the range.
//   4. response  the response curve (#627), on speed over the live limit and
//      curve     on steer over the steering range r:
//                  t * ((100 - c) * r^2 + c * t^2) / (100 * r^2)
//                softer around the centre, exactly r at full stick, the same
//                both ways, and never falling as the stick moves out.
//   5. speed     both states clamped (speed to the limit, steer to the steering
//                range), so a preset or steering limit lowered while driving
//                wins on this tick, not over the time to stop. Then moving
//                away from zero ramps on the time to speed; towards zero, or
//                to the other sign, on the time to stop, and a reversal halts
//                at zero on that tick and starts the other way on the next.
//   6. steer     the time to full turn, both ways.
// Steps 3 and 4 change only the target, rounded to the nearest whole unit
// alike for both signs: the ramps rely on a whole target (toUnits()). At a
// steering limit of 100 % and a curve of 0 the target is untouched, so the
// output is the ramps' alone. A time of 0 makes that move immediate, and a
// reversal with both speed times at 0 is one immediate move, so with all five
// neutral the output is the input on every tick: a droid updated to this
// firmware drives as it did before.
//
// Ramps are set in time, not rate, as ADR 0052 does for body parts. A time is
// a full sweep: stop to the LIVE limit, or straight ahead to full steering,
// which is the steering range. One tick's step is that sweep *
// DRIVE_FRAME_PERIOD_MS / time. At limit 1 and 5000 ms that is 0.004 units a
// tick, so the state is kept in fixed point, and the step is rounded up: never
// 0, and a sweep lands in at most ceil(time / DRIVE_FRAME_PERIOD_MS) ticks,
// never later. The state lands on the target exactly, never past it, and the
// whole-unit output never steps away from it.
// =============================================================================
#pragma once

#include <stdint.h>

#include "config.h"  // SPEED_LIMIT_MAX, DRIVE_FRAME_PERIOD_MS

// The builder's five Smooth Drive Settings (src/config_settings.cpp, Drive
// section). Each member's initialiser is its neutral value, so a caller that
// names only the times gets the ramps alone.
struct DriveShaperSettings {
    uint16_t timeToSpeedMs = 0;      // ms, stop to the limit; 0 is off
    uint16_t timeToStopMs = 0;       // ms, the limit to stop; 0 is off
    uint16_t timeToFullTurnMs = 0;   // ms, straight ahead to full steering; 0 is off
    uint8_t steeringLimitPct = 100;  // the steering range, % of the limit; 100 is off
    uint8_t responseCurvePct = 0;    // softness around the centre; 0 is linear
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

// num / den rounded to the nearest whole, halves away from zero, so a value
// and its negative round to a value and its negative; den > 0.
inline int32_t divRounded(int64_t num, int64_t den) {
    const int64_t magnitude = ((num < 0 ? -num : num) + den / 2) / den;
    return (int32_t)(num < 0 ? -magnitude : magnitude);
}

// The steering range for `percent` of `limit` (limit > 0): rounded, never
// below 1, so the lowest limit still steers, and never past the limit.
inline int32_t steeringRange(int32_t limit, uint8_t percent) {
    const int32_t held = percent > 100 ? 100 : percent;
    const int32_t range = divRounded((int64_t)limit * held, 100);
    return range < 1 ? 1 : range;
}

// The response curve on `t`, a whole target within -r..r (r > 0). The product
// is int64_t: 600^3 * 100 does not fit an int32_t.
inline int32_t curved(int32_t t, int32_t r, uint8_t curvePct) {
    const int64_t c = curvePct > 100 ? 100 : curvePct;
    const int64_t r2 = (int64_t)r * r;
    return divRounded((int64_t)t * ((100 - c) * r2 + c * t * t), 100 * r2);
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

// Steps 5 and 6: the ramps alone, towards whole targets already within
// -limit..limit (speed) and -steerRange..steerRange (steer), limit > 0 and
// 1 <= steerRange <= limit.
inline DriveShaped ramp(DriveShaper& shaper, int32_t targetSpeed, int32_t targetSteer, int32_t limit,
                        int32_t steerRange, const DriveShaperSettings& settings) {
    const int32_t bound = limit * kOne;
    const int32_t steerBound = steerRange * kOne;
    shaper.speed = clampTo(shaper.speed, bound);
    shaper.steer = clampTo(shaper.steer, steerBound);
    const int32_t lastSpeed = clampTo(shaper.lastSpeed, limit);
    const int32_t lastSteer = clampTo(shaper.lastSteer, steerRange);
    const int32_t speedTo = targetSpeed * kOne;
    const int32_t steerTo = targetSteer * kOne;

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
    // Time to full turn is straight ahead to full steering, the steering range.
    shaper.steer = approach(shaper.steer, steerTo, stepFor(steerBound, settings.timeToFullTurnMs));

    shaper.lastSpeed = toUnits(shaper.speed, speedAim, lastSpeed);
    shaper.lastSteer = toUnits(shaper.steer, steerTo, lastSteer);
    return {shaper.lastSpeed, shaper.lastSteer};
}

}  // namespace drive_shaper_detail

// -----------------------------------------------------------------------------
// driveShaperStep()
// The step above. `targetSpeed` and `targetSteer` are this tick's resolved
// output; `reset` is `failsafeActive || stopNow`, or the Foot Drive holding the
// feet (DriveTask adds it); `speedLimitMax` is the live
// drive.speedLimitMax the arbiter clamped with, held to 0..SPEED_LIMIT_MAX
// here too, so a caller that got it wrong still cannot lift the output past
// the DriveTask speed cap. Both percentages are held to 100 for the same
// reason: the steering range never passes the limit.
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

    const int32_t speedTo = clampTo(targetSpeed, limit);
    const int32_t steerRange = steeringRange(limit, settings.steeringLimitPct);
    const int32_t steerTo = divRounded((int64_t)clampTo(targetSteer, limit) * steerRange, limit);
    return ramp(shaper, curved(speedTo, limit, settings.responseCurvePct),
                curved(steerTo, steerRange, settings.responseCurvePct), limit, steerRange, settings);
}
