// =============================================================================
// include/console_direct_action_dome.h
//
// Controller Console direct-action executors - dome domain (#259): the
// dome.action.* rows the firmware already implements but that neither
// ACTION_REGISTRY[] fallback path (consoleExecuteCommand()'s CONSOLE_OP_ACTION
// case, src/console/console_module.cpp) nor #221's Marcduino-payload carve-out
// (consoleExecuteAction()) can reach. #257 split the executor table into five
// per-domain headers; dome was not among them because no dome.action.* row
// was wired at that point - this file and its cascade entry are what closes
// that gap.
//
// Six of dome's 21 dome.action.* rows are wired below, and four more landed
// later with their routes (dome.action.pose-sequence, #440;
// dome.action.front-is-here and dome.action.go-home, #445;
// dome.action.share-wifi, #639). The rest already
// dispatch through the existing ACTION_REGISTRY[] fallback with no direct
// executor needed (verified with a temporary diagnostic sweep before writing
// this file, not assumed):
//   - dome.action.set-speed: analog (robotActionIsAnalog(DOME_ACTION_SPEED)),
//     so consoleExecuteCommand()'s guard already answers
//     CONSOLE_REASON_NOT_EXECUTABLE - the same "RC-only axis, no direct
//     executor" precedent drive.action.speed/steer set (include/
//     console_direct_action_drive.h never wires them either).
//   - dome.action.marcduino-sequence / dome.action.marcduino-command: the two
//     payload-needing targets consoleExecuteAction() already validates and
//     dispatches inline (see that function's own header comment,
//     src/console/console_module.cpp) - #221 landed these, not this ticket.
//   - the 11 dome.action.droid-sequence-* rows (SE01-SE16, minus SE10-14
//     which are moods, not droid sequences): none of them is analog or
//     payload-needing (robotActionNeedsPayload() only names the two Marcduino
//     targets and dome.action.dome-sequence), so evaluateActionTestGuard()
//     already allows them through dispatchRcTriggerActionTest() - the same
//     guard+dispatch core POST /api/actions/test uses.
//
// One row, dome.action.save-sequence, is never on the Console: its registry row
// declares it `console: excluded: file-transfer`, so it answers
// CONSOLE_REASON_NOT_ON_CONSOLE before dispatch reaches this file (#474). Its
// REST body (POST /api/seq, a full Learned Sequence JSON v1 document up to
// SEQ_FILE_MAX_BYTES with a steps array) is exactly the "document/bulk
// transfer" #206 names out of scope - the Console's one-line key=value
// argument grammar (docs/console-protocol.md s.1.2) has no shape for an
// arbitrarily large JSON body.
//
// dome.action.sequence-stop's dangling-Learned-Sequence-binding report (the
// analogous field on dome.action.delete-sequence's REST sibling,
// handleSeqDelete(), src/web/api_seq.cpp) is likewise not reproduced here:
// docs/console-protocol.md s.3.1 defines `result` as "the whole answer to an
// action ... in one record" and reserves `begin`/`item`/`end` for queries -
// turning an action into a multi-item response would be inventing a new use
// of an existing shape the protocol document does not sanction, not reusing
// one. dome.action.delete-sequence answers ok/applied or err/invalid only;
// an operator who needs the dangling-binding detail still has the REST route.
//
// HEADER-ONLY DELIBERATELY - see include/console_direct_action_system.h's
// header comment for the full reasoning (native's fenced build_src_filter
// allowlist has no room for a new src/console/*.cpp here) and for why
// `static`, not `inline`, is the right linkage given this header has exactly
// one includer.
//
// NOT a standalone compilation unit: #include'd from src/console/
// console_module.cpp only, at the point these executors would have lived had
// #257 found any dome.action.* row wired, so their bodies can see that
// file's own `static` consoleEmitArgFailure() and consoleCommandSourceFor()
// by ordinary same-translation-unit visibility. Not included, and must not
// be included, from anywhere else.
// =============================================================================
#pragma once

#include <string.h>

