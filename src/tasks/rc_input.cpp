// =============================================================================
// src/tasks/rc_input.cpp
//
// RcInputTask  --  handles all RC input modes: standard_pwm, single_sbus, dual_sbus.
// Renamed from sbus_input.cpp; the task was never SBUS-specific.
//
// Receiver #1 (PIN_SBUS1_RX = GPIO 15): Drive  --  CH1=speed, CH2=steer
// Receiver #2 (PIN_SBUS2_RX = GPIO 13): Dome spin
//
// SbusDecoder API:
//   .begin(pin)    --  initialize RMT channel on pin; returns false if no channel free
//   .read()        --  returns true when a new 25-byte frame is decoded
//   .data()        --  returns SbusData{ch[16], failsafe, lost_frame}
//   ch[]           --  0-indexed, 11-bit raw 0..2047 (172..1811 around 992 on a
//                      standard radio)
//
// Safety layers implemented here:
//   Layer 1: SBUS receiver hardware failsafe flag (data.failsafe)
//   Layer 2: SBUS software watchdog (SBUS_TIMEOUT_MS = 200 ms)
//
// Runtime drive output uses cfg_speedLimitMax and speed presets; no RC speed-limit axis.
// =============================================================================

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_task_wdt.h>

#include <new>

#include "../../include/commanded_modes.h"
#include "../../include/config.h"
#include "../../include/config_cache.h"
#include "../../include/dome_rx_parser.h"
#include "../../include/drive_arbiter.h"
#include "../../include/drive_speed_preset.h"
#include "../../include/failsafe_gate.h"
#include "../../include/ledc_pwm.h"
#include "../../include/logging.h"
#include "../../include/queue_drop_tracker.h"
#include "../../include/rc_channel_mapper.h"
#include "../../include/rc_dispatcher_helpers.h"
#include "../../include/rc_input.h"
#include "../../include/rc_input_processor.h"
#include "../../include/rc_input_step.h"
#include "../../include/rc_map_store.h"  // rcMapReadAxes(): the axis group a receiver type reads
#include "../../include/rc_mapping_cache.h"
#include "../../include/rc_pwm_helpers.h"
#include "../../include/robot_state.h"
#include "../../include/sbus_decoder.h"
#include "../../include/sbus_watchdog.h"
#include "../../include/take.h"
#include "../../include/web_server.h"

static const char* TAG = "RCInputTask";

// SBUS receiver objects  --  RMT-based, no hardware UART consumed.
// GPIO 15 (PIN_SBUS1_RX) and GPIO 13 (PIN_SBUS2_RX) are the SBUS receiver pins.
// SBUS1 and SBUS2 each occupy one RMT RX channel. The memory blocks per
// channel are derived from the chip's RMT geometry, not fixed at 3 -- see
// include/sbus_rmt_budget.h (#255).
// UART1 is now exclusively owned by DriveTask; UART2 by DomeLinkTask.
//
// Allocated by rcInputAllocateDecoders() from setup(), only for the boot RC
// mode that reads them, and null otherwise: 1,664 B each on artoo-esp32, where
// every static byte is a heap byte, and most droids run one receiver or none
// (#428).
static SbusDecoder* s_sbusDrive = nullptr;
static SbusDecoder* s_sbusDome = nullptr;
static const uint8_t kRcPwmPins[6] = {PIN_RC_CH1, PIN_RC_CH2, PIN_RC_CH3,
                                      PIN_RC_CH4, PIN_RC_CH5, PIN_RC_CH6};

static RcInputProcessor s_rcProcessor = {};
static RcInputStepState s_rcStepState = {};

// The RC processor's dispatch scratch (#428): what one dispatch hands
// rcInputProcessorTick() and what it gets back. Both dispatch paths below run
// only on RCInputTask, one after the other and never nested, so one input and
// one output serve them all; the processor config is built straight into the
// input. Static rather than stack, to keep ~1.5 KB off a Core 1 real-time
// task's stack, and never heap: Core 1 allocates nothing after setup().
static RcProcessorInput s_dispatchInput = {};
static RcProcessorOutput s_dispatchOutput = {};

