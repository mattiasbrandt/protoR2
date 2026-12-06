// =============================================================================
// include/ledc_pwm.h
//
// LEDC PWM driver for servo and ESC control.
// Provides 50Hz RC PWM output for 6 channels:
//   - ARM1 (GPIO 23)  --  Utility arm servo #1 (Top/Left)
//   - ARM2 (GPIO 5)   --  Utility arm servo #2 (Bottom/Right)
//   - AUX1 (GPIO 19)  --  Spare servo output (also labelled ARM3)
//   - AUX2 (GPIO 18)  --  Spare servo output (also labelled ARM4)
//   - AUX3 (GPIO 32)  --  Spare servo output (also labelled ARM5)
//   - DOME (GPIO 25 on artoo-esp32, 48 on firebeetle2)  --  Dome rotation ESC.
//     A BRUSHED ESC, not a servo and not a brushless controller: the fitted part
//     is an ISDT ESC70, whose own specification is "540/550/775 Brushed motor"
//     (docs/spec-sheets/isdt-esc70-dome-esc.md). It is driven as standard RC PWM,
//     which is the only signal it accepts.
//
// ESP32 LEDC Configuration:
//   - Timer: 50Hz (20ms period), 16-bit resolution
//   - Frequency: Standard RC servo/ESC frequency
//   - Pulse range: 500-2500us (servos), 1000-2000us (ESC +/-500us from neutral)
//
// ARM1 and ARM2 are Output Addresses and a board legend, not Part names. The
// Droid Parts Catalog calls the two utility arms `utilUp` and `utilLo`
// (docs/droid-parts.yaml, "one of the two MG996R utility arm servos protoR2
// already drives"), and those are Parts: identity, not wiring. The two
// vocabularies are not a duplicate to be reconciled -- ADR 0041 and ADR 0050
// keep them apart deliberately, because which Part a wire moves is the
// builder's own droid's answer, not this header's. What joins them is the Part
// list on the Servo Output row addressed to a channel, and since #345 that list
// can only hold an id the compiled catalog vocabulary models
// (servoOutputPartIdIsValid). So: nothing here claims ARM1 drives `utilUp`, and
// nothing should -- a row records it once a builder says so.
//
// Pure-math helpers (pulseUsToDuty, clampPulseWidth) are inline so they can
// be exercised by native unit tests without pulling in ESP32 LEDC headers.
//
// Where the board can be wired for a Flipsky Mini V6 MK5 Foot Drive
// (PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC, firebeetle2 only), two more channels
// carry one R/C pulse per foot on the drive lane's pins (#543, #537):
//   - FOOT_LEFT  (PIN_DRIVE_TX, GPIO 20)  --  the left foot's ESC
//   - FOOT_RIGHT (PIN_DRIVE_RX, GPIO 21)  --  the right foot's ESC
// They are not servo channels and LEDC_CH_MAX does not count them: no servo
// address, mask, attach or release reaches them. Only the Flipsky Mini V6 MK5
// drive backend attaches them (ledcPwmAttachFoot()), and only when it is the
// Foot Drive bound at boot, so the hoverboard's UART and these pulses never
// share the pins.
//
// Thread safety: no internal locking  --  each channel has one writer, and the
// caller provides synchronization. ServoTask writes the servo channels;
// DomeRotationTask writes the DOME channel, through the Dome ESC backend
// (src/drivers/dome_rotation_backend_rc_pwm.cpp). The DOME channel's
// start-up pulse is written from setup(), before that task runs. DriveTask
// writes the two foot channels, through the Foot Drive backend.
// =============================================================================
#pragma once

#include <stdint.h>

#include "config.h"  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC -- whether the foot channels exist

// Firmware-only: ESP32 LEDC hardware constants.
//
// The native build's Arduino stub defines ARDUINO_ARCH_ESP32 for an unrelated
// reason (a ServoComponentType guard), so that macro alone does not mean "an
// ESP-IDF sysroot is present". Host translation units that only want the pulse
// width constants below must not be handed an ESP-IDF driver header.
#if defined(ARDUINO_ARCH_ESP32) && !defined(PA_NATIVE_TEST_STUBS)
#include <driver/ledc.h>
#endif

// -----------------------------------------------------------------------------
// LEDC Configuration
// -----------------------------------------------------------------------------
#define LEDC_FREQUENCY_HZ 50
#define LEDC_RESOLUTION_BITS 16
#define LEDC_DUTY_MAX ((1U << LEDC_RESOLUTION_BITS) - 1U)  // 65535 on classic ESP32

// PWM period at 50Hz = 20,000us
#define PWM_PERIOD_US 20000U

