// =============================================================================
// src/drivers/ledc_pwm.cpp
//
// LEDC PWM driver implementation for servo and ESC control.
// Configures ESP32 LEDC timer 0 at 50Hz/16-bit and drives 6 channels:
//   ARM1, ARM2 (servos), DOME (ESC), AUX1-3 (spare servos),
// and two more, FOOT_LEFT and FOOT_RIGHT, where the board can carry a Flipsky
// Mini V6 MK5 Foot Drive (include/ledc_pwm.h).
//
// Pure-math helpers (pulseUsToDuty, clampPulseWidth) are inline in ledc_pwm.h
// so native unit tests can exercise them without pulling in ESP32 LEDC headers.
// =============================================================================

#include "ledc_pwm.h"

#include <Arduino.h>
#include <driver/ledc.h>
#include <esp_log.h>

#include "config.h"

static const char* TAG = "ledc_pwm";

// Bit mask of configured LEDC channels (1 = configured, 0 = skipped).
// Set at init time; channels outside this mask fail silently (return false, no log).
static uint8_t s_configuredMask = 0;

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
// The foot channels this boot has attached, kept apart from s_configuredMask
// on purpose: DriveTask attaches a foot while ServoTask may attach a servo
// channel for a Find by Moving run (ledcPwmAttach()), and two tasks each
// read-modify-writing one byte could drop the other's bit. Each mask has one
// writer. Written once per foot, before DriveTask's first send.
static uint8_t s_footConfiguredMask = 0;

// ledcPwmInit() completed: the timer the foot channels share is running. Only
// the foot attach asks (ledcPwmReady()); written once in setup().
static bool s_ready = false;
#endif

// Whether a write may go to `channel`: a servo or dome channel in the init
// mask, or a foot channel its backend has attached.
static bool channelConfigured(uint8_t channel) {
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
    if (channel == LEDC_CH_FOOT_LEFT || channel == LEDC_CH_FOOT_RIGHT) {
        return (s_footConfiguredMask & (1 << channel)) != 0;
    }
#endif
    return (s_configuredMask & (1 << channel)) != 0;
}

// ESP32 LEDC peripheral constants  --  kept here, not in the header, so the
// header stays free of ESP32-specific types and is includable on native.
#define PA_LEDC_TIMER LEDC_TIMER_0
#define PA_LEDC_MODE LEDC_LOW_SPEED_MODE
#define PA_LEDC_RESOLUTION LEDC_RESOLUTION  // 16-bit on classic ESP32 (Artoo PCB target)

// GPIO pin for each channel  --  indexed by LedcChannel enum value (0-5, and
// 6-7 where the foot channels exist).
static const uint8_t kChannelGpio[LEDC_CH_COUNT] = {
    PIN_ARM1_SERVO,  // LEDC_CH_ARM1 = 0
    PIN_ARM2_SERVO,  // LEDC_CH_ARM2 = 1
    PIN_DOME_ESC,    // LEDC_CH_DOME = 2
    PIN_ARM3_SERVO,  // LEDC_CH_AUX1 = 3
    PIN_ARM4_SERVO,  // LEDC_CH_AUX2 = 4
    PIN_ARM5_SERVO,  // LEDC_CH_AUX3 = 5
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
    // The drive lane's two pins: free whenever the hoverboard is not the Foot
    // Drive bound at boot, because then nothing opens the drive UART on them.
    PIN_DRIVE_TX,    // LEDC_CH_FOOT_LEFT = 6
    PIN_DRIVE_RX,    // LEDC_CH_FOOT_RIGHT = 7
#endif
};

// -----------------------------------------------------------------------------
// getChannelGpio()
// Returns the GPIO pin for a channel, or 0 if the index is out of range.
// -----------------------------------------------------------------------------
uint8_t getChannelGpio(uint8_t channel) {
    if (channel >= LEDC_CH_MAX) {
        return 0;
    }
    return kChannelGpio[channel];
}