#include "console_direct_action_types.h"  // ConsoleDirectActionExecutorFn/Entry
#include "console_module.h"               // ConsoleCommandSource, ConsoleRecordSink
#include "console_args.h"                 // ConsoleArgs, consoleArgsFind(), schema validation
#include "console_catalog.h"              // ConsoleCatalogEntry, consoleCatalogFindByName()
#include "robot_state.h"                  // robotState, robotStateMux
#include "dome_link.h"                    // domeQueueTx(), DomeTxCmd sizing (dome_link.h)
#include "sequence_dispatcher.h"          // sequenceStart(), sequenceRunRefusalNow(), sequencePoseRequest()
#include "sequence_pose.h"                // sequencePoseRefusal()
#include "api_dome.h"                     // domeWifiSharePress()
#include "api_drive.h"                    // executeManualCommand()
#include "api_servo.h"                    // servoOutputUndriven()
#include "marcduino_helpers.h"            // marcduino_panel_command_output()
#include "seq_store.h"                    // seqStoreDelete()
#include "seq_store_index.h"              // seqStoreIndexFind()

// dome.action.send-command: command=<marcduino line or keyword>, the same
// single form field POST /api/manual-command reads (handleManualCommandPost(),
// src/web/api_system.cpp) before handing it to executeManualCommand()
// (src/web/api_drive.cpp) - the SAME dispatch core, reused verbatim rather
// than reimplemented, so every branch it owns ($/audio, :#/Command Ownership,
// */@/%/&!/dome-forward, and the keyword commands) stays in that one place.
// The rate limit handleManualCommandPost() applies (10/s) is an HTTP-abuse
// guard, not one of this ticket's five safety guards (estop, stationary/
// sleep, component availability, queue limits, validation) and no other
// direct executor in this module reproduces a REST endpoint's rate limit
// either - not reproduced here. The sleep hold is one of the five, and
// executeManualCommand() answers it (blocked-by-state).
static void consoleExecuteDomeSendCommand(uint32_t requestId, const char* operationName,
                                          const ConsoleArgs& args, ConsoleCommandSource source,
                                          const ConsoleRecordSink* sink) {
    (void)source;
    const char* badKey = nullptr;
    for (size_t i = 0; i < args.count; ++i) {
        if (strcmp(args.items[i].key, "command") != 0) {
            badKey = args.items[i].key;
            break;
        }
    }
    if (badKey != nullptr) {
        consoleEmitArgFailure(requestId, operationName, badKey, CONSOLE_REASON_UNKNOWN_ARGUMENT, sink);
        return;
    }
    const char* command = consoleArgsFind(args, "command");
    if (command == nullptr || command[0] == '\0') {
        consoleEmitArgFailure(requestId, operationName, "command", CONSOLE_REASON_MISSING_ARGUMENT,
                              sink);
        return;
    }

    const ManualCommandResult result = executeManualCommand(command);
    if (result == ManualCommandResult::Unsupported) {
        // Matches handleManualCommandPost()'s own single failure shape
        // (400 "unsupported command") - executeManualCommand() answers
        // Unsupported for every rejecting branch it owns, so an
        // audio-queue-full $ command and a genuinely unrecognized keyword
        // answer the same way on both the REST route and here; that
        // conflation is pre-existing in the reused core, not introduced by
        // this executor.
        consoleEmitArgFailure(requestId, operationName, "command", CONSOLE_REASON_OUT_OF_RANGE, sink);
        return;
    }
    if (result == ManualCommandResult::ShadowedModeKeyword) {
        // "#st"/"#sm" (#379): the '#' prefix hands the line to the Marcduino
        // body parser, which matches neither, so no mode ever changed -- the
        // same refusal POST /api/manual-command answers as a 400, reached
        // through the same dispatch core and therefore answered here too
        // rather than falling through to the ok record below.
        //
        // A result record carries no free text (ConsoleRecordSink,
        // include/console_module.h) and the Reason set is fixed (ADR 0036),
        // so the reason is the value one: OUT_OF_RANGE, exactly what this
        // executor already answers for a command value the core will not run.
        // The next move on this transport is system.action.set-mode, which is
        // the same capability POST /api/mode exposes.
        consoleEmitArgFailure(requestId, operationName, "command", CONSOLE_REASON_OUT_OF_RANGE,
                              sink);
        return;
    }
    if (result == ManualCommandResult::SaveFailed) {
        // A command that applied but whose config save did not reach flash
        // (#376). Read from consoleExecuteDirectSetMode()
        // (include/console_direct_action_system.h), which answers the identical
        // outcome for the identical operation over system.action.set-mode: the
        // command ran, the store did not, and that is an internal error rather
        // than anything the caller got wrong. Nothing produces SaveFailed
        // today; include/api_drive.h says why it is answered anyway.
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_INTERNAL_ERROR,
                                CONSOLE_REASON_NONE);
        }
        return;
    }

    if (result == ManualCommandResult::BankNotFitted ||
        result == ManualCommandResult::BankSoundMissing ||
        result == ManualCommandResult::LineTooLong) {
        // $8nn with no bank 8 on the fitted module, $800, or a line longer
        // than the dome TX buffer: the command value is one this droid cannot
        // run, which is what OUT_OF_RANGE on this key already answers for the
        // core's other refusals of the line itself.
        consoleEmitArgFailure(requestId, operationName, "command", CONSOLE_REASON_OUT_OF_RANGE,
                              sink);
        return;
    }
    if (result == ManualCommandResult::OutputUndriven) {
        // The detail and reason the servo.action.* rows refuse the same Output
        // with (consoleRefusedWhileUndriven(), include/
        // console_direct_action_servo.h): the reason alone cannot say whether a
        // restart or Wiring is what would drive it.
        char undriven[96] = {};
        servoOutputUndriven(marcduino_panel_command_output(command), undriven, sizeof(undriven));
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, operationName);
        }
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "detail", undriven);
        }
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_UNAVAILABLE,
                              CONSOLE_REASON_COMPONENT_DISABLED);
        }
        return;
    }

    // The rest map onto the fixed Reason set (ADR 0036). A forward answers
    // queued, never applied: handed on, and what the dome does with it is the
    // dome's to report (ADR 0055).
    ConsoleStatus status = CONSOLE_STATUS_ERR;
    ConsoleOutcome outcome = CONSOLE_OUTCOME_INTERNAL_ERROR;
    ConsoleReason reason = CONSOLE_REASON_NONE;
    switch (result) {
        case ManualCommandResult::Applied:
            status = CONSOLE_STATUS_OK;
            outcome = CONSOLE_OUTCOME_APPLIED;
            break;
        case ManualCommandResult::Forwarded:
            status = CONSOLE_STATUS_OK;
            outcome = CONSOLE_OUTCOME_QUEUED;
            break;
        case ManualCommandResult::DomeLinkDown:
        case ManualCommandResult::SoundCatalogBusy:
            outcome = CONSOLE_OUTCOME_UNAVAILABLE;
            reason = CONSOLE_REASON_TEMPORARILY_UNAVAILABLE;
            break;
        case ManualCommandResult::DomeQueueFull:
        case ManualCommandResult::QueueFull:
            outcome = CONSOLE_OUTCOME_QUEUE_FULL;
            reason = CONSOLE_REASON_QUEUE_FULL;
            break;
        case ManualCommandResult::BlockedByEstop:
        case ManualCommandResult::Asleep:
            outcome = CONSOLE_OUTCOME_BLOCKED;
            reason = CONSOLE_REASON_BLOCKED_BY_STATE;
            break;
        case ManualCommandResult::Unsupported:
        case ManualCommandResult::ShadowedModeKeyword:
        case ManualCommandResult::SaveFailed:
        case ManualCommandResult::OutputUndriven:
        case ManualCommandResult::BankNotFitted:
        case ManualCommandResult::BankSoundMissing:
        case ManualCommandResult::LineTooLong:
            // Answered above; a result reaching here is a new value nobody
            // mapped, and says so rather than claiming success.
            break;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, status, outcome, reason);
    }
}

