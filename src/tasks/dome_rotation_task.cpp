// =============================================================================
// src/tasks/dome_rotation_task.cpp
//
// DomeRotationTask  --  the generic half of Dome Rotation: what turns the dome,
// and when it must stop.
//
// Everything above the Dome Rotation backend seam lives here and no backend can
// reach it: the 500 ms silence stop, a stop under the estop, under a lost
// radio holding the Foot Kill Line with the SyRen bound (#602) and in Sleep
// Mode, and the queue discarded while any holds, the 30 s cap on a timed turn
// from a sender, the speed limit, Pause before reversing, random moves, and
// the Dome Bearing. Every turn and every stop goes out through
// include/dome_rotation_backend.h, which alone knows how a speed becomes a
// wire signal; for a Dome ESC that is one standard RC pulse
// (src/drivers/dome_rotation_backend_rc_pwm.cpp), and for the SyRen 10 on
// packet serial a power DriveTask carries in a dome packet
// (src/drivers/dome_rotation_backend_syren.cpp).
//
// For a Dome ESC the pulse limits (neutral, min, max), Smallest turn and the
// speed limit percentage are read from persisted config (DomeConfig's
// dome_neutral_us, dome_min_pulse_us, dome_max_pulse_us, dome_smallest_turn_us
// and dome_speed_limit_pct) so each ESC's calibration can be trimmed on the
// droid without a firmware rebuild. What full reverse does on the wire is the
// ESC's running mode: in "Forward and Reverse" the min pulse is full reverse;
// in a mode with a brake it brakes first.
//
// An ESC's own configuration (running mode, throttle calibration, PWM
// frequency, voltage cutoff) is set in the maker's app for that ESC  --  out of
// scope for this firmware, and a bring-up prerequisite before the dome motor
// answers our pulse correctly.
//
// Feature toggle: the enableDomeRotation Setting (SystemConfig.enable_dome_esc,
// staged at reboot per ADR 0027) gates whether the task is spawned at all.
// When disabled at boot, DomeRotationTask does not run.
//
// It also holds the Dome Bearing, the angle the dome believes it points at,
// integrated from what the backend reports it wrote (the section below
// setDomeSpeed()'s constants, and include/dome_bearing.h).
// =============================================================================

#include "dome_rotation_task.h"

#include <esp_task_wdt.h>

#include "config.h"
#include "config_cache.h"
#include "console_record.h"  // consoleReasonString() - the reason a press or a turn is refused
#include "dome_bearing.h"
#include "dome_bearing_act.h"  // domeBearingRefusalReason() - the one copy of those reasons
#include "dome_math.h"
#include "dome_rotation_backend.h"  // the seam every turn and stop goes out through
#include "dome_rotation_member.h"   // domeRotationActiveMember() - the product row bound at boot
#include "dome_turn_calibration.h"
#include "drive_motion.h"  // driveMotionIsDriving() - Resting Behaviour waits while driving
#include "foot_kill_line.h"  // domeHeldByKillLine() - a lost radio holds the dome as the estop does
#include "logging.h"
#include "robot_state.h"

static const char* TAG = "DomeRotation";

// -----------------------------------------------------------------------------
// Constants
// -----------------------------------------------------------------------------
#define DOME_COMMAND_TIMEOUT_MS 500  // Zero speed if no command for 500ms
// The 30 s cap on a timed turn from a sender is DOME_TIMED_TURN_MAX_MS
// (include/robot_state.h, beside the command it bounds), so the web route that
// refuses a longer one and this task that cuts it read one number.

