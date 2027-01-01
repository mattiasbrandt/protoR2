// =============================================================================
// src/drivers/dome_rx_parser.cpp
//
// Marcduino command parser implementation.
//
// Architecture decision:
// - Body-side Marcduino handling is intentionally implemented in-repo (plain
//   parsing), not via Reeltwo/Marcduino runtime libraries.
// - Reason: body firmware only needs a bounded subset with deterministic routing
//   to local queues and safety gates (estop, feature toggles, non-blocking sends).
// - Scope: this parser handles the protoR2 body-owned subset and explicitly
//   ignores/delegates unsupported prefixes by topology design.
//
// Reference sources:
// - docs/goal.md (body-vs-dome ownership and routing)
// - docs/commands.md (command surface inventory)
//
// Testing strategy:
// - Pure mapping/conversion helpers are split into marcduino_helpers.h and
//   covered by native tests under test/test_native/test_marcduino_helpers/.
// =============================================================================

#include "dome_rx_parser.h"

#include <string.h>

#include "audio_task.h"
#include "commanded_modes.h"
#include "ledc_pwm.h"
#include "logging.h"
#include "marcduino_helpers.h"
#include "queue_drop_tracker.h"
#include "robot_state.h"
#include "sequence_dispatcher.h"  // :SE30..:SE36 start as Factory Sequences
#include "web_server.h"

static const char* TAG = "MARCDUINO";

// -----------------------------------------------------------------------------
// handlePanelCommand()
// :OPnn / :CLnn / :OFnn / :MVnnvvvv on a body Output. The number is read by
// marcduino_panel_command_output(), over the same marcduino_panel_command_arm_id()
// reading the ownership resolver takes (include/marcduino_ownership.h), so a
// line routed here is one this handler can place, and it goes out as that
// board Output's address.
//
// :OF is a flutter, a Move Shape the body models (ADR 0049): the Part on that
// Output swings between its closed end and its full throw for
// MARCDUINO_BODY_FLUTTER_MS and ends closed. The line is not performed here.
// It runs on whichever task read it, so it hands the Output and the length to
// the Sequence Coordinator (sequenceFlutterRequest()), whose flutter run
// performs it like a Body Step's flutter: each leg at the Output's own Motion
// Profile, the Cadence Floor between Outputs (include/sequence_flutter.h,
// #453). "Applied" therefore says the flutter was asked for; an Output with no
// Part on it, or a halt that lands first, is the Coordinator's to report.
// -----------------------------------------------------------------------------

// How long a body-owned `:OFnn` shakes. The line carries no length, so it is
// stated here: two seconds, at full throw (operator, 2026-10-02 on #453).
static const uint16_t MARCDUINO_BODY_FLUTTER_MS = 2000;

// Out of line so the log's 256 B line buffer is not in handlePanelCommand()'s
// frame under logQueueDrop() and sequenceFlutterRequest(), on the action door's
// chain for RCInputTask and ReactionTask (#490).
static __attribute__((noinline)) void logPanel(const char* cmd, bool heldByEstop) {
    if (heldByEstop) {
        PA_LOG_WARN(TAG, "[SERVO] panel command rejected - estop active");
    } else {
        PA_LOG_INFO(TAG, "[SERVO] panel command: %s", cmd);
    }
}

// Out of line for the same reason: executeMarcduinoBodyCommand() sits above
// both handlers on that chain (#490).
static __attribute__((noinline)) void logBodyHash(bool heartbeat, bool syncSleep) {
    if (heartbeat) {
        PA_LOG_DEBUG(TAG, "[HB] body heartbeat echo ignored");
    } else {
        PA_LOG_INFO(TAG, "[SYSTEM] sleep sync from dome: %s", syncSleep ? "sleep" : "wake");
    }
}