// dome.action.dome-sequence: value=DM:<NAME>, the same DM: branch
// handleDomeCmdPost() (POST /api/dome/cmd, src/web/api_drive.cpp) forwards to
// sequenceStart() (include/sequence_dispatcher.h) - reused verbatim. This row
// carries no registry params (docs/action-registry.yaml), so the schema is
// hand-checked the same way the two Marcduino targets are in
// consoleExecuteAction() (src/console/console_module.cpp): a single "value"
// key, DM:-prefixed, no length widening. Bounded to DomeTxCmd::buf's own 64
// bytes (include/dome_link.h) rather than handleDomeCmdPost()'s looser
// 127-char REST guard: a value between those two bounds would pass the REST
// endpoint but be silently truncated by domeQueueTx() on the SEQ_FALLBACK/
// SEQ_ALIAS path (src/tasks/dome_link.cpp) - explicit out-of-range here
// instead of a silently truncated forward. A body-owned run is refused under
// either halt here as handleDomeCmdPost() refuses it (sequenceRunRefusalNow(),
// #502); a name the dome runs itself is forwarded as before.
static constexpr size_t kDomeTxCmdMax = 64;  // DomeTxCmd::buf[64], include/dome_link.h

static void consoleExecuteDomeSequence(uint32_t requestId, const char* operationName,
                                       const ConsoleArgs& args, ConsoleCommandSource source,
                                       const ConsoleRecordSink* sink) {
    const char* badKey = nullptr;
    for (size_t i = 0; i < args.count; ++i) {
        if (strcmp(args.items[i].key, "value") != 0) {
            badKey = args.items[i].key;
            break;
        }
    }
    if (badKey != nullptr) {
        consoleEmitArgFailure(requestId, operationName, badKey, CONSOLE_REASON_UNKNOWN_ARGUMENT, sink);
        return;
    }
    const char* value = consoleArgsFind(args, "value");
    if (value == nullptr || value[0] == '\0') {
        consoleEmitArgFailure(requestId, operationName, "value", CONSOLE_REASON_MISSING_ARGUMENT, sink);
        return;
    }
    if (strlen(value) >= kDomeTxCmdMax || strncmp(value, "DM:", 3) != 0) {
        consoleEmitArgFailure(requestId, operationName, "value", CONSOLE_REASON_OUT_OF_RANGE, sink);
        return;
    }

    if (sequenceRunRefusalNow(value) != nullptr) {
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_BLOCKED,
                                CONSOLE_REASON_BLOCKED_BY_STATE);
        }
        return;
    }
    if (!sequenceStart(value, consoleCommandSourceFor(source))) {
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_QUEUE_FULL,
                                CONSOLE_REASON_QUEUE_FULL);
        }
        return;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_QUEUED, CONSOLE_REASON_NONE);
    }
}