// -----------------------------------------------------------------------------
// The Dome Bearing (include/dome_bearing.h, ADR 0051 as amended 2026-09-30,
// #445)
//
// Every turn the dome gets is written by this task - RC, web, sequences, the
// dome link, the Console and random movement all end in setDomeSpeed() or
// setDomeNeutral() - so this is the one place the belief can be integrated, and
// it is integrated from what the Dome Rotation backend reports it ACTUALLY put
// on the wire, after the speed limit has scaled it, never from a speed somebody
// asked for. Each write first moves the belief by what the output being
// replaced did over the measured time it was on the wire, and the loop moves it
// once a tick as well: a tick is vTaskDelay(20) after the loop's work, not a
// fixed period, so the elapsed time is always measured, never assumed.
//
// Only an estop, a radio hold (domeHeldByKillLine(), include/foot_kill_line.h,
// #602), Sleep Mode, a boot and a cleared calibration (bearingAdvance()) forget
// it. A commanded stop does not:
// the coast after it is part of what "believed" admits (the 2026-09-30
// amendment). A boot forgets because nothing here survives one, and the
// RobotState mirror starts zeroed, which reads as unknown.
//
// The state is file-static rather than on domeRotationTask()'s frame, which
// sits on every one of this task's measured chains
// (tools/task_stack_recipes.json), and the helpers below are leaves that never
// log, so none of them lengthens the log route that is this task's deepest.
// They run on this task only.
// -----------------------------------------------------------------------------
static struct {
    float    share;    // the backend's output on the wire since atMs (-1..1)
    uint32_t atMs;     // when the belief was last moved
    bool     believed;
    float    deg;      // meaningful only while believed
    // The last tick an estop, a radio hold or Sleep Mode held, 0 for none
    // since boot. A Front is here pressed at or before it is stale: the dome
    // may have coasted since (bearingDeclareFront()).
    uint32_t forgotAtMs;
} s_bearing = {0.0f, 0, false, 0.0f, 0};

// The RobotState mirror, which every surface reads through domeBearingRead().
static void bearingPublish() {
    taskENTER_CRITICAL(&robotStateMux);
    robotState.domeBearingBelieved = s_bearing.believed;
    robotState.domeBearingDeg = s_bearing.deg;
    taskEXIT_CRITICAL(&robotStateMux);
}

// Move the belief by the turn the backend's output on the wire made since it
// was last moved. A belief whose calibration has been cleared is dropped: the turn it
// would need to follow cannot be followed, and a number that stops moving while
// the dome does is the one failure ADR 0051 exists to prevent. ("Front is here"
// is refused without a calibration, so this is reached only by clearing one.)
static void __attribute__((noinline)) bearingAdvance(const DomeConfig& cfg, uint32_t nowMs) {
    const uint32_t elapsedMs = nowMs - s_bearing.atMs;
    s_bearing.atMs = nowMs;
    if (!s_bearing.believed) {
        return;
    }
    const DomeTurnCalibration cal = domeTurnCalibrationOf(cfg);
    if (!domeTurnCalibrated(cal)) {
        s_bearing.believed = false;
    } else {
        s_bearing.deg = domeBearingWrap(
            s_bearing.deg + domeBearingRateDegPerMs(s_bearing.share, cal) * (float)elapsedMs);
    }
    bearingPublish();
}

// Once a tick: the turn so far, and then the estop, a radio hold or Sleep Mode
// forgetting it. Every tick any of them holds, not only the one that wrote
// neutral - the hold branch below writes neutral only when the dome was
// turning, and Sleep Mode's skips the rest of the loop.
static void __attribute__((noinline)) bearingTick(bool forget) {
    DomeConfig cfg = {};
    configCacheReadDome(&cfg);
    const uint32_t nowMs = millis();
    bearingAdvance(cfg, nowMs);
    if (!forget) {
        return;
    }
    s_bearing.forgotAtMs = nowMs;
    if (s_bearing.believed) {
        s_bearing.believed = false;
        bearingPublish();
    }
}

// "Front is here": the builder turned the dome to front and says so. Returns why
// it is refused, or CONSOLE_REASON_NONE. Refused without a calibration, which no
// belief could be integrated from, and - blocked-by-state, the reason an estop,
// a radio hold or Sleep Mode carries - when it was pressed at or before the
// last tick any of them held.
// Taken after one cleared, a press made before it held would call a coasted
// (or S2-held) dome front: the bearing would silently become a number again.
// Each discards the queue every tick it holds, and once more on the tick it
// clears (domeRotationTask()), so such a press is normally gone before it
// reaches here; this stamp check is the second guard, so the bearing does not rest on
// the discard alone.
// Every sender stamps timestampMs when it sends; the comparison is wrap-safe.
static ConsoleReason __attribute__((noinline)) bearingDeclareFront(uint32_t pressedAtMs) {
    if (s_bearing.forgotAtMs != 0 && (int32_t)(pressedAtMs - s_bearing.forgotAtMs) <= 0) {
        return CONSOLE_REASON_BLOCKED_BY_STATE;
    }
    DomeConfig cfg = {};
    configCacheReadDome(&cfg);
    if (!domeTurnCalibrated(domeTurnCalibrationOf(cfg))) {
        return domeBearingRefusalReason(DOME_BEARING_NOT_CALIBRATED);
    }
    s_bearing.atMs = millis();
    s_bearing.believed = true;
    s_bearing.deg = 0.0f;
    bearingPublish();
    return CONSOLE_REASON_NONE;
}

