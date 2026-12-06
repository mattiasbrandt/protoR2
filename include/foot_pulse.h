// =============================================================================
// include/foot_pulse.h
//
// One foot's command as an R/C servo pulse (#543): the Foot Mixer's output
// (include/foot_mixer.h), -1000..1000 per foot, onto the pulse a Flipsky Mini
// V6 MK5 decodes on its PPM input. Pure logic, header-only: no hardware, no
// FreeRTOS, no heap, so the drive backend may call it on the Core 1 real-time
// path every tick, and the native build can prove it without the backend that
// calls it (which only firebeetle2 compiles).
//
// THE NUMBERS are the ESC's own PPM defaults (docs/spec-sheets/
// flipsky-vesc-foot-drive.md, "R/C PPM": pulse start / centre / end 1.0 /
// 1.5 / 2.0 ms), so an ESC calibrated in VESC Tool to those three reads them
// as written:
//   - 1500 us is neutral: a zero command, a zero frame, the estop, and the
//     pulse the backend starts with;
//   - 1000 us and 2000 us are full reverse and full forward, one foot's
//     -1000 and +1000.
// In between the pulse is linear in the command: 500 us of travel for 1000
// of command, so pulse = 1500 + command / 2. The ESC's PPM control type is
// duty (#532), so the pulse's share of its half-range is the duty: 600 of
// 1000, 1800 us, is 60 % duty forward.
//
// The cap is never this file's: the arbiter has clamped speed and steer to
// speedLimitMax and the Foot Mixer has held each foot to it, so at the default
// SPEED_LIMIT_MAX of 600 no pulse leaves 1200..1800 us. The clamp below only
// keeps an out-of-range command from becoming a pulse outside the ESC's range.
// =============================================================================
#pragma once

#include <stdint.h>

// The neutral pulse, and the travel either side of it, in microseconds.
constexpr uint16_t FOOT_PULSE_NEUTRAL_US = 1500;
constexpr uint16_t FOOT_PULSE_HALF_RANGE_US = 500;
// The full-scale foot command the half-range maps from (include/foot_mixer.h).
constexpr int16_t FOOT_PULSE_COMMAND_FULL_SCALE = 1000;

// -----------------------------------------------------------------------------
// footCommandToPulseUs()
// One foot's command, -1000..1000, as a pulse width in 1000..2000 us. A command
// outside that range is held to it first. Truncates toward zero, so +n and -n
// land the same distance either side of neutral.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
inline uint16_t footCommandToPulseUs(int16_t command) {
    int32_t held = command;
    if (held > FOOT_PULSE_COMMAND_FULL_SCALE) {
        held = FOOT_PULSE_COMMAND_FULL_SCALE;
    } else if (held < -FOOT_PULSE_COMMAND_FULL_SCALE) {
        held = -FOOT_PULSE_COMMAND_FULL_SCALE;
    }
    return (uint16_t)(FOOT_PULSE_NEUTRAL_US +
                      held * FOOT_PULSE_HALF_RANGE_US / FOOT_PULSE_COMMAND_FULL_SCALE);
}
