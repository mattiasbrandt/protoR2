// =============================================================================
// src/tasks/drive.cpp
//
// DriveTask  --  feeds the Foot Drive backend one frame every tick at 50 Hz.
// Owns the drive lane this Board Variant declares (UART_PORT_DRIVE on
// PIN_DRIVE_TX / PIN_DRIVE_RX); what is spoken over it is the backend's, not
// this task's -- include/drive_backend.h. Which backend that is was bound in
// setup() from the Foot Drive Component Member (include/drive_foot_member.h).
// Runs on Core 1 (real-time).
//
// Safety layers implemented here:
//   Layer 3: Web API drive timeout (DriveArbiter detects; FailsafeGate owns the state)
//   Layer 4: TWDT feed (esp_task_wdt_reset every loop)
//
// SAFETY: SPEED_LIMIT_MAX cap applied unconditionally before every frame.
// SAFETY: Zero frames sent when any failsafe is active (never silent), at once:
//         Smooth Drive's ramps never ease a safety stop (include/drive_shaper.h).
// Both are settled above the backend seam and no backend can reach them.
// =============================================================================

#include <Arduino.h>
#include <esp_task_wdt.h>

#include "config.h"
#include "config_cache.h"
#include "dome_rotation_member.h"  // domeRotationBoundIsSyren() - the SyRen on the drive wire
#include "drive_arbiter.h"
#include "drive.h"
#include "drive_backend.h"
#include "drive_foot_member.h"
#include "drive_shaper.h"
#include "failsafe_gate.h"
#include "foot_kill_line.h"
#include "logging.h"
#include "robot_state.h"

static const char* TAG = "DriveTask";

// The drive lane is dedicated to the Foot Drive backend and shared with
// nothing (include/config.h static_asserts that). Which controller index and
// which GPIO pair it is are Board Lane facts declared per Board Variant, not
// one board's traced routing: GPIO 16/17 on artoo-esp32, 20/21 on firebeetle2.
static HardwareSerial driveSerial(UART_PORT_DRIVE);