// A turn to a Dome Bearing, rewritten in place into the timed turn that makes
// it (domeBearingTurnPlan()): the short way, at the speed the full turn was
// timed at, stopped on time - which the timed-turn path below already does. A
// plan with nothing to turn is a stop. Returns why it cannot be planned, or
// CONSOLE_REASON_NONE, in include/dome_bearing_act.h's reasons. The caller asked
// the same questions before it sent this; they are asked again here because the
// answers may have changed on the way.
static ConsoleReason __attribute__((noinline)) bearingPlanTurn(DomeRotationCommand* cmd) {
    DomeConfig cfg = {};
    configCacheReadDome(&cfg);
    const DomeTurnCalibration cal = domeTurnCalibrationOf(cfg);
    if (!domeTurnCalibrated(cal)) {
        return domeBearingRefusalReason(DOME_BEARING_NOT_CALIBRATED);
    }
    if (!s_bearing.believed) {
        return domeBearingRefusalReason(DOME_BEARING_UNKNOWN);
    }
    const DomeTurnPlan plan = domeBearingTurnPlan(s_bearing.deg, (float)cmd->targetTenths / 10.0f,
                                                  cal, cfg.dome_speed_limit_pct);
    cmd->kind = DOME_ROTATION_CMD_SPEED;
    cmd->speed = plan.speed;
    cmd->durationMs = plan.durationMs;
    return CONSOLE_REASON_NONE;
}

// -----------------------------------------------------------------------------
// Pause before reversing (#504; the rule is domeReversePauseMs(),
// include/dome_math.h)
//
// What the wire last carried, and a turn waiting out the pause. Every write
// goes through setDomeSpeed() or setDomeNeutral(), which keep the first part
// and drop the second: a written output replaces a waiting turn, and every
// stop - the estop, a radio hold, Sleep Mode, the 0.5 s silence stop, a timed
// turn's end, a random move's end - drops it at once. The wait does not hold
// off the silence stop: only a timed turn and a random move keep themselves
// alive through it, so an untimed waiting turn whose sender goes quiet is
// dropped after 0.5 s.
// The wire's sign is the share the backend reports, so a turn the speed limit
// leaves inside Smallest turn counts as the stop it is. File-static, like s_bearing; the helpers
// that keep it are leaves that never log, and the one log, a pause starting,
// is in the loop (sendDomeSpeed()).
// -----------------------------------------------------------------------------
static struct {
    int8_t   wireSign;      // sign of the last non-zero output on the wire, 0 for none
    bool     turning;       // that output is still on the wire
    uint32_t stopAtMs;      // when a stop replaced it
    bool     waiting;       // a turn the other way waits out the pause
    float    waitingSpeed;
    uint32_t waitingUntilMs;
} s_reverse = {0, false, 0, false, 0.0f, 0};

// The output just written; and a written output ends any wait.
static void reverseFollowWire(float share, uint32_t nowMs) {
    s_reverse.waiting = false;
    if (share != 0.0f) {
        s_reverse.wireSign = (share > 0.0f) ? 1 : -1;
        s_reverse.turning = true;
    } else if (s_reverse.turning) {
        s_reverse.turning = false;
        s_reverse.stopAtMs = nowMs;
    }
}

// How long a turn at `speed` must wait before it goes, in ms (0: now).
static uint32_t __attribute__((noinline)) reversePauseFor(float speed) {
    DomeConfig cfg = {};
    configCacheReadDome(&cfg);
    const uint32_t nowMs = millis();
    const uint32_t stopHeldMs = s_reverse.turning ? 0 : nowMs - s_reverse.stopAtMs;
    // A stop held past the longest pause is rest for good: forgetting the
    // sign keeps a millis() wrap from reading an old stop as a fresh one.
    if (!s_reverse.turning && stopHeldMs >= DOME_REVERSE_PAUSE_MAX_MS) {
        s_reverse.wireSign = 0;
    }
    return domeReversePauseMs(s_reverse.wireSign, stopHeldMs, speed, cfg.dome_reverse_pause_ms);
}