// Default pulse widths (microseconds)
#define SERVO_PULSE_MIN_US 500U
#define SERVO_PULSE_MAX_US 2500U
#define SERVO_PULSE_NEUTRAL_US 1500U

// ESC pulse range (+/-500us from neutral)
#define ESC_PULSE_MIN_US 1000U
#define ESC_PULSE_MAX_US 2000U
#define ESC_PULSE_NEUTRAL_US 1500U

// ESP32 LEDC hardware configuration (firmware only)
#ifdef ARDUINO_ARCH_ESP32
#define LEDC_MODE LEDC_LOW_SPEED_MODE
#define LEDC_RESOLUTION LEDC_TIMER_16_BIT
#define LEDC_TIMER LEDC_TIMER_0
#endif

// -----------------------------------------------------------------------------
// LEDC Channel assignments
// ARM1=0, ARM2=1, DOME=2, AUX1=3, AUX2=4, AUX3=5, and FOOT_LEFT=6,
// FOOT_RIGHT=7 where the board can carry a Flipsky Mini V6 MK5.
// Matches ESP32 LEDC channel numbers on timer 0, which every channel shares
// at 50 Hz.
//
// LEDC_CH_MAX is the end of the servo and Dome ESC channels, and every check
// that bounds a servo address or a servo mask stops there, on purpose: a foot
// channel is never a servo Output. LEDC_CH_COUNT is the end of every channel
// this driver writes, the foot channels included; it equals LEDC_CH_MAX on a
// board without them, so nothing about such a board's tables changes.
// -----------------------------------------------------------------------------
enum LedcChannel : uint8_t {
    LEDC_CH_ARM1 = 0,
    LEDC_CH_ARM2 = 1,
    LEDC_CH_DOME = 2,
    LEDC_CH_AUX1 = 3,
    LEDC_CH_AUX2 = 4,
    LEDC_CH_AUX3 = 5,
    LEDC_CH_MAX = 6,
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
    LEDC_CH_FOOT_LEFT = 6,
    LEDC_CH_FOOT_RIGHT = 7,
    LEDC_CH_COUNT = 8,
#else
    LEDC_CH_COUNT = 6,
#endif
};

// Channel configuration: GPIO pin, min/max pulse widths
struct ChannelConfig {
    uint8_t gpio;
    uint8_t channel;
    uint16_t minUs;
    uint16_t maxUs;
};

// -----------------------------------------------------------------------------
// pulseUsToDuty()  --  pure math, inline for native testability
// Convert pulse width in microseconds to LEDC duty cycle.
// Formula: duty = (pulseUs / 20000) * LEDC_DUTY_MAX
// Uses 64-bit intermediate to avoid overflow.
// Precision: +/-1 count at the configured resolution (~0.3us at 50Hz/16-bit).
// -----------------------------------------------------------------------------
inline uint32_t pulseUsToDuty(uint16_t pulseUs) {
    return (uint32_t)(((uint64_t)pulseUs * LEDC_DUTY_MAX) / PWM_PERIOD_US);
}

// -----------------------------------------------------------------------------
// clampPulseWidth()  --  pure math, inline for native testability
// Clamp pulse width to valid range for the given channel type.
//   - Servo channels (ARM1, ARM2, AUX1-3): 500-2500us
//   - ESC channels (DOME, and FOOT_LEFT / FOOT_RIGHT where they exist):
//     1000-2000us
// Returns SERVO_PULSE_NEUTRAL_US if channel index is out of range.
// -----------------------------------------------------------------------------
inline uint16_t clampPulseWidth(uint8_t channel, uint16_t pulseUs) {
    // Per-channel min/max table (mirrors kChannelConfig in ledc_pwm.cpp)
    static const uint16_t kMinUs[LEDC_CH_COUNT] = {
        SERVO_PULSE_MIN_US,  // ARM1
        SERVO_PULSE_MIN_US,  // ARM2
        ESC_PULSE_MIN_US,    // DOME
        SERVO_PULSE_MIN_US,  // AUX1
        SERVO_PULSE_MIN_US,  // AUX2
        SERVO_PULSE_MIN_US,  // AUX3
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
        ESC_PULSE_MIN_US,    // FOOT_LEFT
        ESC_PULSE_MIN_US,    // FOOT_RIGHT
#endif
    };
    static const uint16_t kMaxUs[LEDC_CH_COUNT] = {
        SERVO_PULSE_MAX_US,  // ARM1
        SERVO_PULSE_MAX_US,  // ARM2
        ESC_PULSE_MAX_US,    // DOME
        SERVO_PULSE_MAX_US,  // AUX1
        SERVO_PULSE_MAX_US,  // AUX2
        SERVO_PULSE_MAX_US,  // AUX3
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
        ESC_PULSE_MAX_US,    // FOOT_LEFT
        ESC_PULSE_MAX_US,    // FOOT_RIGHT
#endif
    };

    if (channel >= LEDC_CH_COUNT) {
        return SERVO_PULSE_NEUTRAL_US;
    }
    if (pulseUs < kMinUs[channel]) {
        return kMinUs[channel];
    }
    if (pulseUs > kMaxUs[channel]) {
        return kMaxUs[channel];
    }
    return pulseUs;
}