// -----------------------------------------------------------------------------
// driveTask()
// Sends one backend frame at DRIVE_FREQ_HZ (50 Hz), every tick, unconditionally.
// Registers with TWDT on entry  --  if this loop hangs, chip resets in 3 s.
// Applies SPEED_LIMIT_MAX cap and all active failsafe overrides every frame.
// Thread safety: all RobotState reads/writes use taskENTER/EXIT_CRITICAL.
// -----------------------------------------------------------------------------
void driveTask(void* pvParameters) {
    // Register with TWDT unconditionally  --  this task must feed the watchdog
    // regardless of enable state or the chip will reset after WATCHDOG_TIMEOUT_S.
    // Feed immediately after add: the add-to-first-feed window must stay empty
    // of anything that can stall (#245 defect 1).
    esp_task_wdt_add(NULL);
    esp_task_wdt_reset();

    // Feature toggle: when cfg_enable_drive is false, send no foot frames.
    // Task idles here feeding TWDT. Mirrors the DomeLinkTask disabled path.
    //
    // One exception, the SyRen 10 bound as Dome Rotation on the Sabertooth's
    // wire (#586; on the dome pin it is not on this lane at all, #607): it has no
    // serial timeout and holds its last command until it hears another, so a
    // reboot mid-turn would leave the dome turning. The lane is opened TX only
    // and carries dome stops, the SyRen's wake byte alone on its tick, then a
    // dome stop every tick, and nothing else: no foot packet, no command 14, and nothing from the dome
    // packet mailbox, since with the Foot Drive off the dome never turns
    // (#584). The lane is free for it: the SyRen binds to the shared wire only
    // beside the Sabertooth (include/dome_rotation_member.h), so no Flipsky PWM channel is
    // ever attached to PIN_DRIVE_TX. With no SyRen bound nothing opens the
    // lane and nothing reaches its pins.
    {
        ConfigSnapshot cfg = {};
        configCacheRead(&cfg);
        bool enabled = cfg.system.enable_drive;
        if (!enabled) {
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
            const bool syrenStops = domeRotationBoundIsSyren();
            if (syrenStops) {
                const uint32_t baud = sabertoothSyrenStopsBegin(driveSerial);
                PA_LOG_INFO(TAG, "Foot Drive off \u2014 %s stops only on the drive lane, UART%u, %lu baud, GPIO TX=%d, no RX",
                            kSyren10DomeRotationBackend.id, (unsigned)UART_PORT_DRIVE,
                            (unsigned long)baud, PIN_DRIVE_TX);
            }
#endif
            for (;;) {
                esp_task_wdt_reset();
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
                if (syrenStops) {
                    sabertoothSyrenStopsSend(driveSerial);
                }
#endif
                vTaskDelay(pdMS_TO_TICKS(DRIVE_FRAME_PERIOD_MS));
            }
        }
    }

    // Bound once in setup(), before this task existed, and never moved since:
    // read once here, so the loop below calls one fixed row every tick.
    const DriveBackend& backend = *driveActiveFootDriveMember().backend;
    const DriveBackendProfile& profile = *backend.profile;
    // The rate begin() opened the UART at: the profile's, or the builder's
    // where a Setting overrides it (the Sabertooth's baud, #578).
    const uint32_t baud = backend.begin(driveSerial);
    // A baud of 0 is a backend that speaks no serial (an R/C pulse per foot):
    // its begin() left the UART closed, so naming one here would be false.
    // A serial backend that reads nothing back (the Sabertooth's one-way
    // packet serial, #571) opened TX alone and left the RX pin unclaimed.
    if (baud != 0 && profile.reportsFeedback) {
        PA_LOG_INFO(TAG, "started \u2014 %s (%s) on the drive lane, UART%u, %lu baud, GPIO TX=%d RX=%d",
                    profile.id, profile.protocol, (unsigned)UART_PORT_DRIVE,
                    (unsigned long)baud, PIN_DRIVE_TX, PIN_DRIVE_RX);
    } else if (baud != 0) {
        PA_LOG_INFO(TAG, "started \u2014 %s (%s) on the drive lane, UART%u, %lu baud, GPIO TX=%d, no RX",
                    profile.id, profile.protocol, (unsigned)UART_PORT_DRIVE,
                    (unsigned long)baud, PIN_DRIVE_TX);
    } else {
        PA_LOG_INFO(TAG, "started \u2014 %s (%s) on the drive lane, no UART, GPIO %d and %d",
                    profile.id, profile.protocol, PIN_DRIVE_TX, PIN_DRIVE_RX);
    }

    const TickType_t period = pdMS_TO_TICKS(DRIVE_FRAME_PERIOD_MS);  // 20 ms at 50 Hz
    TickType_t lastWakeTime = xTaskGetTickCount();  // Initialize for vTaskDelayUntil
    bool hwmLogged = false;

    // The Drive Shaper's ramps, stopped at boot (include/drive_shaper.h).
    DriveShaper shaper = {};

    bool zeroOutputRecorded = false;
    uint32_t zeroRecordedForTriggerMs = 0;
#if PA_CAP_FOOT_KILL_LINE
    // The Foot Kill Line's "drive path up": false until this loop has sent its
    // first frame, so the line stays low through the first tick.
    bool killLineFrameSent = false;
    // Whether the SyRen 10 shares the drive wire, which leaves the web drive
    // timeout off the line (footKillLineFailsafe(), #599). Both members were
    // bound in setup() and never move, so this is read once. The Dome Rotation
    // binding alone settles it: the SyRen binds to the shared wire only beside
    // the Sabertooth as the Foot Drive, and on the dome pin it is not on this
    // wire (include/dome_rotation_member.h, #607).
    // False on an image without the Sabertooth's gate (domeRotationBoundIsSyren()).
    const bool killLineSyrenOnWire = domeRotationBoundIsSyren();
#endif
    while (true) {
        // Feed TWDT  --  if this line is not reached within WATCHDOG_TIMEOUT_S, chip resets
        esp_task_wdt_reset();

        // Log stack high-water mark once, after the first loop (captures init overhead).
        if (!hwmLogged) {
            PA_LOG_DEBUG(TAG, "stack HWM: %u bytes free",
                         (unsigned)uxTaskGetStackHighWaterMark(NULL));
            hwmLogged = true;
        }

        // Resolve drive output from arbiter
        uint32_t nowMs = millis();
        ConfigSnapshot runtimeCfg = {};
        configCacheRead(&runtimeCfg);
        int16_t maxOut = runtimeCfg.drive.speedLimitMax;
        uint32_t webTimeoutMs = runtimeCfg.drive.webDriveTimeoutMs;
        uint32_t rcTimeoutMs = runtimeCfg.drive.sbusTimeoutMs;
        bool webControlEnabled;
        taskENTER_CRITICAL(&robotStateMux);
        webControlEnabled = robotState.webControlEnabled;
        taskEXIT_CRITICAL(&robotStateMux);

        DriveArbiterConfig cfg = {
            .speedLimitMax = maxOut,
            .webDriveTimeoutMs = webTimeoutMs,
            .rcDriveTimeoutMs = rcTimeoutMs,
            .webControlEnabled = webControlEnabled,
        };
        DriveOutput driveOut = driveArbiterResolve(cfg, nowMs);

        // Smooth Drive (include/drive_shaper.h): the resolved speed and steer
        // become the shaped ones here, before the mirror below, so the
        // reported output and the frame both carry what is sent.
        // A safety stop resets the shaper on this tick: zero at once, and
        // driving afterwards starts from zero. failsafeActive and stopNow are
        // left as resolved, so the web timeout sync and the zero-output
        // evidence read what they read before.
        // So does a backend that held the feet at zero on its last send()
        // (VESC UART finding or waiting for an ESC, include/drive_backend.h):
        // the shaper would otherwise ramp on through the hold, and the feet
        // jump to that speed when it ends. Known one tick late, which is right
        // both ways: the tick that ends the hold still sends zero, and the next
        // one starts the ramp from zero. It raises no failsafe and is no stop
        // now, so nothing else below reads it but the mirror.
        const bool feetHeld = backend.feetHeld != nullptr && backend.feetHeld();
        // The resolved command, before the shaper replaces it: what the hold
        // keeps from the feet. A failsafe or a stop now has made it zero.
        const bool commandHeld = feetHeld && (driveOut.speed != 0 || driveOut.steer != 0);
        const DriveShaperSettings shaping = {
            .timeToSpeedMs = runtimeCfg.drive.timeToSpeedMs,
            .timeToStopMs = runtimeCfg.drive.timeToStopMs,
            .timeToFullTurnMs = runtimeCfg.drive.timeToFullTurnMs,
            .steeringLimitPct = runtimeCfg.drive.steeringLimitPct,
            .responseCurvePct = runtimeCfg.drive.responseCurvePct,
        };
        const DriveShaped shaped = driveShaperStep(shaper, driveOut.speed, driveOut.steer,
                                                   driveOut.failsafeActive || driveOut.stopNow || feetHeld,
                                                   maxOut, shaping);
        driveOut.speed = shaped.speed;
        driveOut.steer = shaped.steer;

        // Sync resolved web-timeout state into FailsafeGate once per 50 Hz tick.
        failsafeUpdateWebTimeout(driveOut.webTimedOut);
#if PA_CAP_FOOT_KILL_LINE
        // The gate without its web timeout layer, for the Foot Kill Line below.
        // Read here, not in the section below: the gate takes robotStateMux
        // itself. A latch or a radio loss landing after this read is still seen
        // there, through the mirrors read under the lock.
        const bool killLineGateExceptWeb = failsafeIsActiveExceptWebTimeout();
#endif

        // Mirror resolved output to robotState for SSE status reporting.
        // Written here (post-resolve) so the values match what is actually sent
        // to the drive backend, not what was last submitted by any one source.
        taskENTER_CRITICAL(&robotStateMux);
        robotState.driveOutputSpeed = driveOut.speed;
        robotState.driveOutputSteer = driveOut.steer;
        robotState.driveOutputSource = (driveOut.activeSource == DriveSource::RC) ? SRC_SBUS : SRC_WEB_API;
        robotState.driveOutputCommandMs = driveOut.activeTimestampMs;
        // In the same section as the zero it explains, so a reader never sees
        // the one without the other.
        robotState.driveContactLost = driveOut.deadManStop || feetHeld;
        robotState.driveCommandHeld = commandHeld;
#if PA_CAP_FOOT_KILL_LINE
        // Foot Kill Line (include/foot_kill_line.h): low on lost contact (this
        // tick's resolved failsafe) and on the Latching Estop (ESTOP or
        // WATCHDOG_RESET), written in the section that reads the estop. The latch
        // hook drops the line from failsafeTrigger() under this same lock, so
        // this write either lands before the latch (and the hook overwrites
        // it) or sees it: it can never write high over a latch. The hook also
        // drops it on a radio loss (SBUS_HW, SBUS_WATCHDOG). driveOut.failsafeActive
        // was read before this section, so the radio-loss mirrors the gate sets
        // under this lock are read here too: a loss landing in between is seen
        // and the line is never written high over it. Only this loop ever writes the line high,
        // and only after a frame has gone out; the drive-disabled idle path
        // above never reaches here, so with drive disabled the line stays low.
        // With a SyRen on the wire the web drive timeout is left out, and
        // nothing else (footKillLineFailsafe()): the arbiter has zeroed the feet
        // for it already, and on the line it held only the dome.
        footKillLineDrive(killLineFrameSent, robotState.estop,
                          footKillLineFailsafe(driveOut.failsafeActive, killLineGateExceptWeb,
                                               radioLostLocked(), killLineSyrenOnWire));
#endif
        taskEXIT_CRITICAL(&robotStateMux);

        int16_t speed = driveOut.speed;
        int16_t steer = driveOut.steer;
        bool failsafeActive = driveOut.failsafeActive;

        // Record first zero assertion time once per failsafe episode for timing evidence.
        // (DriveArbiter already zeroes speed/steer when failsafeActive.)
        if (failsafeActive) {
            uint32_t triggerMs;
            taskENTER_CRITICAL(&robotStateMux);
            triggerMs = robotState.failsafeLastTriggerMs;
            taskEXIT_CRITICAL(&robotStateMux);
            if (!zeroOutputRecorded || triggerMs != zeroRecordedForTriggerMs) {
                FailsafeDiagnostics diag = {};
                taskENTER_CRITICAL(&robotStateMux);
                recordFailsafeZeroOutputLocked(nowMs);
                copyFailsafeDiagnosticsLocked(&diag);
                taskEXIT_CRITICAL(&robotStateMux);
                PA_LOG_INFO(TAG,
                            "failsafe zero output asserted - source:%d trigger_to_zero:%lu ms",
                            (int)diag.failsafeLastTriggerSource, (unsigned long)diag.failsafeLastTriggerToZeroMs);
                zeroOutputRecorded = true;
                zeroRecordedForTriggerMs = diag.failsafeLastTriggerMs;
            }
        } else {
            zeroOutputRecorded = false;
            zeroRecordedForTriggerMs = 0;
        }

        // Send frame  --  always (zero-frame rule: never go silent). The
        // backend declares how long its far end tolerates a gap; whether a
        // frame goes out at all is decided here and never down there.
        // Unconditional on purpose, every tick, failsafe or not: the backend
        // must be fed inside the deadline it declares, or its far end acts on
        // its own -- the hoverboard fitted today holds its last command, for
        // 800 ms then a coast (EFeru) or 500 ms then a soft brake
        // (RoboDurden), and the wheels DRIFT on through that window. A
        // packet-serial controller stops only if its serial timeout was armed
        // since power-up, and otherwise holds its last command for as long as
        // it is starved. Even a zero-speed frame goes out every cycle
        // (DriveArbiter has already zeroed speed/steer when failsafe is active).
        backend.send(driveSerial, speed, steer);
#if PA_CAP_FOOT_KILL_LINE
        killLineFrameSent = true;
#endif

        // Read drive backend feedback  --  non-blocking, drains available bytes.
        // Feedback is not universal, so this asks the profile rather than the
        // controller: a backend that cannot report skips the block every tick
        // instead of polling a wire nothing answers on.
        // If no valid reading arrives within kFeedbackStaleMs, mark feedback
        // invalid so the UI does not display stale readings indefinitely.
        static constexpr uint32_t kFeedbackStaleMs = 5000;

        if (profile.reportsFeedback) {
            // Zeroed so a backend that fills only the fields it reports
            // leaves the rest at "not reported" (killReported false).
            DriveFeedback fb = {};
            if (backend.pollFeedback(driveSerial, &fb)) {
                taskENTER_CRITICAL(&robotStateMux);
                robotState.driveFeedbackBatteryRaw   = fb.batteryRaw;
                robotState.driveFeedbackBoardTempRaw = fb.boardTempRaw;
                robotState.driveFeedbackSpeedR       = fb.speedR;
                robotState.driveFeedbackSpeedL       = fb.speedL;
                robotState.driveFeedbackCurrentL     = fb.currentL;
                robotState.driveFeedbackCurrentR     = fb.currentR;
                robotState.driveFeedbackKillReported = fb.killReported;
                robotState.driveFeedbackKillL        = fb.killL;
                robotState.driveFeedbackKillR        = fb.killR;
                robotState.driveFeedbackValid        = true;
                robotState.driveFeedbackAtMs         = millis();
                taskEXIT_CRITICAL(&robotStateMux);
            } else {
                // Check for stale data: invalidate if no frame received recently.
                taskENTER_CRITICAL(&robotStateMux);
                bool wasValid  = robotState.driveFeedbackValid;
                uint32_t lastMs = robotState.driveFeedbackAtMs;
                taskEXIT_CRITICAL(&robotStateMux);
                if (wasValid && driveFeedbackIsStale(lastMs, millis(), kFeedbackStaleMs)) {
                    taskENTER_CRITICAL(&robotStateMux);
                    robotState.driveFeedbackValid = false;
                    taskEXIT_CRITICAL(&robotStateMux);
                    PA_LOG_INFO(TAG, "drive backend feedback stale (>%lu ms) - invalidated",
                                (unsigned long)kFeedbackStaleMs);
                }
            }
        }

#ifdef PA_VERBOSE_DRIVE
        PA_LOG_DEBUG(TAG, "frame spd:%d str:%d fs:%d", speed, steer, (int)failsafeActive);
#endif

        vTaskDelayUntil(&lastWakeTime, period);
    }
}