MarcduinoBodyOutcome handlePanelCommand(const char* cmd) {
    const ServoOutputAddress output = marcduino_panel_command_output(cmd);
    if (output == SERVO_OUTPUT_NONE) {
        return MarcduinoBodyOutcome::NotHandled;
    }

    taskENTER_CRITICAL(&robotStateMux);
    bool estop = robotState.estop;
    taskEXIT_CRITICAL(&robotStateMux);

    if (estop) {
        logPanel(cmd, true);
        return MarcduinoBodyOutcome::BlockedByEstop;
    }

    if (strncmp(cmd, ":OF", 3) == 0) {
        sequenceFlutterRequest(output, MARCDUINO_BODY_FLUTTER_MS);
        logPanel(cmd, false);
        return MarcduinoBodyOutcome::Applied;
    }

    ServoCommand servoCmd = {};
    servoCmd.source = SRC_INTERNAL;
    servoCmd.output = output;

    if (strncmp(cmd, ":OP", 3) == 0) {
        servoCmd.type = SERVO_CMD_OPEN;
    } else if (strncmp(cmd, ":CL", 3) == 0) {
        servoCmd.type = SERVO_CMD_CLOSE;
    } else {
        // :MV - marcduino_panel_command_arm_id() admits no fourth head.
        // marcduino_panel_command_well_formed() has already required a value
        // of digits after the two-digit number.
        servoCmd.type = SERVO_CMD_POSITION;
        servoCmd.positionUs = marcduino_mv_value_to_pulse_us(atoi(cmd + 5));
    }

    if (xQueueSend(servoCmdQueue, &servoCmd, 0) != pdTRUE) {
        logQueueDrop(QUEUE_SERVO_CMD, "servo panel command");
        return MarcduinoBodyOutcome::QueueFull;
    }
    logPanel(cmd, false);
    return MarcduinoBodyOutcome::Applied;
}

// -----------------------------------------------------------------------------
// handleSequenceCommand()
// Parse Marcduino sequence commands for body-owned behavior.
//
// Direct body sequence IDs: :SE30-:SE36
// Full-droid sequence IDs:  :SE01-:SE09, :SE15, :SE16 (the body half, from
//                           marcduino_full_droid_body_actions(); the dome half
//                           is the router's to forward, never this handler's)
//
// A body sequence is a Factory Sequence built from Body Steps (ADR 0049), so it
// starts through the Sequence Coordinator under its DM:SE<nn> name rather than
// as a command to ServoTask.
//
// A full-droid half that could do nothing at all - no audio in it, and its body
// routine held by estop - answers BlockedByEstop; one that played its audio
// with the routine held answers Applied, as the RC droid_seq_* tokens do.
//
// Its log lines are out of line (the four helpers below): inline, their 256 B
// line buffer sat in this frame under sequenceStart() and audioQueueDollar(), on
// the action door's chain for RCInputTask and ReactionTask (#490).
// -----------------------------------------------------------------------------
static __attribute__((noinline)) void logSeqAudioDropped(const char* audioCmd) {
    PA_LOG_WARN(TAG, "[AUDIO] queue full, dropped: %s", audioCmd);
}

static __attribute__((noinline)) void logSeqHeldByEstop() {
    PA_LOG_WARN(TAG, "[SEQ] body routine rejected - estop active");
}

static __attribute__((noinline)) void logSeqNotStarted(int bodySeqId) {
    PA_LOG_WARN(TAG, "[SEQ] body routine :SE%02d not started - sequence queue full", bodySeqId);
}

static __attribute__((noinline)) void logSeqOutcome(int seqId, const char* audioCmd,
                                                    int queuedSeqId) {
    PA_LOG_INFO(TAG, "[MARCDUINO] SE%02d -> audio=%s seq=%d", seqId,
                audioCmd != nullptr ? audioCmd : "none", queuedSeqId);
}

MarcduinoBodyOutcome handleSequenceCommand(const char* cmd) {
    if (cmd[0] != ':' || cmd[1] != 'S' || cmd[2] != 'E') {
        return MarcduinoBodyOutcome::NotHandled;
    }

    const int seqId = atoi(cmd + 3);
    FullDroidBodyAction bodyAction{nullptr, -1};

    if (marcduino_sequence_id_valid(seqId)) {
        bodyAction.bodySeqId = seqId;
    } else {
        bodyAction = marcduino_full_droid_body_actions(seqId);
        if (bodyAction.audioDollarCmd == nullptr && bodyAction.bodySeqId < 0) {
            return MarcduinoBodyOutcome::NotHandled;
        }
    }

    bool acted = false;
    bool queueFull = false;
    bool heldByEstop = false;
    if (bodyAction.audioDollarCmd != nullptr) {
        if (audioQueueDollar(bodyAction.audioDollarCmd, SRC_INTERNAL)) {
            acted = true;
        } else {
            logSeqAudioDropped(bodyAction.audioDollarCmd);
            queueFull = true;
        }
    }

    int queuedSeqId = -1;
    if (bodyAction.bodySeqId >= 30) {
        if (!marcduino_sequence_id_valid(bodyAction.bodySeqId)) {
            return MarcduinoBodyOutcome::NotHandled;
        }

        taskENTER_CRITICAL(&robotStateMux);
        bool estop = robotState.estop;
        taskEXIT_CRITICAL(&robotStateMux);

        if (estop) {
            logSeqHeldByEstop();
            heldByEstop = true;
        } else if (!sequenceStart(sequenceBodyRoutineName(bodyAction.bodySeqId), SRC_INTERNAL)) {
            logSeqNotStarted(bodyAction.bodySeqId);
            queueFull = true;
        } else {
            acted = true;
            queuedSeqId = bodyAction.bodySeqId;
        }
    }

    logSeqOutcome(seqId, bodyAction.audioDollarCmd, queuedSeqId);
    if (queueFull) {
        return MarcduinoBodyOutcome::QueueFull;
    }
    if (!acted && heldByEstop) {
        return MarcduinoBodyOutcome::BlockedByEstop;
    }
    return MarcduinoBodyOutcome::Applied;
}

