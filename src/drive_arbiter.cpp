// =============================================================================
// src/drive_arbiter.cpp
//
// Drive Output Arbiter  --  implementation.
// Owns all drive command state (speed, steer, source, timestamp).
// =============================================================================

#include "drive_arbiter.h"
#include "drive_arbiter_test_hooks.h"  // driveArbiterReset(), defined below for tests only

#include <Arduino.h>

#ifdef ARDUINO
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#endif

#include "failsafe_gate.h"
#include "logging.h"
#include "robot_state.h"

static const char* TAG = "DriveArbiter";

// =============================================================================
// Private module state
// =============================================================================

// Spinlock for arbiter state (shared with robotState)
static portMUX_TYPE* g_arbiterMux = nullptr;

struct ArbiterState {
    // Most recent command from each source
    int16_t rcSpeed;          // RC: speed
    int16_t rcSteer;          // RC: steer
    uint32_t rcTimestampMs;   // RC: timestamp of last command
    bool rcStop;              // RC: last command was a commanded stop

    int16_t webSpeed;         // WEB: speed
    int16_t webSteer;         // WEB: steer
    uint32_t webTimestampMs;  // WEB: timestamp of last command
    bool webStop;             // WEB: last command was a commanded stop

};

static ArbiterState g_arbiter = {
    .rcSpeed = 0,
    .rcSteer = 0,
    .rcTimestampMs = 0,
    .rcStop = false,
    .webSpeed = 0,
    .webSteer = 0,
    .webTimestampMs = 0,
    .webStop = false,
};

// =============================================================================
// Public API
// =============================================================================

void driveArbiterInit(void* mux_ptr) {
    g_arbiterMux = (portMUX_TYPE*)mux_ptr;
}

void driveArbiterReset() {
    if (g_arbiterMux == nullptr) {
        return;
    }

    taskENTER_CRITICAL(g_arbiterMux);
    g_arbiter.rcSpeed = 0;
    g_arbiter.rcSteer = 0;
    g_arbiter.rcTimestampMs = 0;
    g_arbiter.rcStop = false;
    g_arbiter.webSpeed = 0;
    g_arbiter.webSteer = 0;
    g_arbiter.webTimestampMs = 0;
    g_arbiter.webStop = false;
    taskEXIT_CRITICAL(g_arbiterMux);
}

// The stop mark is stored with the command and replaced by the next one, never
// consumed in resolve(): resolve() stays a pure read (#625).
static void submitCommand(DriveSource src,
                          int16_t speed,
                          int16_t steer,
                          bool stop,
                          uint32_t timestampMs) {
    if (g_arbiterMux == nullptr) {
        PA_LOG_ERROR(TAG, "driveArbiterSubmit called before init");
        return;
    }

    bool freshWebCommand = false;

    taskENTER_CRITICAL(g_arbiterMux);

    if (src == DriveSource::RC) {
        g_arbiter.rcSpeed = speed;
        g_arbiter.rcSteer = steer;
        g_arbiter.rcTimestampMs = timestampMs;
        g_arbiter.rcStop = stop;
    } else if (src == DriveSource::WEB_API) {
        g_arbiter.webSpeed = speed;
        g_arbiter.webSteer = steer;
        g_arbiter.webTimestampMs = timestampMs;
        g_arbiter.webStop = stop;
        freshWebCommand = true;
    }

    taskEXIT_CRITICAL(g_arbiterMux);

    if (freshWebCommand) {
        failsafeClear(FailsafeLayer::WEB_TIMEOUT);
    }
}

void driveArbiterSubmit(DriveSource src,
                        int16_t speed,
                        int16_t steer,
                        uint32_t timestampMs) {
    submitCommand(src, speed, steer, false, timestampMs);
}

void driveArbiterSubmitStop(DriveSource src, uint32_t timestampMs) {
    submitCommand(src, 0, 0, true, timestampMs);
}