// -----------------------------------------------------------------------------
// setDomeSpeed()
// One signed speed out through the Dome Rotation backend, under the stored
// speed limit. The belief catches up on the output it replaces first, then
// follows the one the backend reports. That share is the one computed when the
// output was written: a pulse-set save during a held output (a timed turn, Go
// home, a random move) takes effect on the next write, not mid-hold. The wire
// does the same, since the pulse is not rewritten until then either.
// -----------------------------------------------------------------------------
static void setDomeSpeed(float speed) {
    DomeConfig cfg = {};
    configCacheReadDome(&cfg);

    bearingAdvance(cfg, millis());
    const DomeRotationOutput out =
        domeRotationBackendWrite(cfg, speed, cfg.dome_speed_limit_pct);
    s_bearing.share = out.share;
    reverseFollowWire(out.share, millis());

    taskENTER_CRITICAL(&robotStateMux);
    robotState.domeTargetSpeed = speed;
    robotState.domeRotationSentShare = out.share;
    robotState.domeRotationPulseUs = out.pulseUs;
    taskEXIT_CRITICAL(&robotStateMux);

    PA_LOG_DEBUG(TAG, "Dome speed %d%% -> %d us (neutral=%d min=%d max=%d lim=%d%%)",
                 (int)(speed * 100.0f), (int)out.pulseUs, (int)cfg.dome_neutral_us,
                 (int)cfg.dome_min_pulse_us, (int)cfg.dome_max_pulse_us,
                 (int)cfg.dome_speed_limit_pct);
}

// -----------------------------------------------------------------------------
// setDomeNeutral()
// The backend's stop on the wire  --  safe idle output, never a released line.
// Used on disable, estop, a radio hold, timeout, and startup.
// -----------------------------------------------------------------------------
static void setDomeNeutral() {
    DomeConfig cfg = {};
    configCacheReadDome(&cfg);

    bearingAdvance(cfg, millis());
    const DomeRotationOutput out = domeRotationBackendStop(cfg);
    s_bearing.share = out.share;
    reverseFollowWire(out.share, millis());

    taskENTER_CRITICAL(&robotStateMux);
    robotState.domeTargetSpeed = 0.0f;
    robotState.domeRotationSentShare = out.share;
    robotState.domeRotationPulseUs = out.pulseUs;
    taskEXIT_CRITICAL(&robotStateMux);
}

// -----------------------------------------------------------------------------
// sendDomeSpeed()
// A turn from a sender or a random move, under Pause before reversing: out
// now, or the stop on the wire and the turn waiting until the pause is over
// (the loop puts it out). Returns the pause, so a timed turn can be moved out
// by it and still turn as far as asked. Inlined into the loop on purpose: as a
// call of its own it would add a frame above setDomeSpeed(), whose log is on
// this task's deepest measured route (tools/task_stack_recipes.json).
// -----------------------------------------------------------------------------
static inline __attribute__((always_inline)) uint32_t sendDomeSpeed(float speed) {
    const uint32_t pauseMs = reversePauseFor(speed);
    if (pauseMs == 0) {
        setDomeSpeed(speed);
        return 0;
    }
    // A stick resends every tick: the log marks a pause starting, not each
    // frame that waits inside it.
    const bool starts = !s_reverse.waiting;
    setDomeNeutral();
    s_reverse.waiting = true;
    s_reverse.waitingSpeed = speed;
    s_reverse.waitingUntilMs = millis() + pauseMs;
    if (starts) {
        PA_LOG_INFO(TAG, "Reversing - stop held %u ms first", (unsigned)pauseMs);
    }
    return pauseMs;
}