// -----------------------------------------------------------------------------
// executeMarcduinoBodyCommand()
// The body's half of a builder's line, once the router has decided the body
// owns it. ':' and '#' only - '$' and the raw families never reach it.
// -----------------------------------------------------------------------------
MarcduinoBodyOutcome executeMarcduinoBodyCommand(const char* line) {
    if (!line || line[0] == '\0')
        return MarcduinoBodyOutcome::NotHandled;

    if (line[0] == ':') {
        if (line[1] == 'S' && line[2] == 'E') {
            return handleSequenceCommand(line);
        }
        return handlePanelCommand(line);
    }

    if (line[0] == '#') {
        if (!marcduino_is_body_hash_command(line)) {
            return MarcduinoBodyOutcome::NotHandled;
        }
        if (domeLinkHeadIs(line, kDomeLinkHeadPaHb)) {
            logBodyHash(true, false);
            return MarcduinoBodyOutcome::Applied;
        }
        if (domeLinkHeadIs(line, kDomeLinkHeadApSt)) {
            // The dome's Stop, from a builder's line: the same non-latching
            // stop as POST /api/seq/stop. The dome's own arrives through
            // domeLinkRxLine() (include/dome_link_rx.h), which runs the same.
            sequenceStopRequest();
            return MarcduinoBodyOutcome::Applied;
        }
        if (domeLinkHeadIs(line, kDomeLinkHeadApWf)) {
            // Only the dome's own answer on the slip ring gives a WiFi share
            // its outcome (domeLinkRxLine()); a builder's is taken and
            // changes nothing.
            return MarcduinoBodyOutcome::Applied;
        }
        const bool syncSleep = domeLinkHeadIs(line, "#APSL");
        if (commandedSetSleep(syncSleep, SRC_INTERNAL)) {
            requestStatusBroadcastNow();
            logBodyHash(false, syncSleep);
        }
        return MarcduinoBodyOutcome::Applied;
    }

    return MarcduinoBodyOutcome::NotHandled;
}

// -----------------------------------------------------------------------------
// parseMarcduinoCommand()
// Main entry point  --  parse and dispatch Marcduino command.
// -----------------------------------------------------------------------------
bool parseMarcduinoCommand(const char* line) {
    if (!line || line[0] == '\0')
        return false;

    switch (line[0]) {
        case ':':
        case '#': {
            // Panel, sequence or '#' line. Held by estop reads as not handled,
            // as it always has here; a queue that refused still recognised it.
            const MarcduinoBodyOutcome outcome = executeMarcduinoBodyCommand(line);
            if (outcome == MarcduinoBodyOutcome::NotHandled && line[0] == '#') {
                PA_LOG_DEBUG(TAG, "[CONFIG] unhandled body command: %s", line);
            }
            return outcome == MarcduinoBodyOutcome::Applied ||
                   outcome == MarcduinoBodyOutcome::QueueFull;
        }

        case '$':
            // Route to AudioTask queue (non-blocking). The queue send will fail
            // gracefully if the queue is full  --  queueOverflowCount is incremented
            // by audioQueueDollar() in that case.
            if (!audioQueueDollar(line, SRC_INTERNAL)) {
                PA_LOG_WARN(TAG, "[AUDIO] queue full, dropped: %s", line);
            } else {
                PA_LOG_DEBUG(TAG, "[AUDIO] queued: %s", line);
            }
            return true;

        case '@':
            PA_LOG_DEBUG(TAG, "Display/logics command deferred to dome link: %s", line);
            return false;

        case '*':
            PA_LOG_DEBUG(TAG, "Holo projector command deferred to dome link: %s", line);
            return false;

        case '%':
            PA_LOG_DEBUG(TAG, "Slave-out command deferred to dome link: %s", line);
            return false;

        case '&':
            PA_LOG_DEBUG(TAG, "Marcduino I2C command not applicable to body controller: %s", line);
            return false;

        case '!':
            PA_LOG_DEBUG(TAG, "Marcduino custom extension not applicable to body controller: %s",
                         line);
            return false;

        default:
            PA_LOG_DEBUG(TAG, "Unknown Marcduino prefix ignored: %s", line);
            return false;
    }
}