// One decoder, for as long as the controller runs - the lifetime the static it
// replaces had. Internal 8-bit RAM, never PSRAM: RMT's receive-done callback
// runs in an ISR and writes this object's symbol buffers, and on the ESP32-P4
// malloc can hand out PSRAM (CONFIG_SPIRAM_USE_MALLOC).
static SbusDecoder* allocateSbusDecoder(const char* receiver) {
    void* storage = heap_caps_malloc(sizeof(SbusDecoder), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (storage == nullptr) {
        PA_LOG_ERROR(TAG, "no memory for the %s SBUS decoder (%u B)", receiver,
                     (unsigned)sizeof(SbusDecoder));
        return nullptr;
    }
    return new (storage) SbusDecoder();
}

void rcInputAllocateDecoders(const RcInputStartupPlan& plan) {
    if (plan.driveSbusEnabled && s_sbusDrive == nullptr) {
        s_sbusDrive = allocateSbusDecoder("drive");
    }
    if (plan.domeSbusEnabled && s_sbusDome == nullptr) {
        s_sbusDome = allocateSbusDecoder("dome");
    }
}

static void storePwmDiagnostics(const uint32_t pulses[6], const bool enabled[6]) {
    bool anyValid = false;
    uint32_t now = millis();

    taskENTER_CRITICAL(&robotStateMux);
    for (int i = 0; i < 6; ++i) {
        uint32_t pulse = pulses[i];
        bool valid = enabled[i] && rcPwmPulseIsValid(pulse);
        robotState.rcPwmPulseUs[i] = pulse > 0xFFFFu ? 0xFFFFu : (uint16_t)pulse;
        robotState.rcPwmPulseValid[i] = valid;
        anyValid = anyValid || valid;
    }
    if (anyValid) {
        robotState.lastPwmMs = now;
    }
    taskEXIT_CRITICAL(&robotStateMux);
}


// Build an RcMappingConfig from live mapping settings while preserving the
// component toggles published as active at boot.
static RcMappingConfig rcBuildMappingConfig(const RcInputActiveConfig& active) {
    RcMappingConfig out = {};
    ConfigSnapshot cfg = {};
    configCacheRead(&cfg);
    for (size_t i = 0; i < 6; ++i) {
        out.enableRc[i] = active.enableRc[i];
    }
    out.enableDome = active.enableDome;
    out.enableArm1 = active.enableArm1;
    out.enableArm2 = active.enableArm2;
    out.enableSound = active.enableSound;
    out.maxOut = cfg.drive.speedLimitMax;
    // The drive and dome axes from the group this receiver type reads (the RC
    // Map Store's one pick); the legacy arm and sound bindings stay outside the
    // RC Map and are picked here.
    rcMapReadAxes(cfg.system, static_cast<RcInputMode>(active.mode), &out.driveSpeed,
                  &out.driveSteer, &out.domeSpeed);
    if (active.mode == RC_INPUT_STANDARD_PWM) {
        out.arm1 = cfg.system.rc_pwm_arm1;
        out.arm2 = cfg.system.rc_pwm_arm2;
        out.sound = cfg.system.rc_pwm_audio;
    } else {
        out.arm1 = cfg.system.rc_sbus_arm1;
        out.arm2 = cfg.system.rc_sbus_arm2;
        out.sound = cfg.system.rc_sbus_audio;
    }
    out.prevSoundPressed = false;  // caller sets from static state
    out.useCh2 = active.useCh2;
    return out;
}

static RcMappingConfig rcGetMappingConfig(const RcInputActiveConfig& active) {
    static RcMappingCache mappingCache = {};
    const RcInputMode mode = static_cast<RcInputMode>(active.mode);

    bool dirty;
    taskENTER_CRITICAL(&robotStateMux);
    dirty = robotState.rcConfigDirty;
    if (dirty) {
        robotState.rcConfigDirty = false;
    }
    taskEXIT_CRITICAL(&robotStateMux);

    if (dirty) {
        rcMappingCacheInvalidate(&mappingCache);
    }

    RcMappingConfig cached = {};
    if (rcMappingCacheGet(mappingCache, mode, &cached)) {
        return cached;
    }

    cached = rcBuildMappingConfig(active);
    rcMappingCacheSet(&mappingCache, mode, cached);
    return cached;
}

// The trigger places and their change stamps, in one config-cache section, so
// the input processor keeps each place's state by its stamp (#490).
static void loadTier2TriggerBindings(RcTriggerBinding* bindings, uint16_t* stamps, size_t* count) {
    if (bindings == nullptr || stamps == nullptr || count == nullptr) {
        return;
    }

    static_assert(RC_TRIGGER_MAX >= RC_TRIGGER_SLOT_COUNT,
                  "trigger buffer must hold every config slot");
    *count = configCacheReadRcTriggerSlots(bindings, stamps, RC_TRIGGER_MAX);
}

static void buildRcProcessorConfig(const RcInputActiveConfig& active, RcProcessorConfig* out) {
    *out = {};
    out->mapping = rcGetMappingConfig(active);
    loadTier2TriggerBindings(out->triggers, out->triggerStamps, &out->triggerCount);

    // By field, not a whole ConfigSnapshot: the ranges and the preset are all
    // a dispatch reads of it (#428).
    SpeedPresetId speedPresetActive = SpeedPresetId::Normal;
    configCacheReadRcActionContext(&out->categories, &speedPresetActive);

    taskENTER_CRITICAL(&robotStateMux);
    out->estopActive        = robotState.estop;
    out->currentSleepMode   = robotState.sleepMode;
    out->currentSpeedPreset = normalizeSpeedPresetId((uint8_t)speedPresetActive);
    taskEXIT_CRITICAL(&robotStateMux);
}

// servoCmdQueue places a puppet string never takes: a cue pressed in the same
// frame as several strings move, and a sequence's moves, always find room. The
// queue holds 8 (src/main.cpp) and ServoTask empties it every 20 ms frame; the
// RC Map holds up to eleven strings (any trigger place takes one, ADR 0070
// amended 2026-10-10), each sending at most once a frame
// (RC_PUPPET_MIN_INTERVAL_MS), so strings alone could fill the queue. With the
// reserve they take at most four places a frame, and a target turned away
// here is not recorded as sent, so it goes on the next frame. The estop's
// release never rides this queue: ServoTask lets every Output go on the halt
// edge itself.
static constexpr UBaseType_t kPuppetQueueReserve = 4;

// -----------------------------------------------------------------------------
// dispatchPuppetStrings()
// Each puppet string that asked for a target this frame (#442): its Part is
// resolved to the Output that drives it NOW, from the live rows - a string
// names the Part, so wiring the Part, or moving it to another Output, takes
// the string with it - and the stick's share of the throw becomes a width
// between that Output's own close and open ends. ServoTask clamps it to the
// component's band and moves there at the Output's Motion Profile; nothing here
// ramps (SERVO_CMD_PUPPET). A target replacing a move in progress keeps the
// Output's speed (servoMotionRetarget()), so a stick kept moving is followed at
// the Output's own pace and a string sends every target it has.
//
// A Part nothing drives, or one on an Output this image cannot drive, is said
// once, on the string's first target after it takes the Part, and the target
// is counted as handled so the string asks again only when the stick moves on.
//
// One target per Output per frame. A Part has one string, but an Output may
// carry several Parts (SERVO_OUTPUT_PART_SLOTS), and two strings on two Parts
// of one Output would each replace the other's target in the same frame. So the
// first string to reach an Output in a frame has it, and a second is skipped
// and asks again next frame. Across frames the two can still take turns: that is
// what wiring two Parts to one Output means - they cannot move apart, which the
// Rehearsal already warns about (GLOSSARY.md "Output").
//
// Out of line, so its frame is not folded into dispatchProcessorOutput()'s on
// RCInputTask's measured chain.
// -----------------------------------------------------------------------------
static void __attribute__((noinline)) dispatchPuppetStrings(const RcProcessorOutput& output,
                                                           const RcTriggerBinding* triggers) {
    const uint32_t nowMs = millis();
    ServoOutputAddress sentTo[RC_TRIGGER_MAX];
    size_t sentCount = 0;
    for (size_t i = 0; i < RC_TRIGGER_MAX; ++i) {
        const RcPuppetAsk ask = output.puppet[i];
        if (!ask.send) {
            continue;
        }
        RcPuppetState& state = s_rcProcessor.puppetStates[i];
        const char* part = triggers[i].marcduinoPayload;

        ServoOutputAddress address = SERVO_OUTPUT_NONE;
        uint16_t openUs = 0;
        uint16_t closeUs = 0;
        if (!configCacheReadPartOutputEnds(part, &address, &openUs, &closeUs) ||
            servoOutputSlotOf(address) == SERVO_OUTPUT_SLOT_NONE) {
            if (!state.sent) {
                PA_LOG_INFO(TAG, "string on %s CH%u: %s not moved - nothing here drives it",
                            rcBindingSourceToLabel(triggers[i].source),
                            (unsigned)triggers[i].channel, part);
            }
            rcPuppetSent(&state, ask.permille, nowMs);
            // A take captures what the string commanded, driven or not: it
            // names the Part, and replay finds the Output then.
            takeOnStringTarget(part, ask.permille);
            continue;
        }

        bool taken = false;
        for (size_t j = 0; j < sentCount; ++j) {
            taken = taken || sentTo[j] == address;
        }
        if (taken) {
            continue;
        }

        const uint16_t targetUs = rcPuppetTargetUs(openUs, closeUs, ask.permille);
        if (uxQueueSpacesAvailable(servoCmdQueue) <= kPuppetQueueReserve) {
            continue;
        }

        ServoCommand cmd = {};
        cmd.output = address;
        cmd.type = SERVO_CMD_PUPPET;
        cmd.positionUs = targetUs;
        cmd.source = SRC_SBUS;
        if (xQueueSend(servoCmdQueue, &cmd, 0) == pdTRUE) {
            rcPuppetSent(&state, ask.permille, nowMs);
            takeOnStringTarget(part, ask.permille);
            sentTo[sentCount++] = address;
        } else {
            logQueueDrop(QUEUE_SERVO_CMD, "puppet string");
        }
    }
}

// Each receiver's decoded frames in the last second and its decode failures so
// far, for /api/rc: the frame period the HotRC spec sheet never measured (Open
// Item 2) and the decoder's health without the debug log. Once a second, out
// of line so the decoder stats it copies stay off the task loop's frame.
static void __attribute__((noinline)) publishReceiverRates(SbusDecoder* drive, SbusDecoder* dome,
                                                           uint32_t* lastDriveOk,
                                                           uint32_t* lastDomeOk) {
    uint16_t driveRate = 0;
    uint16_t domeRate = 0;
    uint32_t driveFails = 0;
    uint32_t domeFails = 0;
    if (drive != nullptr) {
        const SbusDecoderDebugStats stats = drive->debugStats();
        const uint32_t delta = stats.parseOkCount - *lastDriveOk;
        driveRate = delta > 0xFFFFu ? 0xFFFFu : (uint16_t)delta;
        *lastDriveOk = stats.parseOkCount;
        driveFails = stats.parseFailCount;
    }
    if (dome != nullptr) {
        const SbusDecoderDebugStats stats = dome->debugStats();
        const uint32_t delta = stats.parseOkCount - *lastDomeOk;
        domeRate = delta > 0xFFFFu ? 0xFFFFu : (uint16_t)delta;
        *lastDomeOk = stats.parseOkCount;
        domeFails = stats.parseFailCount;
    }
    taskENTER_CRITICAL(&robotStateMux);
    robotState.sbus1FramesPerSecond = driveRate;
    robotState.sbus2FramesPerSecond = domeRate;
    robotState.sbus1DecodeFails = driveFails;
    robotState.sbus2DecodeFails = domeFails;
    taskEXIT_CRITICAL(&robotStateMux);
}

// A take was just armed: each string already holding its Part reports that
// target, so the take starts from where the Parts are (include/take.h). Out of
// line, off the measured chain, like dispatchPuppetStrings().
static void __attribute__((noinline)) seedTakeFromStrings() {
    for (size_t i = 0; i < RC_TRIGGER_MAX; ++i) {
        const RcPuppetState& state = s_rcProcessor.puppetStates[i];
        if (state.engaged && state.sent) {
            takeOnStringTarget(state.part, state.sentPermille);
        }
    }
}

static void dispatchProcessorOutput(const RcProcessorOutput& output, const RcMappingConfig& mapping,
                                     const RcTriggerBinding* triggers) {
    // Backbone: drive, unless this frame came from a receiver the drive
    // bindings do not read (#389)
    if (output.submitDrive) {
        if ((output.backbone.driveSpeed != 0 || output.backbone.driveSteer != 0) &&
            !output.stationaryLockedByTrigger) {
            commandedSetStationary(false, SRC_SBUS);
        }
        rcDispatchDrive(output.backbone.driveSpeed, output.backbone.driveSteer);
    }
    taskENTER_CRITICAL(&robotStateMux);
    robotState.rcDriveAwaitingCentre = output.driveAwaitingCentre;
    taskEXIT_CRITICAL(&robotStateMux);

    // Backbone: dome (filtered raw value, re-calibrated)
    rcDispatchDome(output.domeRawFiltered, mapping, output.domeFiltered);

    // Backbone: audio trigger
    rcDispatchAudioTrigger(output.backbone.audioTrigger);

    // Backbone: servo commands, arm1 and arm2 being the board's first two
    // Outputs, sent by their addresses
    auto dispatchServo = [](RcServoCommand cmd, uint8_t boardIndex) {
        if (cmd == RC_SERVO_NO_CHANGE) return;
        ServoCommandType servoType = SERVO_CMD_POSITION;
        uint16_t positionUs = SERVO_PULSE_NEUTRAL_US;
        if (cmd == RC_SERVO_OPEN)    servoType = SERVO_CMD_OPEN;
        else if (cmd == RC_SERVO_CLOSE) servoType = SERVO_CMD_CLOSE;
        ServoCommand servoCmd = {};
        servoCmd.output = boardOutputAddress(boardIndex);
        servoCmd.type = servoType;
        servoCmd.positionUs = positionUs;
        servoCmd.source = SRC_SBUS;
        if (xQueueSend(servoCmdQueue, &servoCmd, 0) != pdTRUE) {
            logQueueDrop(QUEUE_SERVO_CMD, "servo command");
        }
    };
    dispatchServo(output.backbone.arm1Cmd, 0);
    dispatchServo(output.backbone.arm2Cmd, 1);

    // Tier 2 trigger results
    rcDispatchTriggerResults(output, triggers);

    // A cue pressed during a take lands in its sequence as a step (#442).
    for (size_t i = 0; i < RC_TRIGGER_MAX; ++i) {
        if (output.triggerPressed[i]) {
            takeOnCue(triggers[i].target, triggers[i].marcduinoPayload);
        }
    }

    // Puppet strings last, so a cue pressed this frame has the queue first
    dispatchPuppetStrings(output, triggers);
}

static constexpr uint32_t kOneShotEdgeDebounceMs = 120;
static constexpr uint8_t kSwitchEdgeConfirmFrames = 2;

static RcDispatchOutcome processTriggerAction(RobotActionId target, const char* payload,
                                              bool pressed, CommandSource src) {
    RcActionPayload ap = {};
    ap.target = target;
    ap.bindingPayload = payload;
    ap.pressed = pressed;
    ap.randomSeed = (uint32_t)esp_random();

    SpeedPresetId speedPresetActive = SpeedPresetId::Normal;
    configCacheReadRcActionContext(&ap.categories, &speedPresetActive);
    taskENTER_CRITICAL(&robotStateMux);
    ap.estopActive = robotState.estop;
    ap.currentSleepMode = robotState.sleepMode;
    ap.currentSpeedPreset = normalizeSpeedPresetId((uint8_t)speedPresetActive);
    taskEXIT_CRITICAL(&robotStateMux);

    RcActionResult res = rcDispatchAction(ap);

    // The target's own action legitimately produced nothing right now (e.g.
    // an unconfigured sound-category range, rcActionResultHasEffect()) -
    // report that honestly rather than dispatching nothing and calling it
    // "queued" (#220; docs/console-protocol.md s.3.3).
    if (!rcActionResultHasEffect(res)) {
        return RcDispatchOutcome::kBlockedByState;
    }

    // Dispatch audio, servo, dome, marcduino commands, attributed to src.
    RcDispatchOutcome outcome = rcDispatchSingleAction(res, src);

    // Handle system modes (estop, sleep, stationary, speed preset). estop
    // is unreachable here in practice: both existing callers (REST
    // /api/actions/test and the Console action executor, #220) refuse
    // SYSTEM_ACTION_ESTOP through evaluateActionTestGuard() before ever
    // reaching this function.
    if (res.triggerEstop) {
        failsafeTrigger(FailsafeLayer::ESTOP);
    }
    if (res.setSleep) {
        commandedSetSleep(res.newSleepMode, src);
        requestStatusBroadcastNow();
    }
    if (res.setStationary) {
        commandedSetStationary(res.newStationaryMode, src);
        // RCInputTask's own state, written here from whichever task the caller
        // is on. The Console and the REST test button reach this line; a
        // Reaction never does, which is how ReactionTask may call this door
        // without a lock: dispatchReactionAction() below refuses the one
        // action that sets it (#450).
        s_rcProcessor.stationaryLocked = res.newStationaryMode;
    }
    if (res.setSpeedPreset) {
        applySpeedPresetRuntime(res.newSpeedPreset);
    }

    return outcome;
}

RcDispatchOutcome dispatchRcTriggerActionTest(RobotActionId target, const char* payload,
                                              bool pressed, CommandSource src) {
    return processTriggerAction(target, payload, pressed, src);
}

// The door's third caller: a Reaction, fired by ReactionTask (ADR 0053, #450).
// The guard is here at the caller, as it is for the other two: what a Reaction
// may do is robotActionValidForReaction()'s to say (include/rc_action_types.h)
// - never the estop, and never the drive lock or the speed preset, so a
// Reaction changes nothing on the drive path and never writes
// s_rcProcessor.stationaryLocked above. A stored Reaction already passed this
// when it was saved; it is asked again because this is the last line before
// the action.
RcDispatchOutcome dispatchReactionAction(RobotActionId target, const char* payload, bool pressed) {
    if (!robotActionValidForReaction(target)) {
        return RcDispatchOutcome::kNotExecutable;
    }
    return processTriggerAction(target, payload, pressed, SRC_REACTION);
}

static void dispatchStandardPwmInputs(const RcInputActiveConfig& active) {
    uint32_t pulses[6] = {};
    RcMappingConfig cfg = rcGetMappingConfig(active);

    // Time-bounded pulse reading: limit total time spent to maintain ~20ms loop cadence
    const uint32_t startMs = millis();
    const uint32_t maxDurationMs = 15;  // Leave 5ms headroom for processing
    for (int i = 0; i < 6; i++) {
        if (!cfg.enableRc[i])
            continue;
        // Check time budget before each pulseIn to prevent exceeding loop cadence
        if (millis() - startMs >= maxDurationMs) {
            break;  // Skip remaining channels to maintain timing
        }
        pinMode(kRcPwmPins[i], INPUT);
        pulses[i] = pulseIn(kRcPwmPins[i], HIGH, 25000);
    }

    // Capture timestamp BEFORE storePwmDiagnostics updates it
    const uint32_t pwmCheckMs = millis();

    storePwmDiagnostics(pulses, cfg.enableRc);

    // PWM failsafe: check if we have recent valid PWM input before processing drive commands
    bool pwmSignalLost = false;
    const uint32_t signalTimeoutMs = configCacheSbusTimeoutMs();
    taskENTER_CRITICAL(&robotStateMux);
    pwmSignalLost = pwmSignalLostCheck(robotState.lastPwmMs, pwmCheckMs, signalTimeoutMs);
    taskEXIT_CRITICAL(&robotStateMux);

    if (pwmSignalLost) {
        // Skip drive command processing when PWM signal is lost or stale. A
        // lost signal is a commanded stop: the feet stop at once (#625).
        driveArbiterSubmitStop(DriveSource::RC, pwmCheckMs);
        return;
    }

    // Build channel snapshot from PWM pulses
    RcChannelSnapshot snap = {};
    snap.valid = true;
    snap.mode  = RC_INPUT_STANDARD_PWM;
    snap.source = RC_BINDING_PWM;
    for (int i = 0; i < 6; ++i) snap.channels[i] = (int16_t)pulses[i];

    RcProcessorInput& input = s_dispatchInput;
    buildRcProcessorConfig(active, &input.config);
    input.config.mapping.prevSoundPressed = s_rcProcessor.lastSoundPressed;
    // PWM mode has no Tier 2 SBUS triggers  --  clear count so processor skips the loop
    input.config.triggerCount = 0;
    input.channels     = snap;
    input.nowMs        = millis();
    input.randomSeed   = (uint32_t)esp_random();
    input.sourceFilter = RC_BINDING_PWM;

    rcInputProcessorTick(&s_rcProcessor, input, &s_dispatchOutput);
    dispatchProcessorOutput(s_dispatchOutput, input.config.mapping, input.config.triggers);
}

static void dispatchSbusBindingsForSource(const SbusData& data, RcBindingSource source,
                                          const RcInputActiveConfig& active) {
    // Build channel snapshot from SBUS frame
    RcChannelSnapshot snap = {};
    snap.valid = true;
    snap.mode  = static_cast<RcInputMode>(active.mode);
    for (int i = 0; i < 16; ++i) snap.channels[i] = data.ch[i];
    snap.channels[16] = data.ch17 ? 1811 : 172;
    snap.channels[17] = data.ch18 ? 1811 : 172;
    snap.source = source;

    RcProcessorInput& input = s_dispatchInput;
    buildRcProcessorConfig(active, &input.config);
    input.config.mapping.prevSoundPressed = s_rcProcessor.lastSoundPressed;
    input.channels     = snap;
    input.nowMs        = millis();
    input.randomSeed   = (uint32_t)esp_random();
    input.sourceFilter = source;
    // A puppet string lets go when the watchdog does (include/rc_puppet.h).
    input.puppetGapMs  = configCacheSbusTimeoutMs();

    rcInputProcessorTick(&s_rcProcessor, input, &s_dispatchOutput);
    dispatchProcessorOutput(s_dispatchOutput, input.config.mapping, input.config.triggers);
}


// -----------------------------------------------------------------------------
// rcInputTask()
// Handles all RC input modes: standard_pwm, single_sbus, dual_sbus.
// Polls receivers at ~200 Hz (5 ms delay); /api/rc reports each receiver's
// measured frame rate (the HotRC's is unmeasured, spec sheet Open Item 2).
// Implements Layer 1 (HW failsafe flag) and Layer 2 (SW watchdog) safety.
// Thread safety: all RobotState writes use taskENTER/EXIT_CRITICAL.
// -----------------------------------------------------------------------------
void rcInputTask(void* pvParameters) {
    // Register with TWDT unconditionally  --  this task feeds the watchdog
    // regardless of which RC mode is active or what channels are enabled.
    // Feed immediately after add: the add-to-first-feed window must stay empty
    // of anything that can stall (the first-iteration HWM log runs inside it,
    // #245 defect 1).
    esp_task_wdt_add(NULL);
    esp_task_wdt_reset();

    rcInputProcessorInit(&s_rcProcessor);
    rcInputStepInit(&s_rcStepState);
    // The boot hold starts set: no drive stick has been seen at centre yet.
    taskENTER_CRITICAL(&robotStateMux);
    robotState.rcDriveAwaitingCentre = true;
    taskEXIT_CRITICAL(&robotStateMux);

    RcInputActiveConfig active = {};
    configCacheReadActiveRcInput(&active);
    const RcInputMode rcInputMode = static_cast<RcInputMode>(active.mode);
    const bool useCh2 = active.useCh2;
    const RcInputStartupPlan startupPlan = rcInputStepStartupPlan(active);

    // A decoder setup() could not allocate stays off exactly as one whose RMT
    // channel would not start: its receiver is logged as disabled, and the
    // drive stays locked by the boot SBUS watchdog trigger (src/main.cpp).
    bool driveSbusEnabled = false;
    if (startupPlan.driveSbusEnabled && s_sbusDrive != nullptr) {
        bool useDriveSbus2 = (rcInputMode == RC_INPUT_SINGLE_SBUS) && useCh2;
        int sbusRxPin = useDriveSbus2 ? PIN_SBUS2_RX : PIN_SBUS1_RX;
        if (!s_sbusDrive->begin(sbusRxPin)) {
            PA_LOG_ERROR(TAG, "RMT init failed for SBUS1 GPIO%d", sbusRxPin);
        } else {
            driveSbusEnabled = true;
        }
    }

    bool domeSbusEnabled = false;
    if (startupPlan.domeSbusEnabled && s_sbusDome != nullptr) {
        if (!s_sbusDome->begin(PIN_SBUS2_RX)) {
            PA_LOG_ERROR(TAG, "RMT init failed for SBUS2 GPIO%d", PIN_SBUS2_RX);
        } else {
            domeSbusEnabled = true;
        }
    }

    const bool domeOutputActive = configCacheReadActiveDomeEnabled();
    const bool driveWatchdogEnabled = startupPlan.driveWatchdogSource != DriveWatchdogSource::NONE && driveSbusEnabled;

    if (rcInputMode == RC_INPUT_STANDARD_PWM) {
        PA_LOG_INFO(TAG, "started - standard_pwm mode, SBUS decoders inactive");
    } else if (rcInputMode == RC_INPUT_SINGLE_SBUS) {
        if (driveSbusEnabled) {
            int sbusRxPin = useCh2 ? PIN_SBUS2_RX : PIN_SBUS1_RX;
            PA_LOG_INFO(TAG, "started - single_sbus mode, SBUS1 on CH%d header GPIO%d active",
                        useCh2 ? 2 : 1, sbusRxPin);
        } else {
            PA_LOG_INFO(TAG, "started - single_sbus mode, SBUS1 on CH%d header disabled",
                        useCh2 ? 2 : 1);
        }
    } else {
        if (!driveSbusEnabled)
            PA_LOG_INFO(TAG, "started - dual_sbus mode, SBUS2 GPIO%d only (SBUS1 disabled)",
                        PIN_SBUS2_RX);
        else if (!domeSbusEnabled)
            PA_LOG_INFO(TAG, "started - dual_sbus mode, SBUS1 GPIO%d only (SBUS2 disabled)",
                        PIN_SBUS1_RX);
        else
            PA_LOG_INFO(TAG, "started - dual_sbus mode, SBUS1 GPIO%d + SBUS2 GPIO%d active",
                        PIN_SBUS1_RX, PIN_SBUS2_RX);
    }

    bool hwmLogged = false;

    uint32_t lastSbusDiagLogMs = 0;
    uint32_t lastRatePublishMs = 0;
    uint32_t lastDriveParseOk = 0;
    uint32_t lastDomeParseOk = 0;
    constexpr uint32_t kWatchdogDiagIntervalMs = 5000U;
    uint32_t lastSbus1WatchdogDiagMs = 0;
    uint32_t lastSbus2WatchdogDiagMs = 0;
    while (true) {
        if (!hwmLogged) {
            PA_LOG_DEBUG(TAG, "stack HWM: %u bytes free",
                         (unsigned)uxTaskGetStackHighWaterMark(NULL));
            hwmLogged = true;
        }

        // Handle PWM mode early exit (dispatch and delay)
        if (rcInputMode == RC_INPUT_STANDARD_PWM) {
            dispatchStandardPwmInputs(active);
            esp_task_wdt_reset();
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        // --- Drive receiver (SBUS1, on the CH2 header when single_sbus+useCh2) ---
        if (driveSbusEnabled && s_sbusDrive->read()) {
            SbusData data = s_sbusDrive->data();

            taskENTER_CRITICAL(&robotStateMux);
            for (int i = 0; i < 16; ++i) {
                robotState.rcSbus1Raw[i] = (uint16_t)data.ch[i];
            }
            robotState.rcSbus1Digital[0] = data.ch17;
            robotState.rcSbus1Digital[1] = data.ch18;
            bool hwFailsafeWasActive = robotState.sbusHwFailsafe;
            taskEXIT_CRITICAL(&robotStateMux);

            RcInputStepSbus1FrameInputs frameIn = {
                .failsafe = data.failsafe,
                .lostFrame = data.lost_frame,
                .hwFailsafeWasActive = hwFailsafeWasActive,
            };
            RcInputStepSbus1FrameActions frameOut = rcInputStepSbus1Frame(frameIn);
            if (frameOut.updateLastSbus1Ms) {
                taskENTER_CRITICAL(&robotStateMux);
                robotState.lastSbus1Ms = millis();
                taskEXIT_CRITICAL(&robotStateMux);
            }

            if (frameOut.triggerSbusHw) {
                failsafeTrigger(FailsafeLayer::SBUS_HW);
            }
            if (frameOut.logHwFailsafeAsserted) {
                PA_LOG_WARN(TAG, "SBUS1 hardware failsafe asserted");
            }
            if (frameOut.submitDriveZeroFrame) {
                driveArbiterSubmit(DriveSource::RC, 0, 0, millis());
            }
            if (frameOut.incrementLostFrameCount) {
                taskENTER_CRITICAL(&robotStateMux);
                robotState.sbus1LostFrameCount++;
                uint32_t lostCount = robotState.sbus1LostFrameCount;
                bool rcDebug = robotState.rcDebugMode;
                taskEXIT_CRITICAL(&robotStateMux);
                if (rcDebug && (lostCount % 100 == 0)) {
                    PA_LOG_DEBUG(TAG, "SBUS1 lost_frame count: %lu", (unsigned long)lostCount);
                }
            }
            if (frameOut.clearSbusHw) {
                failsafeClear(FailsafeLayer::SBUS_HW);
            }
            if (frameOut.clearSbusWatchdog) {
                failsafeClear(FailsafeLayer::SBUS_WATCHDOG);
            }
            if (frameOut.dispatchBindings) {
                dispatchSbusBindingsForSource(data, RC_BINDING_SBUS1, active);
            }
        }

        uint32_t nowMs = millis();
        uint32_t timeoutMs = 0;
        if (driveWatchdogEnabled || domeSbusEnabled) {
            timeoutMs = configCacheSbusTimeoutMs();
        }

        uint32_t lastSbus1 = 0;
        if (driveWatchdogEnabled) {
            taskENTER_CRITICAL(&robotStateMux);
            lastSbus1 = robotState.lastSbus1Ms;
            taskEXIT_CRITICAL(&robotStateMux);

            RcInputStepDriveWatchdogInputs stepDriveIn = {
                .driveDecoderInitialized = true,
                .source = startupPlan.driveWatchdogSource,
                .lastSbus1Ms = lastSbus1,
                .nowMs = nowMs,
                .timeoutMs = timeoutMs,
            };
            RcInputStepDriveWatchdogActions stepDriveOut =
                rcInputStepDriveWatchdog(&s_rcStepState, stepDriveIn);

            if (stepDriveOut.triggerSbusWatchdog) {
                failsafeTrigger(FailsafeLayer::SBUS_WATCHDOG);
                driveArbiterSubmit(DriveSource::RC, 0, 0, nowMs);
                PA_LOG_WARN(TAG, "drive watchdog fired - no clean frame for %lu ms (timeout=%lu ms)",
                            (unsigned long)(nowMs - lastSbus1), (unsigned long)timeoutMs);
                if ((uint32_t)(nowMs - lastSbus1WatchdogDiagMs) >= kWatchdogDiagIntervalMs) {
                    lastSbus1WatchdogDiagMs = nowMs;
                    taskENTER_CRITICAL(&robotStateMux);
                    bool rcDebug = robotState.rcDebugMode;
                    taskEXIT_CRITICAL(&robotStateMux);
                    if (rcDebug) {
                        SbusDecoderDebugStats driveStats = s_sbusDrive->debugStats();
                        PA_LOG_DEBUG(
                            TAG,
                            "drive watchdog decode stats: rx_done=%lu queued=%lu short=%lu "
                            "ok=%lu fail=%lu bitlow=%lu extract=%lu hdr=%lu ftr=%lu "
                            "last_ftr=0x%02x rearm=%lu syms(last=%lu max=%lu)",
                            (unsigned long)driveStats.rxDoneCount,
                            (unsigned long)driveStats.queuedCount,
                            (unsigned long)driveStats.shortDropCount,
                            (unsigned long)driveStats.parseOkCount,
                            (unsigned long)driveStats.parseFailCount,
                            (unsigned long)driveStats.bitCountLowCount,
                            (unsigned long)driveStats.extractFailCount,
                            (unsigned long)driveStats.headerMismatchCount,
                            (unsigned long)driveStats.footerMismatchCount,
                            (unsigned int)driveStats.lastRejectedFooter,
                            (unsigned long)driveStats.rearmFailCount,
                            (unsigned long)driveStats.lastSymbolCount,
                            (unsigned long)driveStats.maxSymbolCount);
                    }
                }
            }
            if (stepDriveOut.clearSbusWatchdog) {
                failsafeClear(FailsafeLayer::SBUS_WATCHDOG);
            }
            if (stepDriveOut.transition == SbusWatchdogTransition::JUST_RESTORED) {
                PA_LOG_INFO(TAG, "drive signal restored (SBUS1)");
            }
        }

        // --- Dome-spin receiver (SBUS #2) ---
        if (domeSbusEnabled && s_sbusDome->read()) {
            SbusData data = s_sbusDome->data();

            taskENTER_CRITICAL(&robotStateMux);
            bool wasSbus2HwFailsafe = robotState.sbus2HwFailsafe;
            taskEXIT_CRITICAL(&robotStateMux);

            RcInputStepSbus2FrameInputs frameIn = {
                .failsafe = data.failsafe,
                .lostFrame = data.lost_frame,
                .hwFailsafeWasActive = wasSbus2HwFailsafe,
            };
            RcInputStepSbus2FrameActions frameOut = rcInputStepSbus2Frame(frameIn);

            taskENTER_CRITICAL(&robotStateMux);
            if (frameOut.setSbus2HwFailsafe) {
                robotState.sbus2HwFailsafe = true;
            }
            if (frameOut.clearSbus2HwFailsafe) {
                robotState.sbus2HwFailsafe = false;
            }
            for (int i = 0; i < 16; ++i) {
                robotState.rcSbus2Raw[i] = (uint16_t)data.ch[i];
            }
            robotState.rcSbus2Digital[0] = data.ch17;
            robotState.rcSbus2Digital[1] = data.ch18;
            if (frameOut.incrementLostFrameCount) {
                robotState.sbus2LostFrameCount++;
            }
            if (frameOut.updateLastSbus2Ms) {
                robotState.lastSbus2Ms = millis();
            }
            taskEXIT_CRITICAL(&robotStateMux);

            if (frameOut.logHwFailsafeAsserted) {
                PA_LOG_WARN(TAG, "SBUS2 hardware failsafe asserted");
            }
            if (frameOut.dispatchBindings) {
                dispatchSbusBindingsForSource(data, RC_BINDING_SBUS2, active);
            }
        }

        uint32_t lastSbus2 = 0;
        if (domeSbusEnabled) {
            taskENTER_CRITICAL(&robotStateMux);
            lastSbus2 = robotState.lastSbus2Ms;
            taskEXIT_CRITICAL(&robotStateMux);

            RcInputStepSbus2WatchdogInputs stepSbus2In = {
                .domeSbusInitialized = true,
                .lastSbus2Ms = lastSbus2,
                .nowMs = nowMs,
                .timeoutMs = timeoutMs,
            };
            RcInputStepSbus2WatchdogActions stepSbus2Out =
                rcInputStepSbus2Watchdog(&s_rcStepState, stepSbus2In);

            if (stepSbus2Out.setSbus2SignalLost) {
                taskENTER_CRITICAL(&robotStateMux);
                recordFailsafeTriggerLocked(FS_SBUS2_TIMEOUT, nowMs);
                robotState.sbus2SignalLost = true;
                taskEXIT_CRITICAL(&robotStateMux);
                PA_LOG_WARN(TAG, "SBUS2 watchdog fired - dome signal lost");
                if ((uint32_t)(nowMs - lastSbus2WatchdogDiagMs) >= kWatchdogDiagIntervalMs) {
                    lastSbus2WatchdogDiagMs = nowMs;
                    taskENTER_CRITICAL(&robotStateMux);
                    bool rcDebug = robotState.rcDebugMode;
                    taskEXIT_CRITICAL(&robotStateMux);
                    if (rcDebug) {
                        SbusDecoderDebugStats domeStats = s_sbusDome->debugStats();
                        PA_LOG_DEBUG(
                            TAG,
                            "SBUS2 watchdog decode stats: rx_done=%lu queued=%lu short=%lu "
                            "ok=%lu fail=%lu bitlow=%lu extract=%lu hdr=%lu ftr=%lu "
                            "last_ftr=0x%02x rearm=%lu syms(last=%lu max=%lu)",
                            (unsigned long)domeStats.rxDoneCount,
                            (unsigned long)domeStats.queuedCount,
                            (unsigned long)domeStats.shortDropCount,
                            (unsigned long)domeStats.parseOkCount,
                            (unsigned long)domeStats.parseFailCount,
                            (unsigned long)domeStats.bitCountLowCount,
                            (unsigned long)domeStats.extractFailCount,
                            (unsigned long)domeStats.headerMismatchCount,
                            (unsigned long)domeStats.footerMismatchCount,
                            (unsigned int)domeStats.lastRejectedFooter,
                            (unsigned long)domeStats.rearmFailCount,
                            (unsigned long)domeStats.lastSymbolCount,
                            (unsigned long)domeStats.maxSymbolCount);
                    }
                }
            }
            if (stepSbus2Out.shouldStopDome && domeOutputActive) {
                DomeRotationCommand stopCmd = {};
                stopCmd.speed = 0.0f;
                stopCmd.source = SRC_INTERNAL;
                stopCmd.timestampMs = nowMs;
                xQueueSend(domeRotationCmdQueue, &stopCmd, 0);
            }
            if (stepSbus2Out.clearSbus2SignalLost) {
                taskENTER_CRITICAL(&robotStateMux);
                robotState.sbus2SignalLost = false;
                taskEXIT_CRITICAL(&robotStateMux);
            }
            if (stepSbus2Out.transition == SbusWatchdogTransition::JUST_RESTORED) {
                PA_LOG_INFO(TAG, "SBUS2 signal restored");
            }
        }

        if ((driveSbusEnabled || domeSbusEnabled) &&
            (uint32_t)(nowMs - lastRatePublishMs) >= 1000U) {
            lastRatePublishMs = nowMs;
            publishReceiverRates(driveSbusEnabled ? s_sbusDrive : nullptr,
                                 domeSbusEnabled ? s_sbusDome : nullptr, &lastDriveParseOk,
                                 &lastDomeParseOk);
        }

        if ((driveSbusEnabled || domeSbusEnabled) &&
            (uint32_t)(nowMs - lastSbusDiagLogMs) >= 2000U) {
            lastSbusDiagLogMs = nowMs;
            bool waitingDrive = driveWatchdogEnabled && lastSbus1 == 0;
            bool waitingDome = domeSbusEnabled && (lastSbus2 == 0);
            if (waitingDrive || waitingDome) {
                taskENTER_CRITICAL(&robotStateMux);
                bool rcDebug = robotState.rcDebugMode;
                taskEXIT_CRITICAL(&robotStateMux);
                if (waitingDrive) {
                    PA_LOG_INFO(TAG, "drive (SBUS1) waiting for first frame");
                }
                if (waitingDome)
                    PA_LOG_INFO(TAG, "SBUS2 waiting for first frame");
                if (rcDebug) {
                    // Each receiver's stats only while it is waiting: waiting
                    // implies it started, so its decoder exists.
                    if (waitingDrive) {
                        SbusDecoderDebugStats driveStats = s_sbusDrive->debugStats();
                        PA_LOG_DEBUG(TAG,
                                     "SBUS1 decode stats: rx_done=%lu queued=%lu short=%lu ok=%lu "
                                     "fail=%lu bitlow=%lu extract=%lu hdr=%lu ftr=%lu "
                                     "last_ftr=0x%02x rearm=%lu syms(last=%lu max=%lu)",
                                     (unsigned long)driveStats.rxDoneCount,
                                     (unsigned long)driveStats.queuedCount,
                                     (unsigned long)driveStats.shortDropCount,
                                     (unsigned long)driveStats.parseOkCount,
                                     (unsigned long)driveStats.parseFailCount,
                                     (unsigned long)driveStats.bitCountLowCount,
                                     (unsigned long)driveStats.extractFailCount,
                                     (unsigned long)driveStats.headerMismatchCount,
                                     (unsigned long)driveStats.footerMismatchCount,
                                     (unsigned int)driveStats.lastRejectedFooter,
                                     (unsigned long)driveStats.rearmFailCount,
                                     (unsigned long)driveStats.lastSymbolCount,
                                     (unsigned long)driveStats.maxSymbolCount);
                    }
                    if (waitingDome) {
                        SbusDecoderDebugStats domeStats = s_sbusDome->debugStats();
                        PA_LOG_DEBUG(TAG,
                                     "SBUS2 decode stats: rx_done=%lu queued=%lu short=%lu ok=%lu "
                                     "fail=%lu bitlow=%lu extract=%lu hdr=%lu ftr=%lu "
                                     "last_ftr=0x%02x rearm=%lu syms(last=%lu max=%lu)",
                                     (unsigned long)domeStats.rxDoneCount,
                                     (unsigned long)domeStats.queuedCount,
                                     (unsigned long)domeStats.shortDropCount,
                                     (unsigned long)domeStats.parseOkCount,
                                     (unsigned long)domeStats.parseFailCount,
                                     (unsigned long)domeStats.bitCountLowCount,
                                     (unsigned long)domeStats.extractFailCount,
                                     (unsigned long)domeStats.headerMismatchCount,
                                     (unsigned long)domeStats.footerMismatchCount,
                                     (unsigned int)domeStats.lastRejectedFooter,
                                     (unsigned long)domeStats.rearmFailCount,
                                     (unsigned long)domeStats.lastSymbolCount,
                                     (unsigned long)domeStats.maxSymbolCount);
                    }
                }
            }
        }

        // A take closes its quantum, and stops at its bound or on the
        // estop, every iteration: with frames or without (include/take.h).
        if (takeSeedWanted()) {
            seedTakeFromStrings();
        }
        takeOnLoop(millis());

        // Feed Task Watchdog Timer
        esp_task_wdt_reset();

        // ~200 Hz poll rate: at least twice per frame for any SBUS frame period
        // of 10 ms or more
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