// dome.action.sequence-stop: no arguments, matching POST /api/seq/stop
// (handleSeqStopPost(), src/web/api_seq.cpp) - both go through the one setter,
// sequenceStopRequest(), which raises a non-latching transient flag
// unconditionally and cancels a pose press not yet taken. No estop/sleep/
// component gate in the REST source, so none is added here either.
static void consoleExecuteDomeSequenceStop(uint32_t requestId, const char* operationName,
                                           const ConsoleArgs& args, ConsoleCommandSource source,
                                           const ConsoleRecordSink* sink) {
    (void)source;
    if (!consoleRejectAnyArgument(requestId, operationName, args, sink)) {
        return;
    }
    sequenceStopRequest();

    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_APPLIED,
                            CONSOLE_REASON_NONE);
    }
}

// dome.action.move: speed=<-1.0..1.0>, the argument POST /api/dome
// (handleDomeSpeedPost(), src/web/api_drive.cpp) requires. That route also
// takes an optional durationMs, the Dome page's calibration hold (#504); the
// Console offers no duration, so its move is always the untimed one. The guards
// and the send are domeMoveRequest() (include/api_drive.h), the same Dispatch
// Core that handler calls; this executor validates its schema and words the
// outcome.
static void consoleExecuteDomeMove(uint32_t requestId, const char* operationName,
                                   const ConsoleArgs& args, ConsoleCommandSource source,
                                   const ConsoleRecordSink* sink) {
    const ConsoleCatalogEntry* entry = consoleCatalogFindByName(operationName);
    char badKey[40] = {};
    ConsoleArgSchemaStatus schemaStatus = consoleValidateArgsAgainstSchema(
        entry != nullptr ? entry->params : nullptr, args, badKey, sizeof(badKey));
    if (schemaStatus != CONSOLE_ARG_SCHEMA_OK) {
        ConsoleReason reason = (schemaStatus == CONSOLE_ARG_SCHEMA_UNKNOWN_KEY)
                                   ? CONSOLE_REASON_UNKNOWN_ARGUMENT
                               : (schemaStatus == CONSOLE_ARG_SCHEMA_MISSING_REQUIRED)
                                   ? CONSOLE_REASON_MISSING_ARGUMENT
                                   : CONSOLE_REASON_OUT_OF_RANGE;
        consoleEmitArgFailure(requestId, operationName, badKey, reason, sink);
        return;
    }

    // Schema already confirmed "speed" parses as float in -1.0..1.0 - reparse
    // with the SAME parser the schema check itself used
    // (consoleParamParseNumeric(), include/console_args.h) rather than a
    // second one, the "reparse after schema" precedent drive.action.move and
    // servo's executors both set.
    double parsed = 0.0;
    consoleParamParseNumeric(CONSOLE_PARAM_TYPE_FLOAT, consoleArgsFind(args, "speed"), &parsed);

    switch (domeMoveRequest((float)parsed, consoleCommandSourceFor(source))) {
        case DomeMoveOutcome::Asleep:
            if (sink->onRecordResult) {
                sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_BLOCKED,
                                    CONSOLE_REASON_BLOCKED_BY_STATE);
            }
            return;
        case DomeMoveOutcome::DomeOff:
            if (sink->onRecordResult) {
                sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_UNAVAILABLE,
                                    CONSOLE_REASON_COMPONENT_DISABLED);
            }
            return;
        case DomeMoveOutcome::QueueFull:
            if (sink->onRecordResult) {
                sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_QUEUE_FULL,
                                    CONSOLE_REASON_QUEUE_FULL);
            }
            return;
        case DomeMoveOutcome::Queued:
            break;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_QUEUED, CONSOLE_REASON_NONE);
    }
}