// -----------------------------------------------------------------------------
// domeRotationTaskInit()
// The Dome Rotation backend's start-up rule (domeRotationBackendStart()): for
// a Dome ESC, the configured neutral pulse held for the profile's
// startupNeutralMs before the loop's first turn; for the SyRen 10, the wake
// request for its autobaud byte, which holds nothing here.
// -----------------------------------------------------------------------------
void domeRotationTaskInit() {
    // Feature toggle: skip the start-up rule entirely when dome is disabled.
    // domeRotationTask() will also idle (see task body).
    DomeConfig cfg = {};
    configCacheReadDome(&cfg);
    bool enabled = configCacheDomeEnabled();
    const DomeRotationBackendProfile& profile = *domeRotationActiveMember().profile;

    if (!enabled) {
        // A Dome ESC: nothing is written; the channel stays at the neutral
        // value ledcPwmInit() set at boot.
        //
        // A stop that is a packet (the SyRen 10) has no such hold: the SyRen
        // has no serial timeout and keeps its last command until it hears
        // another, so a reboot mid-turn would leave the dome turning (#586).
        // One stop here raises its wake request and puts power 0. Nothing
        // restates it, so it goes stale after 100 ms and the mailbox's reader,
        // DriveTask, sends a dome stop on every tick from then on
        // (include/dome_packet_mailbox.h). No task, no start-up rule.
        if (profile.stop == DomeRotationStop::PowerZeroPacket) {
            domeRotationBackendStop(cfg);
            PA_LOG_INFO(TAG, "dome disabled - %s hears stops only", profile.id);
        } else {
            PA_LOG_INFO(TAG, "dome disabled");
        }
        return;
    }

    // Write, log, hold, as it always ran: the stop goes out first, so the
    // arming line follows the first stop. For a Dome ESC the start-up rule
    // then puts the same stop out again and holds it, which blocks. The line
    // names the bound row and its own hold, the one the start-up rule below
    // waits out (#572).
    domeRotationBackendStop(cfg);
    PA_LOG_INFO(TAG, "%s arming (stop held %u ms)", profile.id,
                (unsigned)profile.startupNeutralMs);

    domeRotationBackendStart(cfg);

    // "done", not "armed": the SyRen 10's start-up byte goes later, from
    // DriveTask, and this line cannot see it go.
    PA_LOG_INFO(TAG, "%s start-up rule done", profile.id);
}