// -----------------------------------------------------------------------------
// Hardware-dependent functions  --  implemented in ledc_pwm.cpp (ESP32 only)
// -----------------------------------------------------------------------------

// Initialize LEDC timer and configure PWM channels.
// enabledMask: bitmask where bit N corresponds to LedcChannel N.
// A bit set to 1 includes the channel; 0 excludes it.
// Bit positions: 0=ARM1, 1=ARM2, 2=DOME, 3=AUX1, 4=AUX2, 5=AUX3.
// The timer is configured whatever the mask, so a channel left out can be
// attached later (ledcPwmAttach()); a mask of 0 configures no channel.
// Servo channels start with no pulse (limp); the DOME channel starts at neutral.
// Must be called once before using any PWM outputs.
// Returns true on success, false if LEDC setup fails.
bool ledcPwmInit(uint8_t enabledMask);

// Set pulse width for a specific channel in microseconds.
// Pulse width is automatically clamped to safe range for the channel type.
// Takes a foot channel too, once ledcPwmAttachFoot() has configured it.
// Returns true on success, false if channel invalid or LEDC write fails.
bool ledcPwmSetPulseWidth(uint8_t channel, uint16_t pulseUs);

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
// Configure one foot channel on its drive lane pin with `pulseUs` already on
// it, so the line goes from idle straight to a pulse the ESC reads as neutral
// and never carries a moment of 0 % duty, which an R/C ESC reads as a lost
// receiver rather than a stop. A foot channel is never released afterwards:
// its stop is that neutral pulse, held. Called once by the Flipsky Mini V6 MK5
// drive backend's begin(), on DriveTask, after ledcPwmInit() configured the
// timer in setup(); like ledcPwmAttach() it allocates nothing there. Returns
// false with a log if the channel is not a foot channel, if ledcPwmInit() has
// not completed (ledcPwmReady()), or if LEDC refuses.
bool ledcPwmAttachFoot(uint8_t channel, uint16_t pulseUs);

// Whether ledcPwmInit() ran to the end and the shared timer is configured.
// Set once in setup(), before any task exists, and never cleared, so DriveTask
// reads it without a lock. A foot attach refuses without it: a channel bound
// to a timer that never ran would put no pulse on the pin, with nothing logged.
bool ledcPwmReady();
#endif

// Take the pulse off a channel (ADR 0043, #364): duty 0, so the pin sits low
// for the whole period and the servo sees no pulse at all -- it goes limp
// where it is. The channel stays configured, so the next
// ledcPwmSetPulseWidth() puts a pulse back. Returns false silently if the
// channel is not in the configured mask, false with a log if the LEDC write
// fails.
//
// This is what a halt does to a servo output: ServoTask releases every enabled
// one on the estop and Sleep Mode edge and commands no position at all, because
// a held drive grinds a fought part and driving many outputs at once is the
// documented brownout. The dome ESC is the deliberate exception and is not
// released: a released RC line carries no pulse, which an RC ESC reads as a
// lost receiver rather than a stop, so the Dome ESC backend's stop is its
// CONFIGURED neutral instead (include/dome_rotation_backend.h,
// DomeRotationStop; for the ESC70, docs/spec-sheets/isdt-esc70-dome-esc.md,
// "What the ESC watches, and what it says").
bool ledcPwmRelease(uint8_t channel);

// Attach one servo channel left out at init, with no pulse on it (duty 0), so
// the next ledcPwmSetPulseWidth() drives it: a Find by Moving run taking a free
// Output (include/servo_run.h, #411). Safe on ServoTask's Core 1 loop once
// ledcPwmInit() has run: the timer's init created the driver's context, so
// ledc_channel_config() allocates nothing here and takes only its own brief
// locks (read in both IDF pools, esp_driver_ledc/src/ledc.c). Never the DOME
// channel, which init owns. True when the channel is configured, already or
// now; false with a log if LEDC refuses.
bool ledcPwmAttach(uint8_t channel);

// Get the GPIO pin associated with a channel. Returns 0 if channel invalid.
uint8_t getChannelGpio(uint8_t channel);