// dome.action.delete-sequence: name=<string> - the same lookup-then-delete
// handleSeqDelete() (DELETE /api/seq?name=, src/web/api_seq.cpp) performs,
// reusing seqStoreIndexFind()/seqStoreDelete() (include/seq_store_index.h,
// include/seq_store.h) verbatim. The dangling-RC-binding report that REST
// route also builds is not reproduced - see this file's header comment for
// why (docs/console-protocol.md s.3.1 reserves multi-record answers for
// queries, and an action's whole answer is one `result` record).
static void consoleExecuteDomeDeleteSequence(uint32_t requestId, const char* operationName,
                                             const ConsoleArgs& args, ConsoleCommandSource source,
                                             const ConsoleRecordSink* sink) {
    (void)source;
    const ConsoleCatalogEntry* entry = consoleCatalogFindByName(operationName);
    char badKey[40] = {};
    ConsoleArgSchemaStatus schemaStatus = consoleValidateArgsAgainstSchema(
        entry != nullptr ? entry->params : nullptr, args, badKey, sizeof(badKey));
    if (schemaStatus != CONSOLE_ARG_SCHEMA_OK) {
        ConsoleReason reason = (schemaStatus == CONSOLE_ARG_SCHEMA_UNKNOWN_KEY)
                                   ? CONSOLE_REASON_UNKNOWN_ARGUMENT
                               : (schemaStatus == CONSOLE_ARG_SCHEMA_MISSING_REQUIRED)
                                   ? CONSOLE_REASON_MISSING_ARGUMENT
                                   : CONSOLE_REASON_OUT_OF_RANGE;
        consoleEmitArgFailure(requestId, operationName, badKey, reason, sink);
        return;
    }

    const char* name = consoleArgsFind(args, "name");
    if (seqStoreIndexFind(name) == nullptr) {
        consoleEmitArgFailure(requestId, operationName, "name", CONSOLE_REASON_OUT_OF_RANGE, sink);
        return;
    }
    if (!seqStoreDelete(name)) {
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_INTERNAL_ERROR,
                                CONSOLE_REASON_NONE);
        }
        return;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_APPLIED, CONSOLE_REASON_NONE);
    }
}

