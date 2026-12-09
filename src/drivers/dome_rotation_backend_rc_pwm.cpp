// =============================================================================
// src/drivers/dome_rotation_backend_rc_pwm.cpp
//
// The Dome ESC backend: the seam in include/dome_rotation_backend.h wired to
// one RC pulse on the dome's LEDC channel. The seam's dispatch
// (src/drivers/dome_rotation_backend.cpp) calls it whenever the bound row is
// not the SyRen 10 sharing the Sabertooth's wire: the ISDT ESC70's, and the
// SyRen 10's on the dome pin, in R/C mode (#607).
//
// This translation unit is the only place in the Dome Rotation path that knows
// the dome is turned by a pulse. The Dome Rotation task above it decides what
// to send and when; the estop, Sleep Mode, the silence stop and the 30 s cap
// are settled before it calls in here.
// =============================================================================

#include "dome_rotation_backend.h"

#include <Arduino.h>

#include "dome_math.h"  // domeSpeedToPulseUs(), domePulseToShare()
#include "ledc_pwm.h"

// The ISDT ESC70's row, the one this unit was written for, must describe it, or the
// profile would say one thing and the wire do another. What this file does: a
// stop is the neutral pulse on a line it never releases, every output is a
// pulse it reports, and the signal is the RC pulse the registry row calls
// rc_pwm.
static_assert(kDomeRotationBackend.stop == DomeRotationStop::NeutralPulseHeld,
              "the RC pulse backend's stop is a held neutral pulse");
static_assert(kDomeRotationBackend.reportsPulse,
              "the RC pulse backend reports the pulse it writes");
static_assert(component_registry_detail::idEquals(kDomeRotationBackend.protocol, "rc_pwm"),
              "the ISDT ESC70's Dome Rotation row does not speak rc_pwm: it is not this backend's");
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// The SyRen 10 on the dome pin runs this backend too (#607), so its row must
// describe the same wire, and the start-up hold below - the ESC70's, which this
// function waits out for whichever row is bound - must be the one its row says.
static_assert(kSyren10DomePinBackend.stop == DomeRotationStop::NeutralPulseHeld &&
                  kSyren10DomePinBackend.reportsPulse &&
                  kSyren10DomePinBackend.shareMapping == DomeShareMapping::EscPulse &&
                  component_registry_detail::idEquals(kSyren10DomePinBackend.protocol, "rc_pwm"),
              "the SyRen 10's dome-pin row does not describe the RC pulse backend");
static_assert(kSyren10DomePinBackend.startupNeutralMs == kDomeRotationBackend.startupNeutralMs,
              "domeRcPwmStart() holds the ESC70's start-up time for every row on this backend");
#endif

void domeRcPwmStart(const DomeConfig& cfg) {
    ledcPwmSetPulseWidth(LEDC_CH_DOME, cfg.dome_neutral_us);
    delay(kDomeRotationBackend.startupNeutralMs);
}

DomeRotationOutput domeRcPwmWrite(const DomeConfig& cfg, float speed, uint8_t speedLimitPct) {
    // Smallest turn is the Dome ESC's: where its dead band ends, in us. The
    // share reported back is measured from that edge, so the Dome Bearing
    // above the seam counts nothing a pulse inside it does not turn.
    const uint16_t pulseUs =
        domeSpeedToPulseUs(speed, cfg.dome_neutral_us, cfg.dome_min_pulse_us,
                           cfg.dome_max_pulse_us, speedLimitPct, cfg.dome_smallest_turn_us);
    ledcPwmSetPulseWidth(LEDC_CH_DOME, pulseUs);
    return {domePulseToShare(pulseUs, cfg.dome_neutral_us, cfg.dome_min_pulse_us,
                             cfg.dome_max_pulse_us, cfg.dome_smallest_turn_us),
            pulseUs};
}

DomeRotationOutput domeRcPwmStop(const DomeConfig& cfg) {
    ledcPwmSetPulseWidth(LEDC_CH_DOME, cfg.dome_neutral_us);
    return {0.0f, cfg.dome_neutral_us};
}