// -----------------------------------------------------------------------------
// domeRotationTask()
// Main dome task loop. Task is only spawned when dome output is enabled at boot
// (staged at reboot per ADR 0027).
// -----------------------------------------------------------------------------
void domeRotationTask(void* pvParameters) {
    (void)pvParameters;

    // Register with task watchdog, and feed immediately: the 3 s window starts
    // at add, and everything between add and the loop's feed (the first-iteration
    // HWM log in particular) runs inside it. A stalled log write in that window
    // is exactly how this task tripped the TWDT on the ESP32-P4 (#245 defect 1).
    esp_task_wdt_add(NULL);
    esp_task_wdt_reset();

    DomeRotationCommand cmd;
    float currentSpeed = 0.0f;
    uint32_t lastCommandMs = 0;
    bool hasCommand = false;

    setDomeNeutral();

    bool hwmLogged = false;
    bool sleepHolding = false;
    bool heldLastTick = false;       // the estop or a radio hold held on the previous tick
    bool holdDiscardLogged = false;  // the discard below logs once per hold
    uint32_t seqMoveUntilMs = 0;

    // With the SyRen bound on the Sabertooth's wire, a lost radio holds the
    // dome as the estop does (domeHeldByKillLine(), #602). The binding is
    // written once by setup(), before this task exists, and read lock-free.
    const bool syrenBound = domeRotationBoundIsSyren();

    while (true) {
        if (!hwmLogged) {
            PA_LOG_DEBUG(TAG, "stack HWM: %u bytes free",
                         (unsigned)uxTaskGetStackHighWaterMark(NULL));
            hwmLogged = true;
        }

        // Read safety state under mutex. The radio-loss input is the one the
        // Foot Kill Line reads (src/tasks/drive.cpp, footKillLineFailsafe()).
        taskENTER_CRITICAL(&robotStateMux);
        bool estop = robotState.estop;
        bool sleepMode = robotState.sleepMode;
        const bool radioLost = radioLostLocked();
        taskEXIT_CRITICAL(&robotStateMux);

        // The estop, or a lost radio holding the line with the SyRen's S2 maybe
        // on it: every rule below treats the two alike. Only the log lines say
        // which.
        const bool held =
            estop || domeHeldByKillLine(PA_CAP_FOOT_KILL_LINE != 0, syrenBound, radioLost);

        bearingTick(held || sleepMode);

        if (sleepMode) {
            seqMoveUntilMs = 0;
            if (!sleepHolding || currentSpeed != 0.0f) {
                currentSpeed = 0.0f;
                setDomeNeutral();
            }
            if (!sleepHolding) {
                PA_LOG_INFO(TAG, "Sleep mode active - dome neutral");
                sleepHolding = true;
            }

            while (xQueueReceive(domeRotationCmdQueue, &cmd, 0) == pdTRUE) {
                // discard while sleeping
            }
            hasCommand = false;
            // The tick's hold, as at the loop's end: the stop above restated.
            domeRotationBackendHold();
            esp_task_wdt_reset();
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (sleepHolding) {
            sleepHolding = false;
            // The edge drain (#504): a command sent during the last sleeping
            // tick's vTaskDelay() is still queued, and taken now it would run
            // on the clear. One more drain closes that window; a command sent
            // just after the clear goes too, and a continuous sender resends.
            while (xQueueReceive(domeRotationCmdQueue, &cmd, 0) == pdTRUE) {
                // discard: sent while sleeping
            }
            PA_LOG_INFO(TAG, "Sleep mode cleared - dome command processing resumed");
        }

        // Safety: estop or radio hold  --  force neutral while held. The
        // neutral write drops a turn waiting out a reversing pause too
        // (reverseFollowWire()).
        if (held && currentSpeed != 0.0f) {
            currentSpeed = 0.0f;
            setDomeNeutral();
            seqMoveUntilMs = 0;
            PA_LOG_WARN(TAG, "%s - dome neutral", estop ? "Estop active" : "Radio lost");
        }

        // While the estop or a radio hold holds every queued command is
        // discarded, every tick, as Sleep Mode does above (#504): a turn sent
        // during the hold must not run once it clears. Clearing the estop, or
        // the radio coming back, never starts the dome by itself. A turn to a
        // bearing and "Front is here" go too: the turn would be refused
        // anyway, the bearing being forgotten, and the press by its press time
        // (bearingDeclareFront()).
        // The tick the hold clears drains once more, the edge drain: a command
        // sent during the last held tick's vTaskDelay() is still queued, and
        // taken now it would run on the clear. A command sent just after the
        // clear goes too; a continuous sender resends.
        if (held || heldLastTick) {
            bool discarded = false;
            while (xQueueReceive(domeRotationCmdQueue, &cmd, 0) == pdTRUE) {
                discarded = true;
            }
            hasCommand = false;
            if (discarded && !holdDiscardLogged) {
                PA_LOG_WARN(TAG, "%s - queued dome commands discarded",
                            estop ? "Estop" : "Radio lost");
                holdDiscardLogged = true;
            }
        }
        if (!held) {
            holdDiscardLogged = false;
        }
        heldLastTick = held;

        bool manualCommandThisTick = false;

        // Process any pending commands (non-blocking). Under a hold, and on
        // the tick it clears, the queue was just emptied; the guard keeps a
        // command sent since out too while it holds.
        while (!held && xQueueReceive(domeRotationCmdQueue, &cmd, 0) == pdTRUE) {
            // The timed-turn cap, on the command as received: a TURN_TO is
            // still a TURN_TO here, so a planned bearing turn is never cut.
            if (cmd.kind == DOME_ROTATION_CMD_SPEED && cmd.durationMs > DOME_TIMED_TURN_MAX_MS) {
                PA_LOG_WARN(TAG, "[%s] timed dome turn of %u ms cut to %u ms",
                            commandSourceToString(cmd.source), (unsigned)cmd.durationMs,
                            (unsigned)DOME_TIMED_TURN_MAX_MS);
                cmd.durationMs = DOME_TIMED_TURN_MAX_MS;
            }
            if (cmd.kind == DOME_ROTATION_CMD_FRONT_IS_HERE) {
                const ConsoleReason notTaken = bearingDeclareFront(cmd.timestampMs);
                if (notTaken == CONSOLE_REASON_NONE) {
                    PA_LOG_INFO(TAG, "[%s] front is here", commandSourceToString(cmd.source));
                } else {
                    PA_LOG_INFO(TAG, "[%s] front not taken - %s", commandSourceToString(cmd.source),
                                consoleReasonString(notTaken));
                }
                continue;
            }
            if (cmd.kind == DOME_ROTATION_CMD_TURN_TO) {
                const ConsoleReason notTurned = bearingPlanTurn(&cmd);
                if (notTurned != CONSOLE_REASON_NONE) {
                    PA_LOG_INFO(TAG, "[%s] dome not turned - %s", commandSourceToString(cmd.source),
                                consoleReasonString(notTurned));
                    continue;
                }
            }
            if (cmd.kind != DOME_ROTATION_CMD_SPEED) {
                continue;  // a kind this build does not know moves nothing
            }
            currentSpeed = cmd.speed;
            lastCommandMs = millis();
            hasCommand = true;
            if (cmd.speed != 0.0f) {
                manualCommandThisTick = true;
            }

            // A timed turn that has to wait out a reversing pause ends that
            // much later, so it still turns for the time it asked for. The 30 s
            // cap above bounds the turn; the pause before it is a stop.
            const uint32_t pauseMs = sendDomeSpeed(currentSpeed);
            seqMoveUntilMs = (cmd.durationMs > 0) ? (millis() + pauseMs + cmd.durationMs) : 0;
            if (currentSpeed != 0.0f) {
                PA_LOG_INFO(TAG, "[%s] Dome command: speed %d%%",
                            commandSourceToString(cmd.source), (int)(cmd.speed * 100.0f));
            }
        }

        // A turn waiting out Pause before reversing goes out once the pause is
        // over. Silence is judged as for any turn, not paused with it: a timed
        // turn and a random move keep themselves alive (below), and an
        // untimed turn whose sender goes quiet falls to the 0.5 s silence
        // stop while it waits, as it would on the wire. A stick resends every
        // tick, so it is unaffected; a one-shot untimed reverse under a pause
        // over 0.5 s does not run (#504, accepted by the coordinator).
        if (s_reverse.waiting) {
            if ((int32_t)(millis() - s_reverse.waitingUntilMs) >= 0) {
                setDomeSpeed(s_reverse.waitingSpeed);
            }
        }

        // Timed dome-seq rotation: keep lastCommandMs fresh (prevents 500 ms timeout)
        // and auto-stop when duration expires.
        if (seqMoveUntilMs > 0) {
            uint32_t tNow = millis();
            if ((int32_t)(tNow - seqMoveUntilMs) >= 0) {
                currentSpeed  = 0.0f;
                hasCommand    = false;
                seqMoveUntilMs = 0;
                setDomeNeutral();
                PA_LOG_INFO(TAG, "dome seq rot complete");
            } else {
                lastCommandMs = tNow;
            }
        }

        // Check for command timeout (failsafe)  --  output neutral, never float
        if (hasCommand && (millis() - lastCommandMs) > DOME_COMMAND_TIMEOUT_MS) {
            if (currentSpeed != 0.0f) {
                currentSpeed = 0.0f;
                setDomeNeutral();
                PA_LOG_INFO(TAG, "Command timeout - dome neutral");
            }
            hasCommand = false;
        }

        // Random dome idle rotation state machine
        //
        // It is Resting Behaviour, so it waits while the droid is driving.
        //
        // How often it turns follows the Mood (#452): domeRndPauseMsForMood()
        // scales the stored pause window, and Quiet starts no move at all.
        // Quiet goes through the same not-active branch as Sleep, the estop
        // and a radio hold, so a move in progress ends at neutral; leaving
        // Quiet draws a fresh pause, as any return to active does.
        {
            enum DomeRndState : uint8_t { DOME_RND_PAUSING = 0, DOME_RND_MOVING };
            static DomeRndState rndState    = DOME_RND_PAUSING;
            static uint32_t     rndNextMs   = 0;
            static float        rndSpeed    = 0.0f;
            static bool         rndWasActive = false;
            static uint8_t      rndPauseMood = 0;  // Mood the running pause was drawn under
            static DriveMotion  driveMotion  = {};  // this task's reading of "driving"

            bool     rndEnabled;
            uint8_t  rndSpeedPct, rndPauseMin, rndPauseMax;
            uint16_t rndMoveMs;
            bool     domeSeqActive;
            uint8_t  mood;
            DriveMotionReading drive;
            uint32_t now = millis();
            DomeConfig rndCfg = {};
            configCacheReadDome(&rndCfg);
            rndEnabled    = rndCfg.dome_rnd_enable;
            rndSpeedPct   = rndCfg.dome_rnd_speed_pct;
            rndPauseMin   = rndCfg.dome_rnd_pause_min;
            rndPauseMax   = rndCfg.dome_rnd_pause_max;
            rndMoveMs     = rndCfg.dome_rnd_move_ms;
            taskENTER_CRITICAL(&robotStateMux);
            domeSeqActive = robotState.domeSeqActive;
            mood          = robotState.activeMood;
            drive.driveSpeed    = robotState.driveOutputSpeed;
            drive.driveSteer    = robotState.driveOutputSteer;
            drive.feedbackValid = robotState.driveFeedbackValid;
            drive.wheelSpeedL   = robotState.driveFeedbackSpeedL;
            drive.wheelSpeedR   = robotState.driveFeedbackSpeedR;
            drive.commandHeld   = robotState.driveCommandHeld;
            taskEXIT_CRITICAL(&robotStateMux);

            // Resting Behaviour is held while the droid is driving (GLOSSARY.md,
            // #450) - commanded, still rolling, or just stopped
            // (include/drive_motion.h). Driving goes through the same
            // not-active branch, and the first tick at rest draws a fresh
            // pause, so the dome does not turn on the tick the droid stops.
            const bool driving = driveMotionIsDriving(&driveMotion, drive, now);
            // A timed one-shot turn - Go home, a bearing or timed sequence turn -
            // holds it too, as domeSeqActive holds it for a sequence: Go home
            // from the API or the Console sets no domeSeqActive, and half a turn
            // can outlast a redrawn pause, so a random move would start mid-turn
            // and the turn would land short (#445).
            if (rndEnabled && domeRndMoodStartsMoves(mood) && !sleepMode && !held &&
                !domeSeqActive && !driving && seqMoveUntilMs == 0) {
                // Every pause below is drawn at the Mood the droid is in now, and
                // records it in rndPauseMood so a later change can be noticed.
                if (!rndWasActive) {
                    // Conditions just became active  --  set initial pause before first move.
                    rndState     = DOME_RND_PAUSING;
                    rndNextMs    = now + domeRndPauseMsForMood(rndPauseMin, rndPauseMax, mood,
                                                               esp_random());
                    rndPauseMood = mood;
                    rndWasActive = true;
                } else if (manualCommandThisTick) {
                    // No setDomeNeutral(): the manual command owns the dome now.
                    rndState     = DOME_RND_PAUSING;
                    rndNextMs    = now + domeRndPauseMsForMood(rndPauseMin, rndPauseMax, mood,
                                                               esp_random());
                    rndPauseMood = mood;
                } else if (rndState == DOME_RND_PAUSING && mood != rndPauseMood) {
                    // The Mood changed mid-pause: the next move comes at the new
                    // Mood's pace, not after the old pause runs out. A change
                    // mid-move needs nothing here - the move keeps its duration
                    // and the pause after it is drawn at the new Mood below.
                    rndNextMs    = now + domeRndPauseMsForMood(rndPauseMin, rndPauseMax, mood,
                                                               esp_random());
                    rndPauseMood = mood;
                } else if (rndState == DOME_RND_PAUSING && (int32_t)(now - rndNextMs) >= 0) {
                    rndSpeed      = ((float)rndSpeedPct / 100.0f) * ((esp_random() & 1) ? 1.0f : -1.0f);
                    currentSpeed  = rndSpeed;
                    lastCommandMs = now;
                    hasCommand    = true;
                    rndState      = DOME_RND_MOVING;
                    // Moved out by a reversing pause, as a timed turn is.
                    rndNextMs     = now + sendDomeSpeed(rndSpeed) + (uint32_t)rndMoveMs;
                    PA_LOG_INFO(TAG, "dome rnd move: %d%%", (int)(rndSpeed * 100.0f));
                } else if (rndState == DOME_RND_MOVING) {
                    if ((int32_t)(now - rndNextMs) >= 0) {
                        currentSpeed = 0.0f;
                        setDomeNeutral();
                        hasCommand   = false;
                        rndState     = DOME_RND_PAUSING;
                        rndNextMs    = now + domeRndPauseMsForMood(rndPauseMin, rndPauseMax, mood,
                                                                   esp_random());
                        rndPauseMood = mood;
                    } else {
                        lastCommandMs = now;  // prevent 500 ms manual timeout during random move
                    }
                }
            } else {
                rndWasActive = false;
                if (rndState == DOME_RND_MOVING) {
                    // The random turn ends either way. A manual command taken
                    // this tick keeps the speed it set: writing neutral here
                    // would lose it, and a one-shot command for good.
                    if (domeRndStandDownGoesNeutral(manualCommandThisTick)) {
                        currentSpeed = 0.0f;
                        setDomeNeutral();
                        hasCommand = false;
                    }
                    rndNextMs  = now;
                    rndState   = DOME_RND_PAUSING;
                }
            }
        }

        // Every tick, the sleeping one above and held ones included, what
        // is on the wire is restated: a packet backend's output goes stale
        // without it (domeRotationBackendHold()). Last, after the hold, the
        // silence stop and the random moves have written, so a tick that
        // stops the dome restates the stop and never the power it replaced
        // (#572 review N1).
        domeRotationBackendHold();

        // Feed watchdog
        esp_task_wdt_reset();

        // 50Hz update rate (standard RC servo/ESC frequency)
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