// dome.action.test-sequence: name=DM:<NAME> - the same DM:-only validation
// and sequenceStart() call handleSeqTestPost() (POST /api/seq/test, src/web/
// api_seq.cpp) makes for its form-field path, reused verbatim (the JSON-body
// fallback that route also accepts is REST-transport-specific - the Console
// has its own key=value argument, so there is no second encoding to accept).
static void consoleExecuteDomeTestSequence(uint32_t requestId, const char* operationName,
                                           const ConsoleArgs& args, ConsoleCommandSource source,
                                           const ConsoleRecordSink* sink) {
    const ConsoleCatalogEntry* entry = consoleCatalogFindByName(operationName);
    char badKey[40] = {};
    ConsoleArgSchemaStatus schemaStatus = consoleValidateArgsAgainstSchema(
        entry != nullptr ? entry->params : nullptr, args, badKey, sizeof(badKey));
    if (schemaStatus != CONSOLE_ARG_SCHEMA_OK) {
        ConsoleReason reason = (schemaStatus == CONSOLE_ARG_SCHEMA_UNKNOWN_KEY)
                                   ? CONSOLE_REASON_UNKNOWN_ARGUMENT
                               : (schemaStatus == CONSOLE_ARG_SCHEMA_MISSING_REQUIRED)
                                   ? CONSOLE_REASON_MISSING_ARGUMENT
                                   : CONSOLE_REASON_OUT_OF_RANGE;
        consoleEmitArgFailure(requestId, operationName, badKey, reason, sink);
        return;
    }

    const char* name = consoleArgsFind(args, "name");
    if (name == nullptr || strncmp(name, "DM:", 3) != 0) {
        consoleEmitArgFailure(requestId, operationName, "name", CONSOLE_REASON_OUT_OF_RANGE, sink);
        return;
    }

    if (sequenceRunRefusalNow(name) != nullptr) {
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_BLOCKED,
                                CONSOLE_REASON_BLOCKED_BY_STATE);
        }
        return;
    }
    if (!sequenceStart(name, consoleCommandSourceFor(source))) {
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_QUEUE_FULL,
                                CONSOLE_REASON_QUEUE_FULL);
        }
        return;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_QUEUED, CONSOLE_REASON_NONE);
    }
}

// dome.action.pose-sequence: name=DM:<NAME> t=<ms> - send the droid to one
// instant of a Learned or Factory sequence, the same checks and the same
// choke point handleSeqPosePost() (POST /api/seq/pose, src/web/api_seq.cpp)
// uses (#440). The halt rule is sequencePoseRefusal()'s, asked here as the
// route asks it, so the Console and the page refuse for one reason; a name the
// dome runs itself has no steps to take a pose from, so sequencePoseRequest()
// takes nothing and the name is out of range.
static void consoleExecuteDomePoseSequence(uint32_t requestId, const char* operationName,
                                           const ConsoleArgs& args, ConsoleCommandSource source,
                                           const ConsoleRecordSink* sink) {
    const ConsoleCatalogEntry* entry = consoleCatalogFindByName(operationName);
    char badKey[40] = {};
    ConsoleArgSchemaStatus schemaStatus = consoleValidateArgsAgainstSchema(
        entry != nullptr ? entry->params : nullptr, args, badKey, sizeof(badKey));
    if (schemaStatus != CONSOLE_ARG_SCHEMA_OK) {
        ConsoleReason reason = (schemaStatus == CONSOLE_ARG_SCHEMA_UNKNOWN_KEY)
                                   ? CONSOLE_REASON_UNKNOWN_ARGUMENT
                               : (schemaStatus == CONSOLE_ARG_SCHEMA_MISSING_REQUIRED)
                                   ? CONSOLE_REASON_MISSING_ARGUMENT
                                   : CONSOLE_REASON_OUT_OF_RANGE;
        consoleEmitArgFailure(requestId, operationName, badKey, reason, sink);
        return;
    }

    const char* name = consoleArgsFind(args, "name");
    if (name == nullptr || strncmp(name, "DM:", 3) != 0) {
        consoleEmitArgFailure(requestId, operationName, "name", CONSOLE_REASON_OUT_OF_RANGE, sink);
        return;
    }
    // Schema already confirmed "t" is an int32 in 0..INT32_MAX; reparse with
    // the same parser the schema check used.
    double atMs = 0.0;
    consoleParamParseNumeric(CONSOLE_PARAM_TYPE_INT32, consoleArgsFind(args, "t"), &atMs);

    taskENTER_CRITICAL(&robotStateMux);
    const bool estopLatched = robotState.estop;
    const bool sleepMode = robotState.sleepMode;
    taskEXIT_CRITICAL(&robotStateMux);
    if (sequencePoseRefusal(estopLatched, sleepMode) != nullptr) {
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_BLOCKED,
                                CONSOLE_REASON_BLOCKED_BY_STATE);
        }
        return;
    }

    if (!sequencePoseRequest(name, (uint32_t)atMs, consoleCommandSourceFor(source))) {
        consoleEmitArgFailure(requestId, operationName, "name", CONSOLE_REASON_OUT_OF_RANGE, sink);
        return;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_QUEUED, CONSOLE_REASON_NONE);
    }
}