// -----------------------------------------------------------------------------
// ledcPwmInit()
// Configure LEDC timer 0 at 50Hz/16-bit and attach channels.
// enabledMask: bitmask where bit N = 1 includes LedcChannel N, 0 excludes it.
// Channels outside the mask are left unconfigured; PWM writes to them fail silently.
// Returns false and logs on any LEDC API error (timer config only; skipped
// channels do not fail init).
// Stores the mask in s_configuredMask for use by write functions.
// Returns true if timer config succeeds, even if enabledMask is 0 (no channels):
// the timer comes up regardless, so a channel left out can be attached later
// for a Find by Moving run (ledcPwmAttach(), #411).
//
// A configured SERVO channel starts with no pulse at all (duty 0): the servo is
// limp wherever it was left, and nothing moves at power-up until ServoTask
// drives it. What an Output does at power-up is its boot behaviour's to say
// (ADR 0052), and every Output is limp by default. A neutral pulse here used to
// move every servo on the droid to 1500 us at once on every power-up, which is
// both the move limp exists to prevent and the many-at-once shape the Cadence
// Floor exists to hold apart. The DOME channel is the exception and starts at
// neutral, because it carries an RC ESC, not a servo: a line with no pulse reads
// as a lost receiver to an RC ESC (include/ledc_pwm.h, ledcPwmRelease()), and
// domeRotationTaskInit() then holds it at its configured neutral.
// -----------------------------------------------------------------------------
bool ledcPwmInit(uint8_t enabledMask) {
    s_configuredMask = enabledMask;

    ledc_timer_config_t timerConfig = {};
    timerConfig.speed_mode = PA_LEDC_MODE;
    timerConfig.duty_resolution = PA_LEDC_RESOLUTION;
    timerConfig.timer_num = PA_LEDC_TIMER;
    timerConfig.freq_hz = LEDC_FREQUENCY_HZ;
    timerConfig.clk_cfg = LEDC_AUTO_CLK;

    esp_err_t err = ledc_timer_config(&timerConfig);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Timer config failed: %d", err);
        return false;
    }

    uint8_t configuredCount = 0;
    for (int i = 0; i < LEDC_CH_MAX; i++) {
        if (!(enabledMask & (1 << i))) {
            continue;
        }

        ledc_channel_config_t channelConfig = {};
        channelConfig.gpio_num = kChannelGpio[i];
        channelConfig.speed_mode = PA_LEDC_MODE;
        channelConfig.channel = (ledc_channel_t)i;
        channelConfig.intr_type = LEDC_INTR_DISABLE;
        channelConfig.timer_sel = PA_LEDC_TIMER;
        channelConfig.duty = (i == LEDC_CH_DOME) ? pulseUsToDuty(ESC_PULSE_NEUTRAL_US) : 0;
        channelConfig.hpoint = 0;

        err = ledc_channel_config(&channelConfig);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Channel %d config failed: %d", i, err);
            return false;
        }
        configuredCount++;
    }

    ESP_LOGI(TAG, "LEDC PWM initialized: %d channels @ %dHz", (int)configuredCount,
             LEDC_FREQUENCY_HZ);
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
    s_ready = true;
#endif
    return true;
}

