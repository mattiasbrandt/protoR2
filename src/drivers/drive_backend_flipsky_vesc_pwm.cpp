// =============================================================================
// src/drivers/drive_backend_flipsky_vesc_pwm.cpp
//
// The Flipsky Mini V6 MK5 Foot Drive backend over R/C PWM (#543): the seam in
// include/drive_backend.h wired to two ESCs, one per foot, each fed one R/C
// pulse on a drive lane pin through LEDC (include/ledc_pwm.h, the foot
// channels).
//
// This translation unit is the only place in the drive path that knows the
// feet are two pulses. DriveTask above it decides what to send and when; the
// cap, the failsafe zeroing, the latching estop and the 50 Hz zero frames are
// settled before it calls in here. What it adds below the seam is the Foot
// Mixer (include/foot_mixer.h) and the pulse (include/foot_pulse.h), both pure.
//
// The whole file is gated: every env compiles all of src/, and an image
// without the Board Capability Gate links none of this.
// =============================================================================

#include "drive_backend.h"

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC

#include "component_registry.h"
#include "config_cache.h"  // configCacheReadFootMix() -- the Foot Mixer Settings, every tick
#include "foot_mixer.h"
#include "foot_pulse.h"
#include "ledc_pwm.h"
#include "logging.h"

#ifdef ARDUINO_ARCH_ESP32
#include <HardwareSerial.h>
#endif

// The profile must describe this unit, or the row would say one thing and the
// wire do another: an R/C pulse, no serial and nothing read back.
static_assert(component_registry_detail::idEquals(kFlipskyVescPwmDriveProfile.protocol, "rc_pwm"),
              "the Flipsky Mini V6 MK5 row does not speak rc_pwm: it is not this backend's");
static_assert(kFlipskyVescPwmDriveProfile.baud == 0,
              "the R/C PWM backend opens no UART, so its profile carries no baud");
static_assert(!kFlipskyVescPwmDriveProfile.reportsFeedback,
              "an R/C pulse carries nothing back, so the row cannot declare feedback");
// The pulse the mapper can produce is the range the foot channels clamp to: a
// drift between the two would clip full forward or reverse silently.
static_assert(FOOT_PULSE_NEUTRAL_US - FOOT_PULSE_HALF_RANGE_US == ESC_PULSE_MIN_US &&
                  FOOT_PULSE_NEUTRAL_US + FOOT_PULSE_HALF_RANGE_US == ESC_PULSE_MAX_US,
              "foot_pulse.h's 1000..2000 us is not the foot channels' clamp range");

// A pulse never reads anything back.
static DriveCurrentReport flipskyVescPwmCurrentReport() {
    return DriveCurrentReport::NotReported;
}

#ifdef ARDUINO_ARCH_ESP32
static const char* TAG = "FootPwm";

// begin() leaves the drive UART closed: the lane's two pins are the pulses'.
// Each foot channel is attached with the neutral pulse already on it, so the
// first thing either ESC sees is a stop. LEDC's timer was configured in
// setup() (servoTaskInit()), before DriveTask existed. A failed attach is
// logged here, once; send() then writes to that foot are refused by
// ledcPwmSetPulseWidth() without a log, and that ESC sees no pulse at all,
// which it reads as a lost signal and does not drive.
static uint32_t flipskyVescPwmBegin(HardwareSerial& /*uart*/) {
    if (!ledcPwmAttachFoot(LEDC_CH_FOOT_LEFT, FOOT_PULSE_NEUTRAL_US)) {
        PA_LOG_ERROR(TAG, "left foot pulse (GPIO %d) not attached - that foot will not drive",
                     PIN_DRIVE_TX);
    }
    if (!ledcPwmAttachFoot(LEDC_CH_FOOT_RIGHT, FOOT_PULSE_NEUTRAL_US)) {
        PA_LOG_ERROR(TAG, "right foot pulse (GPIO %d) not attached - that foot will not drive",
                     PIN_DRIVE_RX);
    }
    return 0;  // the UART stays closed
}

// One pulse per foot, every tick, a zero frame included: (0, 0) mixes to
// (0, 0) in every setting combination and leaves as the 1500 us neutral. The
// three Foot Mixer Settings and the live speedLimitMax are read here each
// tick, which is what makes them Immediate (#541). That limit may be one tick
// newer than the one the arbiter clamped speed and steer with (a change landing
// between the two reads), and footMix() never lets it exceed SPEED_LIMIT_MAX.
static void flipskyVescPwmSend(HardwareSerial& /*uart*/, int16_t speed, int16_t steer) {
    FootMixSettings settings = {};
    int16_t speedLimitMax = 0;
    configCacheReadFootMix(&settings, &speedLimitMax);
    const FootMix feet = footMix(speed, steer, speedLimitMax, settings);
    ledcPwmSetPulseWidth(LEDC_CH_FOOT_LEFT, footCommandToPulseUs(feet.left));
    ledcPwmSetPulseWidth(LEDC_CH_FOOT_RIGHT, footCommandToPulseUs(feet.right));
}

// The profile declares no feedback, so DriveTask never calls this; it is
// here because a row's pointers are never null.
static bool flipskyVescPwmPollFeedback(HardwareSerial& /*uart*/, DriveFeedback* /*out*/) {
    return false;
}
#endif  // ARDUINO_ARCH_ESP32

const DriveBackend kFlipskyVescPwmDriveBackend = {
    .profile = &kFlipskyVescPwmDriveProfile,
    .currentReport = flipskyVescPwmCurrentReport,
    .linkWord = nullptr,  // R/C pulse has no link to report on
    .feetHeld = nullptr,  // the pulse carries what it is given
#ifdef ARDUINO_ARCH_ESP32
    .begin = flipskyVescPwmBegin,
    .send = flipskyVescPwmSend,
    .pollFeedback = flipskyVescPwmPollFeedback,
#endif
};

#endif  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