// dome.action.front-is-here / dome.action.go-home: the Dome Bearing's two
// presses (#445), through domeBearingActRequest() (src/web/api_drive.cpp) -
// the call POST /api/dome/front and POST /api/dome/home make - so the Console
// and the page refuse for one reason (include/dome_bearing_act.h). Neither
// takes an argument. A halt or a missing calibration or belief is `blocked`,
// the Dome ESC switched off `unavailable`, each with its reason.
static void consoleEmitDomeBearingAct(uint32_t requestId, const char* operationName,
                                      const ConsoleArgs& args, ConsoleCommandSource source,
                                      const ConsoleRecordSink* sink, DomeBearingAct act) {
    const ConsoleCatalogEntry* entry = consoleCatalogFindByName(operationName);
    char badKey[40] = {};
    if (consoleValidateArgsAgainstSchema(entry != nullptr ? entry->params : nullptr, args, badKey,
                                         sizeof(badKey)) != CONSOLE_ARG_SCHEMA_OK) {
        consoleEmitArgFailure(requestId, operationName, badKey, CONSOLE_REASON_UNKNOWN_ARGUMENT, sink);
        return;
    }
    const DomeBearingActOutcome outcome =
        domeBearingActRequest(act, consoleCommandSourceFor(source));
    if (sink->onRecordResult == nullptr) {
        return;
    }
    if (outcome.refusal == DOME_BEARING_DOME_OFF) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_UNAVAILABLE,
                             domeBearingRefusalReason(outcome.refusal));
    } else if (outcome.refusal != DOME_BEARING_OK) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_BLOCKED,
                             domeBearingRefusalReason(outcome.refusal));
    } else if (!outcome.queued) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_QUEUE_FULL,
                             CONSOLE_REASON_QUEUE_FULL);
    } else {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_QUEUED, CONSOLE_REASON_NONE);
    }
}

static void consoleExecuteDomeFrontIsHere(uint32_t requestId, const char* operationName,
                                          const ConsoleArgs& args, ConsoleCommandSource source,
                                          const ConsoleRecordSink* sink) {
    consoleEmitDomeBearingAct(requestId, operationName, args, source, sink,
                              DOME_BEARING_ACT_FRONT_IS_HERE);
}

static void consoleExecuteDomeGoHome(uint32_t requestId, const char* operationName,
                                     const ConsoleArgs& args, ConsoleCommandSource source,
                                     const ConsoleRecordSink* sink) {
    consoleEmitDomeBearingAct(requestId, operationName, args, source, sink, DOME_BEARING_ACT_TURN);
}