// -----------------------------------------------------------------------------
// ledcPwmAttach()
// One servo channel configured after init, limp (duty 0): see include/ledc_pwm.h.
// -----------------------------------------------------------------------------
bool ledcPwmAttach(uint8_t channel) {
    if (channel >= LEDC_CH_MAX || channel == LEDC_CH_DOME) {
        return false;
    }
    if (s_configuredMask & (1 << channel)) {
        return true;
    }

    ledc_channel_config_t channelConfig = {};
    channelConfig.gpio_num = kChannelGpio[channel];
    channelConfig.speed_mode = PA_LEDC_MODE;
    channelConfig.channel = (ledc_channel_t)channel;
    channelConfig.intr_type = LEDC_INTR_DISABLE;
    channelConfig.timer_sel = PA_LEDC_TIMER;
    channelConfig.duty = 0;
    channelConfig.hpoint = 0;

    const esp_err_t err = ledc_channel_config(&channelConfig);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Channel %d attach failed: %d", channel, err);
        return false;
    }
    s_configuredMask = (uint8_t)(s_configuredMask | (1 << channel));
    return true;
}

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
// -----------------------------------------------------------------------------
// ledcPwmAttachFoot()
// One foot channel configured with its first pulse already on it: see
// include/ledc_pwm.h.
// -----------------------------------------------------------------------------
bool ledcPwmAttachFoot(uint8_t channel, uint16_t pulseUs) {
    if (channel != LEDC_CH_FOOT_LEFT && channel != LEDC_CH_FOOT_RIGHT) {
        ESP_LOGE(TAG, "Channel %d is not a foot channel", channel);
        return false;
    }
    if (!s_ready) {
        ESP_LOGE(TAG, "Foot channel %d not attached: LEDC init did not complete", channel);
        return false;
    }

    ledc_channel_config_t channelConfig = {};
    channelConfig.gpio_num = kChannelGpio[channel];
    channelConfig.speed_mode = PA_LEDC_MODE;
    channelConfig.channel = (ledc_channel_t)channel;
    channelConfig.intr_type = LEDC_INTR_DISABLE;
    channelConfig.timer_sel = PA_LEDC_TIMER;
    channelConfig.duty = pulseUsToDuty(clampPulseWidth(channel, pulseUs));
    channelConfig.hpoint = 0;

    const esp_err_t err = ledc_channel_config(&channelConfig);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Foot channel %d attach failed: %d", channel, err);
        return false;
    }
    s_footConfiguredMask = (uint8_t)(s_footConfiguredMask | (1 << channel));
    return true;
}

bool ledcPwmReady() {
    return s_ready;
}

#endif  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC

// -----------------------------------------------------------------------------
// ledcPwmSetPulseWidth()
// Set pulse width for a specific channel in microseconds.
// Clamps to channel-appropriate range before writing to hardware.
// Returns false silently (no log) if channel is not in the configured mask.
// Returns false with error log if LEDC write fails.
// -----------------------------------------------------------------------------
bool ledcPwmSetPulseWidth(uint8_t channel, uint16_t pulseUs) {
    if (channel >= LEDC_CH_COUNT) {
        return false;
    }

    if (!channelConfigured(channel)) {
        return false;
    }

    uint32_t duty = pulseUsToDuty(clampPulseWidth(channel, pulseUs));

    esp_err_t err = ledc_set_duty(PA_LEDC_MODE, (ledc_channel_t)channel, duty);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Set duty failed for channel %d: %d", channel, err);
        return false;
    }

    err = ledc_update_duty(PA_LEDC_MODE, (ledc_channel_t)channel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Update duty failed for channel %d: %d", channel, err);
        return false;
    }

    return true;
}

// -----------------------------------------------------------------------------
// ledcPwmRelease()
// Duty 0 and nothing else: no clamp, because there is no width to clamp, and
// no neutral, because a release commands no position (ADR 0043). Same mask
// rule as the write above.
// -----------------------------------------------------------------------------
bool ledcPwmRelease(uint8_t channel) {
    if (channel >= LEDC_CH_MAX) {
        return false;
    }

    if (!(s_configuredMask & (1 << channel))) {
        return false;
    }

    esp_err_t err = ledc_set_duty(PA_LEDC_MODE, (ledc_channel_t)channel, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Release failed for channel %d: %d", channel, err);
        return false;
    }

    err = ledc_update_duty(PA_LEDC_MODE, (ledc_channel_t)channel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Release update failed for channel %d: %d", channel, err);
        return false;
    }

    return true;
}
