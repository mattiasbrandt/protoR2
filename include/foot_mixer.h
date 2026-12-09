// =============================================================================
// include/foot_mixer.h
//
// The Foot Mixer (#541): one resolved (speed, steer) pair into one command per
// foot, for a Foot Drive whose controller cannot mix them itself - a Flipsky Mini V6 MK5's
// two ESCs, over R/C PWM or VESC UART - or that the droid drives in independent
// mode, a Sabertooth (#564). Pure logic, header-only: no hardware,
// no FreeRTOS, no heap, so a backend may call it on the Core 1 real-time path
// every tick.
//
// WHERE IT SITS. Below the drive seam (include/drive_backend.h), inside the
// backend that needs it. Everything above the seam is unchanged: the arbiter
// has already clamped speed and steer to +/-speedLimitMax and zeroed them on a
// failsafe, so a zero frame arrives here as (0, 0) and leaves as (0, 0) in
// every setting combination. A hoverboard mixes for itself and never calls this.
//
// THE RULE, in this order:
//   1. mix       left = speed + steer, right = speed - steer   (+steer turns
//                right: rc_channel_mapper.h, -1000 full left, +1000 full right)
//   2. saturate  each foot on its own at +/-limit, the speedLimitMax the arbiter
//                clamps to. A turn at full speed therefore pins the outer foot
//                at the cap rather than pushing it past: the cap is the ceiling
//                on either foot, turning or not.
//   3. swap      left and right exchanged
//   4. reverse   the left output negated, then the right
// Swap comes before reverse, so "reverse left" always acts on what ends up on
// the left output - the backend's left foot channel - whether or not swap is set.
//
// Worked example, limit 600: speed 500, steer 300 mixes to (800, 200),
// saturates to (600, 200); with swap (200, 600); with swap and reverse left
// (-200, 600).
//
// The output keeps the seam's -1000..1000 scale; turning it into a duty, a
// pulse or a wire value is the backend's (600 of 1000 is 60 % duty, #532).
// =============================================================================
#pragma once

#include <stdint.h>

#include "config.h"  // SPEED_LIMIT_MAX - the DriveTask speed cap, never exceeded

// The builder's three Foot Mixer Settings (src/config_settings.cpp, Drive
// section, declared only where PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC or
// PA_CAP_DRIVE_BACKEND_SABERTOOTH is 1). The
// Flipsky Mini V6 MK5 and Sabertooth backends read them from the config cache
// each tick (configCacheReadFootMix(), #543, #571); a hoverboard ignores them.
struct FootMixSettings {
    bool reverseLeft;   // negate the left output
    bool reverseRight;  // negate the right output
    bool swap;          // exchange left and right, before either reverse
};

// One command per foot, each in -limit..+limit.
struct FootMix {
    int16_t left;
    int16_t right;
};

// The saturation bound a caller's limit is held to: never below zero, and
// never above SPEED_LIMIT_MAX, so a limit the caller got wrong still cannot
// lift a foot past the DriveTask speed cap.
inline int32_t footMixBound(int16_t speedLimitMax) {
    if (speedLimitMax < 0) {
        return 0;
    }
    return speedLimitMax > SPEED_LIMIT_MAX ? SPEED_LIMIT_MAX : speedLimitMax;
}

// -----------------------------------------------------------------------------
// footMix()
// The rule above. Summed in 32 bits, so no input pair can wrap before the
// saturation. `speedLimitMax` is the live drive.speedLimitMax, which the
// calling backend reads from the config cache each tick (configCacheReadFootMix()).
// It may be one tick newer than the limit the arbiter clamped speed and steer
// with, and footMixBound() holds it to SPEED_LIMIT_MAX either way.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
inline FootMix footMix(int16_t speed, int16_t steer, int16_t speedLimitMax,
                       const FootMixSettings& settings) {
    const int32_t bound = footMixBound(speedLimitMax);
    const auto saturate = [bound](int32_t foot) -> int16_t {
        if (foot > bound) {
            return (int16_t)bound;
        }
        if (foot < -bound) {
            return (int16_t)-bound;
        }
        return (int16_t)foot;
    };

    FootMix out = {saturate((int32_t)speed + steer), saturate((int32_t)speed - steer)};
    if (settings.swap) {
        const int16_t left = out.left;
        out.left = out.right;
        out.right = left;
    }
    if (settings.reverseLeft) {
        out.left = (int16_t)-out.left;
    }
    if (settings.reverseRight) {
        out.right = (int16_t)-out.right;
    }
    return out;
}