DriveOutput driveArbiterResolve(const DriveArbiterConfig& cfg,
                                uint32_t nowMs) {
    if (g_arbiterMux == nullptr) {
        PA_LOG_ERROR(TAG, "driveArbiterResolve called before init");
        return DriveOutput{
            .speed = 0,
            .steer = 0,
            .failsafeActive = true,
            .webTimedOut = false,
            .rcTimedOut = false,
            .stopNow = true,
            .activeSource = DriveSource::RC,
            .activeTimestampMs = 0,
        };
    }

    int16_t outputSpeed = 0;
    int16_t outputSteer = 0;
    DriveSource activeSource = DriveSource::RC;
    uint32_t activeTimestampMs = 0;
    bool webTimedOut = false;
    bool rcTimedOut = false;
    bool stopNow = false;

    taskENTER_CRITICAL(g_arbiterMux);

    // Determine which source provides output.
    // RC and web are valid only if timestamp is non-zero AND within timeout window.
    bool rcValid = (g_arbiter.rcTimestampMs != 0);
    bool webValid = (g_arbiter.webTimestampMs != 0);

    // Check if RC command has timed out
    if (rcValid) {
        uint32_t rcAge = (uint32_t)(nowMs - g_arbiter.rcTimestampMs);
        if (rcAge > cfg.rcDriveTimeoutMs) {
            rcTimedOut = true;
            rcValid = false;  // Stale RC is not valid for arbitration
        }
    }

    // Check if web command has timed out
    if (webValid) {
        uint32_t webAge = (uint32_t)(nowMs - g_arbiter.webTimestampMs);
        if (webAge > cfg.webDriveTimeoutMs) {
            webValid = false;  // Stale web is not valid for arbitration

            // The web timeout is a dead-man hold, and it counts only while the
            // browser sent the LAST drive command (docs/failsafe.md, Layer 3).
            // Any newer command ends it, the radio's included: without this a
            // single expired browser command held the feet, radio and all,
            // until the browser drove again (#394). The raw RC timestamp is
            // used, not rcValid: a radio that took over and then went quiet
            // still ended the browser's claim, and its own silence is Layer 2's
            // to handle. Same wrap-safe comparison and the same tie rule
            // (radio wins) as the arbitration below.
            bool rcIsNewer = (g_arbiter.rcTimestampMs != 0) &&
                             (int32_t)(g_arbiter.rcTimestampMs - g_arbiter.webTimestampMs) >= 0;
            webTimedOut = !rcIsNewer;
        }
    }

    // Arbitration logic: most recent valid (non-timed-out) source wins
    if (rcValid && (!webValid || (int32_t)(g_arbiter.rcTimestampMs - g_arbiter.webTimestampMs) >= 0)) {
        // RC wins: either it's the only valid source, or web is also invalid, or RC is more recent
        activeSource = DriveSource::RC;
        outputSpeed = g_arbiter.rcSpeed;
        outputSteer = g_arbiter.rcSteer;
        activeTimestampMs = g_arbiter.rcTimestampMs;
        stopNow = g_arbiter.rcStop;
    } else if (webValid) {
        // Web wins: it's valid and (RC is not valid or RC is older)
        activeSource = DriveSource::WEB_API;
        outputSpeed = g_arbiter.webSpeed;
        outputSteer = g_arbiter.webSteer;
        activeTimestampMs = g_arbiter.webTimestampMs;
        stopNow = g_arbiter.webStop;
    } else {
        // No valid source: zero output, and at once. This is also the boot
        // state, before any command. The failsafe flag can be false here (a
        // stale radio command is not a failsafe by itself), so the stop carries
        // its own mark (#625).
        activeSource = DriveSource::RC;
        outputSpeed = 0;
        outputSteer = 0;
        activeTimestampMs = 0;
        stopNow = true;
    }

    taskEXIT_CRITICAL(g_arbiterMux);

    // Clamp output to speed limit
    if (outputSpeed > cfg.speedLimitMax) {
        outputSpeed = cfg.speedLimitMax;
    } else if (outputSpeed < -cfg.speedLimitMax) {
        outputSpeed = (int16_t)(-cfg.speedLimitMax);
    }
    if (outputSteer > cfg.speedLimitMax) {
        outputSteer = cfg.speedLimitMax;
    } else if (outputSteer < -cfg.speedLimitMax) {
        outputSteer = (int16_t)(-cfg.speedLimitMax);
    }

    // Check if any failsafe is active and zero output if so.
    // Note: rcTimedOut is diagnostics only; web timeout still triggers failsafe.
    // webTimedOut is asserted directly as well as through the gate, so the hold
    // takes effect on the tick it expires, before DriveTask syncs the gate.
    bool failsafeActive = failsafeIsActive() || webTimedOut;
    if (failsafeActive) {
        outputSpeed = 0;
        outputSteer = 0;
    }

    return DriveOutput{
        .speed = outputSpeed,
        .steer = outputSteer,
        .failsafeActive = failsafeActive,
        .webTimedOut = webTimedOut,
        .rcTimedOut = rcTimedOut,
        .stopNow = stopNow,
        .activeSource = activeSource,
        .activeTimestampMs = activeTimestampMs,
    };
}