// dome.seq.<name>: the sixteen registry rows that name one body-owned
// sequence outright (dome.seq.vader ... dome.seq.overload), as opposed to
// dome.action.dome-sequence above, which takes the name as an argument. They
// reach the SAME choke point - sequenceStart() (include/sequence_dispatcher.h),
// which handleDomeCmdPost() also calls for a DM: body (src/web/api_drive.cpp) -
// with the name the registry already records in `marcduino_cmd:`, read back
// through consoleCatalogSequenceFor() (include/console_catalog.h).
//
// Not registered by name in the table below, and deliberately so: sixteen rows
// here would be a second list of operation names to keep in step with the
// registry, which is the shape ADR 0037 deleted from the catalog. The cascade
// in consoleExecuteCommand() asks the catalog whether an operation names a
// sequence and calls this when it does, so a seventeenth DM: row added to
// docs/action-registry.yaml executes with no edit to this file.
//
// No arguments: the operation name IS the whole command, so any supplied key
// is unknown rather than ignored. No estop/sleep/component gate, matching
// consoleExecuteDomeSequence() above and handleDomeCmdPost() itself - "no
// widening" cuts both ways, and a guard REST does not apply is not invented
// here.
static void consoleExecuteDomeNamedSequence(uint32_t requestId, const char* operationName,
                                            const ConsoleArgs& args, ConsoleCommandSource source,
                                            const ConsoleRecordSink* sink) {
    if (!consoleRejectAnyArgument(requestId, operationName, args, sink)) {
        return;
    }
    const char* sequence = consoleCatalogSequenceFor(operationName);
    if (sequence == nullptr) {
        // Unreachable through the cascade, which only calls this after the
        // same lookup returned non-NULL. Answered rather than dereferenced so
        // a future second caller cannot turn a missing row into a crash.
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_UNAVAILABLE,
                                CONSOLE_REASON_EXECUTOR_NOT_READY);
        }
        return;
    }

    if (sequenceRunRefusalNow(sequence) != nullptr) {
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_BLOCKED,
                                CONSOLE_REASON_BLOCKED_BY_STATE);
        }
        return;
    }
    if (!sequenceStart(sequence, consoleCommandSourceFor(source))) {
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_QUEUE_FULL,
                                CONSOLE_REASON_QUEUE_FULL);
        }
        return;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_QUEUED, CONSOLE_REASON_NONE);
    }
}

// dome.action.share-wifi: the builder's press that sends the body's WiFi
// settings to the dome over the slip ring (#639), through domeWifiSharePress()
// - the call POST /api/dome/wifi-share makes - so the Console and the route
// refuse for one reason (include/dome_wifi_share.h). No argument. Each refusal
// is the link's state: `blocked`. The record carries no credential: the press
// never reads one.
static void consoleExecuteDomeShareWifi(uint32_t requestId, const char* operationName,
                                        const ConsoleArgs& args, ConsoleCommandSource /*source*/,
                                        const ConsoleRecordSink* sink) {
    const ConsoleCatalogEntry* entry = consoleCatalogFindByName(operationName);
    char badKey[40] = {};
    if (consoleValidateArgsAgainstSchema(entry != nullptr ? entry->params : nullptr, args, badKey,
                                         sizeof(badKey)) != CONSOLE_ARG_SCHEMA_OK) {
        consoleEmitArgFailure(requestId, operationName, badKey, CONSOLE_REASON_UNKNOWN_ARGUMENT, sink);
        return;
    }
    const DomeWifiShareRefusal refusal = domeWifiSharePress();
    if (sink->onRecordResult == nullptr) {
        return;
    }
    if (refusal != DomeWifiShareRefusal::kNone) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_BLOCKED,
                             CONSOLE_REASON_BLOCKED_BY_STATE);
        return;
    }
    sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_QUEUED, CONSOLE_REASON_NONE);
}

static const ConsoleDirectActionExecutorEntry g_domeDirectActionExecutors[] = {
    {"dome.action.send-command", consoleExecuteDomeSendCommand},
    {"dome.action.dome-sequence", consoleExecuteDomeSequence},
    {"dome.action.sequence-stop", consoleExecuteDomeSequenceStop},
    {"dome.action.move", consoleExecuteDomeMove},
    {"dome.action.delete-sequence", consoleExecuteDomeDeleteSequence},
    {"dome.action.test-sequence", consoleExecuteDomeTestSequence},
    {"dome.action.pose-sequence", consoleExecuteDomePoseSequence},
    {"dome.action.front-is-here", consoleExecuteDomeFrontIsHere},
    {"dome.action.go-home", consoleExecuteDomeGoHome},
    {"dome.action.share-wifi", consoleExecuteDomeShareWifi},
};
static const size_t kDomeDirectActionExecutorCount =
    sizeof(g_domeDirectActionExecutors) / sizeof(g_domeDirectActionExecutors[0]);
