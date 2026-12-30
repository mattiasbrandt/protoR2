// =============================================================================
// src/console/console_module.cpp
//
// Controller Console module - transport-independent operation processor.
// ADR 0036: one operation core below HTTP handlers, operation catalog from registry.
//
// Integrates the generated console_catalog with file-based help text in LittleFS.
// Help file is opened once in setup() and held for the process lifetime.
// =============================================================================

#include "console_module.h"
#include "console_record.h"
#include "console_catalog.h"
#include "board_outputs.h"  // BOARD_OUTPUTS, boardOutputLabel() - an Output's name here
#include "console_args.h"  // ConsoleArgs, consoleSplitCommandLine(), consoleParseArgs(),
                           // consoleValidateArgsAgainstSchema() - the shared argument
                           // contract (#221, ADR 0036, docs/console-protocol.md s.1.2)

#include <string.h>
#include <ctype.h>

// Unguarded (unlike the FreeRTOS/heap-caps group below, which has no native
// stub): millis() needs a declaration on both Arduino and native builds, and
// test/stubs/include/Arduino.h supplies one for native - same reasoning
// src/web/api_drive.cpp's own unconditional Arduino.h include already
// documents for its driveArbiterSubmit()/millis() calls, reused verbatim
// here for the Commanded Mode direct executors below (#226).
#include <Arduino.h>

#ifdef ARDUINO
#include <freertos/FreeRTOS.h>
#endif

#include "logging.h"
#include "robot_state.h"
#include "failsafe_gate.h"
#include "web_server.h"       // getLogBufferCount(), copyLogLineAt() - the log-ring seam
                              // consoleExecuteSystemStatusLogs() below streams from (#239)
#include "log_buffer.h"       // LOG_LINE_MAX - sizes that executor's per-line scratch buffer
#include "web_network_manager.h"
// #if, not #ifdef (ADR 0029), and config.h named here so the capability is
// defined before the gate rather than through whichever header happens to
// bring it in. hosted_link_status.h's accessor is defined only on a board
// with the Hosted backend, so the include, consoleExecuteSystemStatusHostedLink()
// and its dispatch-table row vanish together elsewhere; the catalog row then
// answers not-on-this-board from consoleExecuteCommand()'s board guard.
#include "config.h"
#if PA_CAP_HOSTED_WIFI
#include "hosted_link_status.h"  // hostedLinkQueryStatus() - system.status.hosted-link (#471)
#endif
#include "api_status.h"
#include "api_audio.h"
#include "audio_task.h"
#include "audio_sound_member.h"  // audioSoundStatusIdentity() - sound.status.current with sound off (#370)
#include "rc_diagnostics_snapshot.h"
#include "validation_snapshot.h"  // ValidationSnapshot, captureValidationSnapshot() -
                                 // the Zone Snapshot behind GET /api/validation
#include "action_registry.h"  // ACTION_REGISTRY[]: canonical name -> RobotActionId (#220)
#include "api_actions.h"      // evaluateActionTestGuard(), robotActionIsWebTestable() - the
                              // existing guard core (#220), reused verbatim, not duplicated
#include "rc_input.h"          // dispatchRcTriggerActionTest(), RcDispatchOutcome
#include "rc_action_types.h"   // rcPayloadValidForBodySequence(), rcPayloadValidForMarcduinoCommand()
                               // - the existing validators the live RC trigger path already
                               // calls (#221 reuses them verbatim for the raw Marcduino console
                               // operations, rather than inventing a second set of format rules)
#include "api_config.h"        // configWriteWindow() - the config write's Write Window
                               // (ADR 0011, amended 2026-09-24), shared verbatim with
                               // handleConfigPost: configApply() and its Commit Step under the
                               // one config write lock
#include "config_settings.h"   // every Setting's declaration - the single-field ops read and write by it
#include "api_config_apply.h"  // configApply(), ConfigApplyResult
#include "pca9685.h"           // PCA9685_OUTPUT_SPAN - the span servo.api.get-outputs names
#include "servo_task.h"        // servoTaskExpanderFacts() - the expander the droid started with
#include "api_wifi_apply.h"    // wifiWriteWindow() - the POST /api/wifi Apply Core and its
                               // ADR 0036 Commit Step under the config write lock, shared
                               // verbatim with handleWifiPost (#227 extracted the Commit Step
                               // for exactly this second caller)
#include "api_helpers.h"       // parseBoolValue() - reused verbatim for rc.action.toggle-debug's
                               // enabled= argument, matching src/web/api_rc.cpp's own JSON body parse
#include "commanded_modes.h"   // commandedSetStationary/Sleep/WebControl/RcDebug() - Commanded
                               // Mode setters (#226 criterion 4: Commanded Modes go only
                               // through these, never the queued RC-dispatch core below)
#include "component_registry.h"  // the Component Registry tables system.api.get-components reads
#include "config_cache.h"      // configCacheRead/Apply, configCacheReadActiveComponentToggle
#include "console_config_fields.h"  // kComponentToggleFields[] - Component Toggle name<->field
                                     // table (#226; see its own header for why this is
                                     // hand-written C++ rather than registry-generated)
#include "drive_foot_member.h"  // driveActiveFootDriveMember() - the Foot Drive bound at boot
#include "drive_arbiter.h"     // driveArbiterSubmitStop(), DriveSource - the commanded stop
                               // disable-web-control submits, as src/web/api_drive.cpp
                               // does (#625)
#include "drive_speed_preset.h"  // SpeedPresetId, applySpeedPresetPersisted() - #222's
                                  // drive.action.speed-preset-{slow,normal,turbo} executors
                                  // reuse this verbatim, the same function
                                  // src/web/api_drive.cpp's handleSpeedPresetPost() calls
#include "mood_sound_mapping.h"  // MOOD_CATEGORY_MASK_MAX - the same mask
                                 // handleAudioMoodMapGet() applies before rendering the
                                 // four mood-category words (sound.config.mood-category-map)
#include "mood.h"              // applyMood() - system.config.mood's and system.action.set-mood's
                               // executor
#include "api_servo.h"         // servoParseTarget(), servoSubmitCommand() - the ADR 0036 Commit Step
                               // beside handleServoPost() (#221 remainder), reused verbatim by
                               // servo.action.open/close/set-position below
#include "ledc_pwm.h"          // SERVO_PULSE_MIN_US/MAX_US - the same pulse-width bounds
                               // handleServoPost() enforces for its own position_us range
#include "api_identity.h"      // identitySetWriteWindow() - the identity write's Write Window,
                               // shared with handleIdentityPost() (#221 remainder) by
                               // system.action.set-identity below
#include "aux_led.h"           // AuxLedEffect, parseAuxLedEffect(), auxLedQueueSetColor/SetEffect()
                               // - reused verbatim by aux.action.led-color/-effect below (#221
                               // remainder); no extraction needed, both are already complete
                               // single-call cores with no persist step
#include "seq_store_index.h"   // SeqIndexEntry, seqStoreIndexCount/At() - dome.api.list-sequences
                               // below (#221 remainder), the same index handleSeqListGet() reads
#include "sequence_dispatcher.h"  // SequenceEntry, sequenceCatalogCount/At(), sequenceCatalogFind()
                                   // - dome.api.list-builtin-sequences below and list-sequences'
                                   // own "retrained" check, both reused verbatim from
                                   // handleSeqBuiltinsGet()/handleSeqListGet() (src/web/api_seq.cpp)
#include "seq_json.h"          // seqToggleGroupToString() - reused verbatim by both list executors
#include "sequence_run_evidence.h"  // SeqRunSummary, seqEvidenceSummary(), seqRunOutcomeName() -
                                     // dome.api.get-sequence-last-run below, read under the same
                                     // lock as the snapshot GET /api/seq/last-run serializes
                                     // (src/seq_last_run_json.cpp)
#include "api_profiler.h"           // ProfilerReading, profilerRead(), profilerRequestTrace*() -
                                     // the shared read GET /api/profiler renders as JSON and
                                     // system.api.get-profiler renders as records (#224). Included
                                     // unconditionally: its reading types are plain data and exist
                                     // on every build, only the functions that fill them are behind
                                     // PA_HEAP_PROFILE.
#include "console_profiler_view.h"  // consoleEmitProfilerReading() - that rendering

static const char* TAG = "Console";

// Global request ID counter (one across both adapters)
static volatile uint32_t g_nextRequestId = 1;
static portMUX_TYPE g_requestIdMux = portMUX_INITIALIZER_UNLOCKED;

// =============================================================================
// Help Reader Management (Dependency Injection)
// =============================================================================
// The Console module receives a help reader from the caller (set in setup()),
// allowing LittleFS-backed reads on Arduino and memory-backed reads in tests.
// A NULL reader gracefully degrades to "help unavailable".
// =============================================================================

// The injected help reader (set by consoleModuleSetHelpReader)
static const ConsoleHelpReader* g_helpReader = nullptr;

// Maximum help row size this reader holds, and therefore how far into a row its
// prose can reach. A row is `name|display_name|description|executor|params` and
// only the first four fields are rendered, so what has to fit is the row up to
// and including the executor's closing delimiter -- never the params tail.
//
// 512 once sat below the catalog it reads: rows longer than that had their
// executor's closing delimiter fall past the cut, and their description and
// executor were never emitted at all -- absent rather than truncated, because
// the parser in consoleEmitHelpForOperation() emits a field only when it
// reaches the `|` that closes it (#282). Measured 2026-10-01, the longest row
// in data/console_help.txt is 319 bytes and the deepest executor delimiter
// any row needs is at byte 296, so 768 is well clear of today's catalog.
//
// The cost is HELP_TEXT_MAX bytes of stack on whichever task is answering: the
// Console task or the httpd task (handleConsolePost()). The Console task's
// stack and measured chain have one home, tools/task_stack_recipes.json
// (generated into include/task_stack_figures.h), and
// tools/check_task_stack_chains.py catches a change here growing it; the httpd
// task's stack is set where the server is configured
// (src/web/web_request_psychic.cpp). The help branch is a shallow route on
// either task.
//
// It is still a bound, not a guarantee. A row whose executor delimiter falls
// past it is reported as `unreadable` rather than half-answered -- see the
// delimiter check in consoleGetHelpText() below.
static const size_t HELP_TEXT_MAX = 768;

// Set the help reader for the Console module.
// Called from setup() after LittleFS is ready on Arduino builds.
// Pass NULL to disable help text.
void consoleModuleSetHelpReader(const ConsoleHelpReader* reader) {
    g_helpReader = reader;
}

// Extract help text for an operation using the injected reader.
// The catalog entry contains offset and length, so this is a single seek + read.
// Returns true if help text was found, verified to belong to this operation,
// verified to be present through the executor field, and written to out_buffer
// (null-terminated).
// If false, out_buffer is left empty. No allocation occurs in this path.
//
// canonicalName is the catalog entry's own name, never the operator-typed token:
// an RC token alias resolves to the same entry (consoleFindByNameOrAlias below),
// while data/console_help.txt's field 0 carries the canonical name only, so
// checking the row against what was typed would report every `help <rc-token>`
// as unreadable.
static bool consoleGetHelpText(const char* canonicalName, uint16_t help_offset,
                                uint16_t help_length, char* out_buffer, size_t buffer_size) {
    out_buffer[0] = '\0';

    // Graceful degradation: if reader is NULL or no help text for this entry
    if (g_helpReader == nullptr || canonicalName == nullptr || help_length == 0) {
        return false;
    }

    // Seek to the help offset for this operation
    if (!g_helpReader->seek(g_helpReader->ctx, help_offset)) {
        return false;
    }

    // Read the help text line (it's one line per entry)
    // Help text format: name|display_name|description|executor|params
    //
    // A row longer than the buffer is still read up to the bound rather than
    // refused here: only the first four fields are rendered, so a row whose
    // PARAMS tail is what overflows is a complete answer and the delimiter
    // check below says so. What must never happen is the other case passing
    // silently -- see that check.
    size_t lineLen = help_length;
    if (lineLen >= buffer_size) {
        lineLen = buffer_size - 1;
    }

    size_t bytesRead = g_helpReader->read(g_helpReader->ctx, out_buffer, lineLen);
    if (bytesRead == 0) {
        return false;
    }
    out_buffer[bytesRead] = '\0';

    // The offsets are compiled into the image; the rows they address live in
    // data/console_help.txt on LittleFS, and the two ship separately (`make ota`
    // then a separate `make uploadfs`; a release publishes two images). After a
    // firmware-only update the offsets address a file that no longer agrees with
    // them - every row after an inserted one shifts, and #243 inserted one and
    // moved roughly a hundred. In that state the seek and the read both SUCCEED
    // and hand back a well-formed row belonging to some other operation, which is
    // why nothing above can catch it. Field 0 of a row is that operation's name,
    // so one comparison separates "this is our row" from "this is a stale offset".
    //
    // A mismatch is reported, not papered over: the caller's degradation branch
    // emits help_file_status=unreadable and no prose, the value
    // docs/console-protocol.md s.3.4 assigns to a stale help file (#281).
    // Confident wrong prose is worse than a missing description.
    size_t nameLen = strlen(canonicalName);
    if (strncmp(out_buffer, canonicalName, nameLen) != 0 || out_buffer[nameLen] != '|') {
        out_buffer[0] = '\0';
        return false;
    }

    // The row must be here IN FULL, through the delimiter that closes the
    // executor -- the last field this module renders. The parser in
    // consoleEmitHelpForOperation() emits a field only when it reaches that
    // field's closing `|`, so a row that stops short of one hands back a help
    // answer with fields simply missing: no truncation marker, no
    // help_file_status, `status=ok outcome=completed` (#282). Two things end a
    // row short and both land here - the buffer bound above, and a help file
    // that ends mid-row - and both mean the same thing to an operator, so both
    // report it the same way.
    //
    // Four delimiters close name, display_name, description and executor. The
    // params tail may carry more (a multi-parameter row separates them with
    // `|` too) and may be absent entirely; neither changes the count that
    // makes the prose complete.
    size_t delimiters = 0;
    for (size_t i = 0; i < bytesRead; ++i) {
        if (out_buffer[i] == '|') {
            delimiters++;
        }
    }
    if (delimiters < 4) {
        // Reported, not half-answered: the caller's degradation branch emits
        // help_file_status=unreadable and no prose, which is the value
        // docs/console-protocol.md s.3.4 assigns to prose that could not be
        // retrieved in full.
        out_buffer[0] = '\0';
        return false;
    }

    return true;
}

// The words a board_output parameter takes on the running board - its Output
// labels in table order, then the extra words the registry lists beside them
// (`both`) - comma-joined into one field value, and quoted when a label carries
// a space (GPIO 49), so the value stays one token on the wire (console_record.h
// consoleQuoteValue()). A refusal and `help` both answer with this, so a builder
// who typed a word the board does not print is shown the ones it does
// (ADR 0033 Amendment 2026-09-19). `joined` holds the unquoted list and
// `quoted` the quoted copy; the return points at whichever is the value.
static const char* consoleOutputWords(const ConsoleParamDescriptor& param, char* joined,
                                      size_t joinedSize, char* quoted, size_t quotedSize) {
    boardOutputWordList(",", joined, joinedSize);
    size_t used = strlen(joined);
    if (param.enum_values != nullptr) {
        for (const char* const* extra = param.enum_values; *extra != nullptr; ++extra) {
            const int wrote = snprintf(joined + used, joinedSize - used, ",%s", *extra);
            if (wrote < 0 || (size_t)wrote >= joinedSize - used) {
                break;
            }
            used += (size_t)wrote;
        }
    }
    return consoleQuoteValue(joined, quoted, quotedSize);
}

// Sized for the longest list a board declares: firebeetle2's
// "GPIO 49,GPIO 50,GPIO 4,GPIO 5,GPIO 51,both" is 41 bytes, and quoting adds two.
static const size_t CONSOLE_OUTPUT_WORDS_MAX = 64;

// Emit one prose field of a help row, clamped to the buffer it is given, and
// say so on the wire when the clamp actually cut bytes.
//
// The three prose fields are copied into fixed buffers - 256 for the
// description, 64 for display_name and executor - and ten of the catalog's 194
// descriptions are longer than that (506 bytes at the longest), so an operator
// asking `help dome.action.dome-sequence` was handed a sentence that stops
// mid-word with nothing to say it had been cut. Clamping is the right
// behaviour on a controller with 2 KB of static-RAM headroom; doing it in
// silence is the same defect as dropping the field (#282, ADR 0036).
//
// So the value is still clamped, and a clamped field is followed by
// `<name>_truncated=true`. The marker is absent when nothing was cut, like
// every other "only when there is something to say" field in this protocol
// (`help_file_status`, `dropped=`), so a reader can tell a whole description
// from a shortened one without knowing any buffer size. It costs no storage:
// the value is a literal.
//
// This is NOT help_file_status and must never be confused with it. That field
// means the prose could not be retrieved and IS NOT PRESENT; this one means
// the prose is present and shorter than the row's
// (docs/console-protocol.md s.3.4). The "status instead of a half-answer,
// never both" rule below is about the first case and is untouched by this.
//
// A row about one Output (`outputId`, the catalog's `output`) names it with the
// `{output}` placeholder, which is composed here into the running board's label
// before the clamp, so the marker still means "shorter than the row said".
static void consoleEmitProseField(uint32_t requestId, const ConsoleRecordSink* sink,
                                  const char* name, const char* truncatedName,
                                  const char* fieldStart, size_t fieldLen, const char* outputId,
                                  char* buffer, size_t bufferSize) {
    if (sink->onRecordField == nullptr) {
        return;
    }

    const size_t fullLen =
        boardOutputComposeText(fieldStart, fieldLen, outputId, buffer, bufferSize);
    sink->onRecordField(requestId, name, buffer);

    if (fullLen > bufferSize - 1) {
        sink->onRecordField(requestId, truncatedName, "true");
    }
}

// Forward declaration: alias-aware catalog lookup (defined in the "Operation
// Lookup and Execution" section below, alongside its other callers) - needed
// here so "help <alias>" resolves the same way "help <canonical-name>" does.
static const ConsoleCatalogEntry* consoleFindByNameOrAlias(const char* name);

// Emit help for an operation as console records
// Help text comes from the LittleFS file opened in setup().
// If the file is unavailable, degrade gracefully.
static void consoleEmitHelpForOperation(uint32_t requestId, const char* operationName,
                                       const ConsoleRecordSink* sink) {
    const ConsoleCatalogEntry* entry = consoleFindByNameOrAlias(operationName);
    if (entry == nullptr) {
        // Operation not found in catalog
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_INVALID,
                                CONSOLE_REASON_UNKNOWN_OPERATION);
        }
        return;
    }

    // Emit help as multi-record response
    if (sink->onRecordBegin) {
        sink->onRecordBegin(requestId, operationName);
    }

    // Type field
    if (sink->onRecordField) {
        sink->onRecordField(requestId, "type", entry->type);
    }

    // Schema and availability fields come from the IN-IMAGE catalog table, not
    // the FS-resident help file, so they render whether or not the help file
    // is readable (#219 D3: help_file_status below covers only the prose -
    // display_name/description/executor - not this). Field names match the
    // catalog struct / docs/action-registry.yaml keys verbatim (snake_case) on
    // purpose, distinct from the camelCase used by status-type queries whose
    // field list mirrors a REST JSON schema (docs/console-protocol.md s.3.5) -
    // these fields have no REST counterpart to mirror.
    //
    // These three, and console_excluded below, are the whole availability set
    // help reports, and each is a compile-time fact. There is deliberately no
    // readiness field: whether an executor is wired is answered by running the
    // operation and reading its outcome/reason, never claimed at discovery
    // (ADR 0037).
    if (sink->onRecordField) {
        sink->onRecordField(requestId, "available_on_board",
                           entry->available_on_board ? "true" : "false");
        sink->onRecordField(requestId, "available_in_build",
                           entry->available_in_build ? "true" : "false");
        sink->onRecordField(requestId, "requires_web_control",
                           entry->requires_web_control ? "true" : "false");
        // Not an availability fact like the three above - the operation is
        // available, it just has no write half (docs/console-protocol.md
        // s.4.2). Reported here because it is the operation-level twin of a
        // parameter's write-excluded disposition below, and an operator
        // asking `help` about a config row wants to know before typing a
        // value that only a refusal can follow. Where to set it instead is
        // the entry's own description, the same answer write_excluded gives.
        sink->onRecordField(requestId, "read_only", entry->read_only ? "true" : "false");

        // An operation never on the Console says why, and names the page that
        // does it instead by the name the nav shows - "Sequences", never the
        // `seq` id (ADR 0037 Amendment 2026-10-06, #474). Present only on
        // those rows, like `aliases` below. The name is quoted when it carries
        // a space ("RC Control") so the value stays one token on the wire.
        // Both come from the in-image catalog, so they render with the help
        // file down; the help row and its #282 length bound are unchanged.
        const char* exclusion = consoleCatalogExclusionName(entry->console_excluded);
        if (exclusion != nullptr) {
            sink->onRecordField(requestId, "console_excluded", exclusion);
            if (entry->console_page != nullptr) {
                // The longest SURFACES name is 13 bytes ("Configuration");
                // quoting adds two and the terminator one.
                char quotedPage[40];
                sink->onRecordField(requestId, "console_page",
                                    consoleQuoteValue(entry->console_page, quotedPage,
                                                      sizeof(quotedPage)));
            }
        }
    }

    // Aliases: comma-joined into one field value. Neither adapter's record
    // emitter quotes values itself (docs/console-protocol.md s.7 asks for it);
    // a caller quotes a value that needs it with consoleQuoteValue(), as the
    // Output words below and console_page above do. This stays comma-joined
    // rather than space-separated so the value is one whitespace-free token
    // and needs no quoting.
    if (entry->aliases != nullptr) {
        char aliasesBuf[128] = {};
        size_t used = 0;
        for (const char* const* a = entry->aliases; *a != nullptr; ++a) {
            size_t remaining = sizeof(aliasesBuf) - used;
            if (remaining <= 1) break;
            int n = snprintf(aliasesBuf + used, remaining, "%s%s", (used > 0) ? "," : "", *a);
            if (n < 0) break;
            used += ((size_t)n < remaining) ? (size_t)n : (remaining - 1);
        }
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "aliases", aliasesBuf);
        }
    }

    // Params: name:type:required|optional per parameter, comma-joined - same
    // one-token-per-value constraint as aliases above. Bounds/ranges are not
    // in this table (they are part of the FS-resident help text, not the
    // in-image catalog - see #233's rejected "bounds as strings" arm).
    if (entry->params != nullptr) {
        char paramsBuf[256] = {};
        size_t used = 0;
        for (const ConsoleParamDescriptor* p = entry->params; p->name != nullptr; ++p) {
            size_t remaining = sizeof(paramsBuf) - used;
            if (remaining <= 1) break;
            // A write-excluded param displaces required/optional rather than
            // adding a fourth token: the field is documented so an operator
            // can see it exists, and "write-excluded" is the whole answer to
            // whether it can be supplied (docs/console-protocol.md s.4.1).
            // Where to set it instead is the entry's own description.
            const char* disposition = p->write_excluded ? "write-excluded"
                                                        : (p->required ? "required" : "optional");
            int n = snprintf(paramsBuf + used, remaining, "%s%s:%s:%s", (used > 0) ? "," : "",
                            p->name, p->type, disposition);
            if (n < 0) break;
            used += ((size_t)n < remaining) ? (size_t)n : (remaining - 1);
        }
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "params", paramsBuf);
        }

        // A board_output parameter's words are the running board's, so help
        // lists them rather than the registry, which cannot: `target_accepts`
        // is ARM1..ARM5 and `both` on the Artoo PCB, GPIO 49 .. GPIO 51 and
        // `both` on the FireBeetle 2 (ADR 0033 Amendment 2026-09-19).
        for (const ConsoleParamDescriptor* p = entry->params; p->name != nullptr; ++p) {
            if (!p->board_output || sink->onRecordField == nullptr) {
                continue;
            }
            char fieldName[40];
            snprintf(fieldName, sizeof(fieldName), "%s_accepts", p->name);
            char joined[CONSOLE_OUTPUT_WORDS_MAX];
            char quoted[CONSOLE_OUTPUT_WORDS_MAX];
            sink->onRecordField(requestId, fieldName,
                                consoleOutputWords(*p, joined, sizeof(joined), quoted, sizeof(quoted)));
        }
    }

    // Help text from file - addressed by offset+length
    char helpBuf[HELP_TEXT_MAX] = {};
    // entry->name, not operationName: an alias resolves to this entry, and the
    // row's field 0 - which consoleGetHelpText() checks the bytes against - is
    // always the canonical name.
    if (consoleGetHelpText(entry->name, entry->help_offset, entry->help_length,
                           helpBuf, sizeof(helpBuf))) {
        // Parse help text format: name|display_name|description|executor|params
        // Extract fields by splitting on pipe delimiter
        const char* pos = helpBuf;
        int field = 0;
        const char* fieldStart = pos;

        while (*pos != '\0' && field < 5) {
            if (*pos == '|') {
                size_t fieldLen = pos - fieldStart;

                // Each prose field goes out through the one emitter above, so
                // the clamp and its `_truncated` marker cannot drift apart
                // between the three. The buffers stay where they were: they
                // are locals in three mutually exclusive branches, so only one
                // is ever live, and growing them is what the board's static
                // RAM headroom does not have room for.
                if (field == 1 && fieldLen > 0) {
                    char displayName[64] = {};
                    consoleEmitProseField(requestId, sink, "display_name",
                                          "display_name_truncated", fieldStart, fieldLen,
                                          entry->output, displayName, sizeof(displayName));
                } else if (field == 2 && fieldLen > 0) {
                    char description[256] = {};
                    consoleEmitProseField(requestId, sink, "description", "description_truncated",
                                          fieldStart, fieldLen, entry->output, description,
                                          sizeof(description));
                } else if (field == 3 && fieldLen > 0) {
                    char executor[64] = {};
                    consoleEmitProseField(requestId, sink, "executor", "executor_truncated",
                                          fieldStart, fieldLen, nullptr, executor,
                                          sizeof(executor));
                }

                field++;
                fieldStart = pos + 1;
            }
            pos++;
        }
    } else {
        // Help text not available - determine reason and emit explicit degradation
        // status (ADR 0036: never degrade silently). Four states reach here, and
        // all four are reported: no reader at all (LittleFS down) as
        // `unavailable`; a failed seek or an empty read as `unreadable`; a
        // read that succeeded but returned another operation's row - the stale
        // help file after a firmware-only update, rejected on field 0 by
        // consoleGetHelpText() above - as `unreadable` too, the value
        // docs/console-protocol.md s.3.4 assigns to stale offsets (#281); and a
        // row that arrived without the delimiter closing its executor, which is
        // what a row longer than the read buffer or a file ending mid-row leaves
        // behind (#282), as `unreadable` for the same reason - the prose could
        // not be retrieved in full.
        // No prose field has been emitted at this point, so the record carries the
        // status instead of a half-answer, never both.
        if (g_helpReader == nullptr) {
            // Reader not available
            if (sink->onRecordField) {
                sink->onRecordField(requestId, "help_file_status", "unavailable");
            }
        } else {
            // Reader exists but seek failed or read returned 0 bytes (unreadable file)
            if (sink->onRecordField) {
                sink->onRecordField(requestId, "help_file_status", "unreadable");
            }
        }
    }

    // End: help is answered in full above, synchronously
    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// =============================================================================
// Private: Operation Lookup and Execution (uses catalog)
// =============================================================================

// Resolve an operator-typed name to its catalog entry, accepting either the
// canonical dotted name or a registered RC token alias (docs/console-protocol.md
// s.1.1: "existing short RC tokens remain accepted aliases ... an alias
// resolves through the same operation and never creates a second path", #220).
// consoleCatalogFindByName() (tools/generate_console_catalog.py, fenced on
// this ticket) only matches the canonical name; every alias-aware lookup in
// this module goes through this one wrapper instead of duplicating the
// aliases[] scan, so there is exactly one resolution mechanism.
static const ConsoleCatalogEntry* consoleFindByNameOrAlias(const char* name) {
    const ConsoleCatalogEntry* entry = consoleCatalogFindByName(name);
    if (entry != nullptr || name == nullptr) {
        return entry;
    }
    size_t count = 0;
    const ConsoleCatalogEntry* entries = consoleCatalogGetEntries(&count);
    for (size_t i = 0; i < count; ++i) {
        if (entries[i].aliases == nullptr) continue;
        for (const char* const* alias = entries[i].aliases; *alias != nullptr; ++alias) {
            if (strcmp(*alias, name) == 0) {
                return &entries[i];
            }
        }
    }
    return nullptr;
}

// Check if operation is recognized in the catalog
static bool consoleIsKnownOperation(const char* operationName) {
    if (operationName == nullptr) return false;
    return consoleFindByNameOrAlias(operationName) != nullptr;
}

// Check if operation is available on this board
// (ADR 0029: catalog entries carry build_flags and board_capability; runtime checks them)
static bool consoleIsAvailableOnBoard(const char* operationName) {
    const ConsoleCatalogEntry* entry = consoleFindByNameOrAlias(operationName);
    if (!entry) return false;
    return entry->available_on_board;
}

// Check whether the operation was compiled into this image.
//
// available_in_build is the registry `build_flag:` macro's own compile-time
// value (ADR 0029; tools/generate_console_catalog.py emits the macro name
// itself, not a Python constant, so a differently-flagged env flips it with
// no regeneration). Entries with no build_flag carry a literal 1.
//
// Read live from the catalog on every call, exactly like the board check
// above: a Console Record answers for the image running now, never for
// whatever a discovery listing said a moment ago.
static bool consoleIsAvailableInBuild(const char* operationName) {
    const ConsoleCatalogEntry* entry = consoleFindByNameOrAlias(operationName);
    if (!entry) return false;
    return entry->available_in_build;
}

// Whether the registry declares the operation is never on the Console (its
// `console: excluded:`, carried by the catalog). A declared fact like the two
// above, so the same live read: no list of names lives in this file.
static bool consoleIsNeverOnConsole(const char* operationName) {
    const ConsoleCatalogEntry* entry = consoleFindByNameOrAlias(operationName);
    if (!entry) return false;
    return entry->console_excluded != CONSOLE_EXCLUSION_NONE;
}

// Get the operation type from its name
static ConsoleOperationType consoleGetOperationType(const char* operationName) {
    const ConsoleCatalogEntry* entry = consoleFindByNameOrAlias(operationName);
    if (!entry) return CONSOLE_OP_ACTION;

    // Map catalog type strings to enum
    if (strcmp(entry->type, CONSOLE_CATALOG_TYPE_STATUS) == 0) {
        return CONSOLE_OP_STATUS;
    }
    if (strcmp(entry->type, CONSOLE_CATALOG_TYPE_CONFIG) == 0) {
        return CONSOLE_OP_CONFIG;
    }
    if (strcmp(entry->type, CONSOLE_CATALOG_TYPE_EVENT) == 0) {
        return CONSOLE_OP_EVENT;
    }
    return CONSOLE_OP_ACTION;
}

// =============================================================================
// Private: status query executors (#223, ADR 0036)
//
// Each executor calls the same capture*Snapshot() "Zone Snapshot" function the
// REST handler for that query calls (src/web/api_status*.cpp, src/web/api_audio.cpp,
// src/web/rc_diagnostics_snapshot.cpp), then renders the snapshot's fields as
// Console field records - never through the JSON builder. Field names are the
// API's JSON keys verbatim (docs/console-protocol.md s.3.5); the registry's
// fields: list, the JSON builder's keys and these names are checked against
// each other by test/test_native/test_console_module.
//
// Note: onRecordBegin is already called by consoleExecuteCommand before an
// executor runs, so each executor only emits fields (and its own onRecordEnd).
// =============================================================================

// Whether the active audio backend serves a CHIRP catalog. Reproduces
// api_audio.cpp's anonymous-namespace audioCatalogSupported() (internal
// linkage - unreachable from a second translation unit) rather than exporting
// a REST-private helper, the same "read their logic, call their shared
// functions" precedent the direct-action executors already set. Lives above the status executors rather than in one
// domain header because three callers now need it, and the earliest of them -
// sound.api.get-catalog's status executor below - has to see it first:
// g_statusExecutors[] takes the address of that executor, so everything it
// calls must already be declared. The other two are
// include/console_direct_action_sound.h's sound.action.set-category-range and
// the sound.config.* rows further down this file.
static bool consoleAudioCatalogSupported() {
    return (audioGetCapabilities() & AudioDriver::AUDIO_CAP_CATALOG) != 0;
}

// The four per-mood CHIRP category masks, emitted as field records under
// GET /api/audio/mood-map's own JSON keys (formatMoodCategoryMapJson(),
// include/mood_sound_mapping.h). Shared by the two Console rows that answer
// this value - sound.api.get-mood-map (the api-named read) and
// sound.config.mood-category-map's read branch - so the two cannot drift
// apart, and masked exactly as handleAudioMoodMapGet() masks them so all
// three surfaces answer the same number for the same stored word.
static void consoleEmitMoodCategoryMasks(uint32_t requestId, const ConsoleRecordSink* sink) {
    ConfigSnapshot snap = {};
    configCacheRead(&snap);
    const uint16_t values[] = {
        (uint16_t)(snap.audio.snd_moodcat_quiet & MOOD_CATEGORY_MASK_MAX),
        (uint16_t)(snap.audio.snd_moodcat_mid & MOOD_CATEGORY_MASK_MAX),
        (uint16_t)(snap.audio.snd_moodcat_full & MOOD_CATEGORY_MASK_MAX),
        (uint16_t)(snap.audio.snd_moodcat_awakeplus & MOOD_CATEGORY_MASK_MAX),
    };
    static const char* const kMoodMapKeys[] = {"quiet", "mid", "full", "awakeplus"};

    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        char buf[8] = {};
        snprintf(buf, sizeof(buf), "%u", (unsigned)values[i]);
        if (sink->onRecordField) {
            sink->onRecordField(requestId, kMoodMapKeys[i], buf);
        }
    }
}

static void consoleExecuteSystemStatusHealth(uint32_t requestId, const ConsoleRecordSink* sink) {
    HealthSnapshot snap = {};
    captureHealthSnapshot(&snap);

    char tempBuf[32] = {};

    if (sink->onRecordField) {
        sink->onRecordField(requestId, "estop", snap.estop ? "true" : "false");
        sink->onRecordField(requestId, "sbusSignalLost", snap.sbusSignalLost ? "true" : "false");
        sink->onRecordField(requestId, "sbusHwFailsafe", snap.sbusHwFailsafe ? "true" : "false");
        sink->onRecordField(requestId, "webControlEnabled",
                           snap.webControlEnabled ? "true" : "false");
        sink->onRecordField(requestId, "wifiConnected", snap.wifiConnected ? "true" : "false");
        sink->onRecordField(requestId, "wifiClientConnected",
                           snap.wifiClientConnected ? "true" : "false");
        sink->onRecordField(requestId, "littleFsReady", snap.littleFsReady ? "true" : "false");
    }

    snprintf(tempBuf, sizeof(tempBuf), "%lu", snap.heapFree);
    if (sink->onRecordField) sink->onRecordField(requestId, "heapFree", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", snap.heapMin);
    if (sink->onRecordField) sink->onRecordField(requestId, "heapMin", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", snap.heapLargestBlock);
    if (sink->onRecordField) sink->onRecordField(requestId, "heapLargestBlock", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", snap.heapLargest8bit);
    if (sink->onRecordField) sink->onRecordField(requestId, "heapLargest8bit", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", snap.allocBlocks);
    if (sink->onRecordField) sink->onRecordField(requestId, "allocBlocks", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%d", snap.httpSocketsOpen);
    if (sink->onRecordField) sink->onRecordField(requestId, "httpSocketsOpen", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%u", snap.sseClients);
    if (sink->onRecordField) sink->onRecordField(requestId, "sseClients", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%ld", snap.wifiRssi);
    if (sink->onRecordField) sink->onRecordField(requestId, "wifiRssi", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", snap.uptimeMs);
    if (sink->onRecordField) sink->onRecordField(requestId, "uptimeMs", tempBuf);
    // resetReason is resetReasonName()'s static string literal - emitted
    // directly, no tempBuf copy needed (#225).
    if (sink->onRecordField) sink->onRecordField(requestId, "resetReason", snap.resetReason);

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

static void consoleExecuteSystemStatusWifi(uint32_t requestId, const ConsoleRecordSink* sink) {
    WifiStatusSnapshot snap = {};
    captureWifiStatusSnapshot(&snap);

    if (sink->onRecordField) {
        sink->onRecordField(requestId, "apSsid", snap.apSsid);
        sink->onRecordField(requestId, "apIp", snap.apIp);
        sink->onRecordField(requestId, "staEnabled", snap.staEnabled ? "true" : "false");
        sink->onRecordField(requestId, "staConnected", snap.staConnected ? "true" : "false");
        sink->onRecordField(requestId, "staIp", snap.staIp);
        sink->onRecordField(requestId, "staSsid", snap.staSsid);
    }

    char tempBuf[16] = {};
    snprintf(tempBuf, sizeof(tempBuf), "%ld", snap.wifiRssi);
    if (sink->onRecordField) sink->onRecordField(requestId, "wifiRssi", tempBuf);
    if (sink->onRecordField) {
        sink->onRecordField(requestId, "networkRecovery", snap.networkRecovery ? "true" : "false");
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

#if PA_CAP_HOSTED_WIFI
// system.status.hosted-link (#471): /api/status's hostedLink object as one
// record, for a serial session once the link it describes, and HTTP with it,
// is gone. Field names are its JSON keys and values read as formatStatusJson()
// writes them (src/web/status_json.cpp), strings unquoted and null as "null",
// the way domeBearingDeg reads here.
static void consoleExecuteSystemStatusHostedLink(uint32_t requestId,
                                                 const ConsoleRecordSink* sink) {
    HostedLinkStatusSnapshot snap;
    hostedLinkQueryStatus(&snap);
    const HostedLinkLastAttempt& la = snap.lastAttempt;
    const bool attempted = la.init != HostedLinkInitOutcome::None;
    const bool asked = attempted && la.livenessAsked;

    if (sink->onRecordField == nullptr) {
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                              CONSOLE_REASON_NONE);
        }
        return;
    }

    // Wide enough for a uint32_t and for an int32_t at its most negative.
    char tempBuf[16] = {};
    sink->onRecordField(requestId, "phase", hostedLinkPhaseName(snap.phase));
    sink->onRecordField(requestId, "terminal",
                        snap.phase == HostedLinkPhase::Degraded ? "true" : "false");

    snprintf(tempBuf, sizeof(tempBuf), "%u", snap.transportFailureEventCount);
    sink->onRecordField(requestId, "transportFailureCount", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%u", snap.transportUpEventCount);
    sink->onRecordField(requestId, "transportUpEventCount", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%u", snap.attemptCount);
    sink->onRecordField(requestId, "attemptCount", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%u", snap.totalAttemptCount);
    sink->onRecordField(requestId, "totalAttemptCount", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%u", snap.recoveredCount);
    sink->onRecordField(requestId, "recoveredCount", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", (unsigned long)snap.lastFailureAtMs);
    sink->onRecordField(requestId, "lastFailureAtMs", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", (unsigned long)snap.lastAttemptAtMs);
    sink->onRecordField(requestId, "lastAttemptAtMs", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", (unsigned long)snap.degradedAtMs);
    sink->onRecordField(requestId, "degradedAtMs", tempBuf);

    sink->onRecordField(requestId, "livenessSource",
                        hostedLinkLivenessSourceName(snap.livenessSource));
    snprintf(tempBuf, sizeof(tempBuf), "%u", snap.livenessMissCount);
    sink->onRecordField(requestId, "livenessMissCount", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%u", snap.heartbeatCount);
    sink->onRecordField(requestId, "heartbeatCount", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", (unsigned long)snap.lastHeartbeatNumber);
    sink->onRecordField(requestId, "lastHeartbeatNumber", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%ld", (long)snap.livenessAgeMs);
    sink->onRecordField(requestId, "livenessAgeMs", tempBuf);

    sink->onRecordField(requestId, "lastAttemptInit",
                        attempted ? hostedLinkInitOutcomeName(la.init) : "null");
    sink->onRecordField(requestId, "lastAttemptRefusal",
                        attempted && la.refusal != nullptr ? la.refusal : "null");
    if (asked) {
        snprintf(tempBuf, sizeof(tempBuf), "%ld", (long)la.heartbeatConfigResult);
        sink->onRecordField(requestId, "lastAttemptHeartbeatConfig", tempBuf);
        snprintf(tempBuf, sizeof(tempBuf), "%ld", (long)la.wifiGetModeResult);
        sink->onRecordField(requestId, "lastAttemptWifiGetMode", tempBuf);
    } else {
        sink->onRecordField(requestId, "lastAttemptHeartbeatConfig", "null");
        sink->onRecordField(requestId, "lastAttemptWifiGetMode", "null");
    }
    sink->onRecordField(requestId, "lastAttemptHeartbeatSeen",
                        !asked ? "null" : (la.heartbeatSeen ? "true" : "false"));

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                          CONSOLE_REASON_NONE);
    }
}
#endif  // PA_CAP_HOSTED_WIFI

static void consoleExecuteDomeStatusCurrent(uint32_t requestId, const ConsoleRecordSink* sink) {
    DomeStatusSnapshot snap = {};
    captureDomeStatusSnapshot(&snap);

    // %.3f matches buildStatusJson()'s own "domeTargetSpeed" formatting
    // (src/web/web_server.cpp) so the value reads identically on both adapters.
    char tempBuf[24] = {};
    snprintf(tempBuf, sizeof(tempBuf), "%.3f", (double)snap.domeTargetSpeed);
    // The Dome Bearing in the status document's own words (#445): its state,
    // and its number or null - an unknown bearing has no number.
    char bearingBuf[DOME_BEARING_DEG_TEXT_MAX] = {};
    domeBearingFormatDeg(snap.bearing, bearingBuf, sizeof(bearingBuf));
    if (sink->onRecordField) {
        sink->onRecordField(requestId, "domeTargetSpeed", tempBuf);
        sink->onRecordField(requestId, "domeEnabled", snap.domeEnabled ? "true" : "false");
        sink->onRecordField(requestId, "domeBearing", domeBearingStateWord(snap.bearing));
        sink->onRecordField(requestId, "domeBearingDeg", bearingBuf);
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

static void consoleExecuteSoundStatusCurrent(uint32_t requestId, const ConsoleRecordSink* sink) {
    AudioStatusSnapshot snap = {};
    captureAudioStatusSnapshot(&snap);

    char tempBuf[16] = {};

    // With sound off this names the module the builder picked and says so,
    // never the driver bound at boot (#370, include/audio_sound_member.h) -
    // the same answer GET /api/audio gives.
    const SoundStatusIdentity sound = audioSoundStatusIdentity();
    if (sink->onRecordField) {
        sink->onRecordField(requestId, "driver", sound.driver);
        sink->onRecordField(requestId, "output", sound.on ? "on" : "off");
    }
    snprintf(tempBuf, sizeof(tempBuf), "%u", (unsigned)sound.capabilities);
    if (sink->onRecordField) sink->onRecordField(requestId, "capabilities", tempBuf);
    if (sink->onRecordField) {
        sink->onRecordField(requestId, "link_ok", snap.linkOk ? "true" : "false");
        sink->onRecordField(requestId, "active", snap.active ? "true" : "false");
        sink->onRecordField(requestId, "play_state", audioPlayStateLabel(snap.playState));
        sink->onRecordField(requestId, "device", audioDeviceLabel(snap.device));
    }
    snprintf(tempBuf, sizeof(tempBuf), "%u", (unsigned)snap.totalTracks);
    if (sink->onRecordField) sink->onRecordField(requestId, "total_tracks", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%u", (unsigned)snap.currentTrack);
    if (sink->onRecordField) sink->onRecordField(requestId, "current_track", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%u", (unsigned)snap.missingTrack);
    if (sink->onRecordField) sink->onRecordField(requestId, "missing_track", tempBuf);
    if (sink->onRecordField) {
        sink->onRecordField(requestId, "rx_status", audioRxStatusToken(snap.rxStatus));
        sink->onRecordField(requestId, "rx_detail", audioRxStatusDetail(snap.rxStatus));
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

static void consoleExecuteDomeStatusSerialLink(uint32_t requestId, const ConsoleRecordSink* sink) {
    DomeSerialLinkSnapshot snap = {};
    captureDomeSerialLinkSnapshot(&snap);

    if (sink->onRecordField) {
        sink->onRecordField(requestId, "active", snap.active ? "true" : "false");
    }
    char tempBuf[16] = {};
    snprintf(tempBuf, sizeof(tempBuf), "%lu", snap.heartbeatRx);
    if (sink->onRecordField) sink->onRecordField(requestId, "heartbeatRx", tempBuf);
    snprintf(tempBuf, sizeof(tempBuf), "%lu", snap.heartbeatTx);
    if (sink->onRecordField) sink->onRecordField(requestId, "heartbeatTx", tempBuf);

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// Renders one RcDiagnosticsSourceSnapshot as a single whitespace-free token.
// Colon-separated (not "="): the record's own wire format is space-separated
// key=value tokens and no adapter quotes values itself (docs/console-protocol.md
// s.3.5 asks for it; a caller quotes with consoleQuoteValue() - same reasoning
// as the alias/param comma-joining above, which needs no quoting). An
// internal "=" would still parse under a first-"="-split reader, but would
// violate the documented "quote a value containing =" rule for no benefit, so
// this avoids "=" entirely instead.
static void consoleFormatRcSourceSummary(const RcDiagnosticsSourceSnapshot& source, char* out,
                                        size_t outSize) {
    snprintf(out, outSize, "enabled:%s,linked:%s,ageMs:%lu,lostFrames:%lu,failsafe:%s",
             source.enabled ? "true" : "false", source.linked ? "true" : "false",
             (unsigned long)source.ageMs, (unsigned long)source.lostFrames,
             source.failsafe ? "true" : "false");
}

static void consoleExecuteRcStatusSnapshot(uint32_t requestId, const ConsoleRecordSink* sink) {
    RcDiagnosticsSnapshot snap = {};
    captureRcDiagnosticsSnapshot(&snap);

    if (sink->onRecordField) {
        sink->onRecordField(requestId, "mode", snap.mode != nullptr ? snap.mode : "");
    }

    // sources[0]/[1] are always "sbus1"/"sbus2" (fixed order,
    // src/web/rc_diagnostics_snapshot.cpp); "sbus1"/"sbus2" are real JSON keys
    // at sources.sbus1/sources.sbus2 in populateRcDiagnosticsJson()'s output,
    // collapsed to one summary token per source rather than expanded field by
    // field - /api/rc's full shape (sources/channels/digital/mappingProfile/raw)
    // is deeply nested and not scalar-field-shaped.
    char tempBuf[80] = {};
    if (snap.sourceCount > 0 && sink->onRecordField) {
        consoleFormatRcSourceSummary(snap.sources[0], tempBuf, sizeof(tempBuf));
        sink->onRecordField(requestId, "sbus1", tempBuf);
    }
    if (snap.sourceCount > 1 && sink->onRecordField) {
        consoleFormatRcSourceSummary(snap.sources[1], tempBuf, sizeof(tempBuf));
        sink->onRecordField(requestId, "sbus2", tempBuf);
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// system.status.logs (#239): recent log ring history as repeated `item`
// records, not `field` records - the answer is a sequence of log lines, not
// a fixed set of scalar JSON keys, so it does not fit the fields:/JSON-key
// model the other executors above follow (docs/action-registry.yaml carries
// is_query: true with no fields: for this one row - see the comment there).
//
// Deliberately does NOT call recentLogsBodyBuffer()/copyRecentLogs()
// (src/web/api_logs.cpp, GET /api/logs's own path): that buffer is one
// ~6 KB heap allocation sized and synchronised for exactly one caller (the
// web server task) - its own file comment says so. The Console task is a
// second, concurrent caller on a different core, so reusing it would race
// two writers into one unsynchronised buffer. A second dedicated buffer was
// rejected on RAM grounds too (8,580 B free on artoo-esp32 at #239's base
// commit; ~6 KB is over two thirds of that margin for one feature).
//
// Instead this reads the ring directly through getLogBufferCount() and
// copyLogLineAt() (include/web_server.h) - a seam that already existed,
// unused, since #212's ring-sizing work. Each copyLogLineAt() call takes the
// ring's own lock (logMux, src/main.cpp) for exactly one line, then releases
// it; nothing here holds a lock - ring or serial - across the whole listing.
// onRecordItem() (src/tasks/console_task.cpp / src/web/api_console.cpp)
// takes the serial mutex per emitted line for the same reason #219 R1
// established for `operations`: a multi-KB answer must never block Core 1's
// real-time loggers for its own wall-clock duration.
//
// Bounded by construction, not by a paging protocol: LOG_RING_MAX_LINES caps
// the ring at 48 lines (include/log_buffer.h) regardless of log level, so
// this answer's size is a small, fixed ceiling the same way `operations`'
// catalog listing is bounded by its (larger, but still fixed) entry count -
// docs/console-protocol.md s.2.1 the record itself, not a second paging
// mechanism.
//
// Concurrency note: getLogBufferCount() is read once, up front, fixing how
// many lines this answer covers (mirrors fillOperationsResponse() reading
// its command line once for the same reason, src/web/api_console.cpp). If
// the ring is already at full depth and a writer appends between two
// copyLogLineAt() calls, the oldest surviving line shifts by one slot and
// this loop can skip a line it would otherwise have reported - it never
// re-reads a line twice and never reads out of bounds or stale bytes, since
// each call is independently locked and bounds-checked against the ring's
// state at that instant. For a recent-history diagnostic query, an
// occasional dropped line under heavy concurrent logging is the accepted
// trade against the two alternatives above (a second buffer, or one lock
// held across a multi-KB copy).
static void consoleExecuteSystemStatusLogs(uint32_t requestId, const ConsoleRecordSink* sink) {
    size_t total = getLogBufferCount();
    char lineBuf[LOG_LINE_MAX];
    for (size_t i = 0; i < total; ++i) {
        if (copyLogLineAt(i, lineBuf, sizeof(lineBuf)) && sink->onRecordItem) {
            sink->onRecordItem(requestId, lineBuf);
        }
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// dome.api.get-sequence-last-run (#221 remainder): a plain copy under lock
// (seqEvidenceSummary(), src/sequence_run_evidence.cpp), not a paginated
// read - #223's field-based query shape fits directly. It copies only the
// scalar header it emits, never a whole SeqRunEvidence: that record is
// 8284 B on ESP32-P4, and on the stack here it took this op past the
// 8,192 B httpd stack a web Console request runs on (#427). Field names
// and their presence conditions are read straight off populateSeqLastRunJson()
// (src/seq_last_run_json.cpp) for the eight scalar keys the registry's
// fields: list claims (see that entry's own comment for why the nested
// tx/cleanup/warnings/fxScopes/ring-mask keys are deliberately not
// reproduced here): "reason" only when non-empty, "endMs" only when
// non-zero, and every field but "valid" itself only when a run has actually
// been recorded (have == true) - the same "nothing to report yet" shape the
// REST JSON's own early return uses.
static void consoleExecuteDomeApiGetSequenceLastRun(uint32_t requestId, const ConsoleRecordSink* sink) {
    SeqRunSummary ev = {};
    bool have = seqEvidenceSummary(ev);

    if (sink->onRecordField) {
        sink->onRecordField(requestId, "valid", have ? "true" : "false");
    }
    if (have) {
        char tempBuf[16] = {};
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "name", ev.name);
        }
        // ev.source is a raw CommandSource byte (see SeqRunEvidence's own
        // field comment) - populateSeqLastRunJson() emits it as the same
        // unlabelled number, not a translated name, so this matches rather
        // than inventing a friendlier representation the REST answer lacks.
        snprintf(tempBuf, sizeof(tempBuf), "%u", (unsigned)ev.source);
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "source", tempBuf);
            sink->onRecordField(requestId, "outcome", seqRunOutcomeName(ev.outcome));
            sink->onRecordField(requestId, "running",
                               (ev.outcome == SEQ_RUN_RUNNING) ? "true" : "false");
        }
        if (ev.reason[0] != '\0' && sink->onRecordField) {
            sink->onRecordField(requestId, "reason", ev.reason);
        }
        snprintf(tempBuf, sizeof(tempBuf), "%lu", (unsigned long)ev.startMs);
        if (sink->onRecordField) sink->onRecordField(requestId, "startMs", tempBuf);
        if (ev.endMs != 0) {
            snprintf(tempBuf, sizeof(tempBuf), "%lu", (unsigned long)ev.endMs);
            if (sink->onRecordField) sink->onRecordField(requestId, "endMs", tempBuf);
        }
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// dome.api.list-sequences / dome.api.list-builtin-sequences (#221 remainder):
// item-indexed queries, the same no-fields:/is_query:-true shape #239
// established for system.status.logs above - the answer is a sequence of
// item records (one per stored/catalog sequence), not scalar JSON keys.
// Each item line mirrors the matching REST row's own fields
// (handleSeqListGet()/handleSeqBuiltinsGet(), src/web/api_seq.cpp),
// colon-separated per-field rather than "=" - the same
// consoleFormatRcSourceSummary() convention above, so a value can never be
// mistaken for a second key=value pair on the wire. Two things are on the
// REST rows only: the Learned row's `id`, and what the Sequences list shows
// in its row cells (#441) - the Learned row's stepCount, lengthMs, purpose
// and purposeCut and the Factory row's lengthMs. Both stores are
// small and fully in-memory (at most SEQ_INDEX_CAPACITY = 10 on every board,
// even where the board's save cap is lower; the Factory catalog is a
// flash-resident const table), so - like system.status.logs' bounded ring -
// no separate paging protocol is needed.
static void consoleExecuteDomeApiListSequences(uint32_t requestId, const ConsoleRecordSink* sink) {
    for (uint8_t i = 0; i < seqStoreIndexCount(); ++i) {
        const SeqIndexEntry* e = seqStoreIndexAt(i);
        if (e == nullptr) continue;
        if (sink->onRecordItem) {
            char itemBuf[160];
            // "retrained" mirrors handleSeqListGet()'s own check: a Learned
            // Sequence that shadows a Factory one by name.
            snprintf(itemBuf, sizeof(itemBuf),
                     "%s toggleGroup:%s suppressMs:%lu source:%s modified:%s valid:%s retrained:%s",
                     e->name, seqToggleGroupToString(e->toggleGroup), (unsigned long)e->suppressMs,
                     e->source, e->modified ? "true" : "false", e->valid ? "true" : "false",
                     (sequenceCatalogFind(e->name) != nullptr) ? "true" : "false");
            sink->onRecordItem(requestId, itemBuf);
        }
    }
    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

static void consoleExecuteDomeApiListBuiltinSequences(uint32_t requestId,
                                                       const ConsoleRecordSink* sink) {
    for (uint8_t i = 0; i < sequenceCatalogCount(); ++i) {
        const SequenceEntry* e = sequenceCatalogAt(i);
        if (e == nullptr) continue;
        if (sink->onRecordItem) {
            // 320, not 160 like list-sequences above: purpose is free
            // operator-facing prose (up to 159 bytes on the longest Factory
            // entry today, src/tasks/sequence_catalog.cpp's DM:RESET), not a
            // handful of short fixed fields - sized with real margin above
            // the measured longest entry rather than snprintf's silent
            // truncation being the only thing standing between this and a
            // clipped purpose string.
            char itemBuf[320];
            snprintf(itemBuf, sizeof(itemBuf), "%s toggleGroup:%s suppressMs:%lu stepCount:%u purpose:%s",
                     e->name, seqToggleGroupToString(e->toggleGroup), (unsigned long)e->suppressMs,
                     (unsigned)e->stepCount, (e->purpose != nullptr) ? e->purpose : "");
            sink->onRecordItem(requestId, itemBuf);
        }
    }
    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

#if PA_HEAP_PROFILE
// system.api.get-profiler (#224). Registered only on a profiler build, and
// only reachable there: consoleExecuteCommand()'s build guard answers
// not-in-this-build for this row on every other image before dispatch is
// consulted at all, so a row registered unconditionally would be dead weight
// in the flash table of every non-profiler build.
//
// profilerRead() (include/api_profiler.h) is the same one-shot read
// buildProfilerJson() renders; the Console does not reach into the profiler's
// muxed state itself, and does not emit JSON. The rendering lives in
// include/console_profiler_view.h so that the half of this executor a host can
// exercise - field names, item shapes, the measurement disclosure - is
// compiled into the native test binary even though the measurement itself is
// ESP32-only.
//
// The reading is a 512-byte stack local (measured for a 32-bit target, not
// estimated), not a static: consoleExecuteCommand() is entered from both the
// Console task and the web request handler, and nothing serialises them yet
// (#229 owns that), so a shared static buffer would let one adapter's
// in-flight snapshot corrupt the other's. The Console task has 5120 B of
// stack (src/main.cpp), and the request-lifecycle ring is streamed one
// 36-byte entry at a time rather than copied, for the same budget.
static void consoleExecuteSystemApiGetProfiler(uint32_t requestId, const ConsoleRecordSink* sink) {
    ProfilerReading reading = {};
    profilerRead(&reading);
    consoleEmitProfilerReading(requestId, reading, profilerRequestTraceCount(),
                               profilerRequestTraceAt, sink);
}
#endif  // PA_HEAP_PROFILE

// sound.api.get-mood-map (#221): the api-named READ of the four masks
// sound.config.mood-category-map writes - two typed views of one value, the
// same relationship sound.config.volume has to sound.action.set-volume. Both
// go through consoleEmitMoodCategoryMasks() above, so there is one emitter and
// no way for the two rows to answer differently.
static void consoleExecuteSoundApiGetMoodMap(uint32_t requestId, const ConsoleRecordSink* sink) {
    consoleEmitMoodCategoryMasks(requestId, sink);
    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// sound.api.get-catalog (#221): the cached CHIRP catalog, read through
// audioGetCatalogEntries() (include/audio_task.h) - the same accessor
// handleAudioCatalogGet() hands to its chunked writer (src/web/api_audio.cpp).
//
// Answered as one `ready` field followed by one `item` per entry: the
// composition of the two record types docs/console-protocol.md s.3.1 already
// defines, not a new shape. `ready` is the only scalar top-level key
// fillCatalogResponse() emits, and it is load-bearing - without it an empty
// answer cannot be told apart from a catalog that has not been enumerated yet.
// The bank directory that REST returns beside the entries stays REST-only, the
// documented-subset precedent dome.api.get-sequence-last-run set.
//
// A backend with no catalog answers not-in-this-build rather than an empty
// list, matching the REST route's own 404 - see consoleAnswerCatalogUnsupported()
// (include/console_direct_action_sound.h) for why that is the right token. It
// is answered here through onRecordEnd rather than that helper's onRecordResult
// because the cascade has already opened a `begin` record for a query.
//
// Bounded by AUDIO_CATALOG_MAX_ENTRIES (300, include/audio_driver.h), so the
// answer has a fixed ceiling the same way `operations` and system.status.logs
// do, and needs no paging protocol of its own. The entry table is owned by the
// audio driver on Core 0 and refreshed only by AudioTask; the count is read
// once, up front, the same way system.status.logs fixes its own depth.
static void consoleExecuteSoundApiGetCatalog(uint32_t requestId, const ConsoleRecordSink* sink) {
    if (!consoleAudioCatalogSupported()) {
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_UNAVAILABLE,
                             CONSOLE_REASON_NOT_IN_THIS_BUILD);
        }
        return;
    }

    if (sink->onRecordField) {
        sink->onRecordField(requestId, "ready", audioIsCatalogReady() ? "true" : "false");
    }

    // Pointer AND count re-read together on every iteration, not captured once.
    // A catalog refresh runs on AudioTask, a separate task on this same core, and
    // AudioDriverChirp::ensureEntryStorage() (src/drivers/audio_chirp.cpp) grows
    // the entry array by delete[]/new - its callers zero the count *before* the
    // swap precisely so a concurrent reader sees an empty catalog rather than a
    // freed pointer. That mitigation only works for a reader that re-reads both
    // together, which is what this loop does; capturing the pair once (the shape
    // GET /api/audio/catalog's chunked writer uses, src/web/api_audio.cpp) leaves
    // the window open. Two virtual calls per entry, at most 300, on an
    // operator-typed query.
    uint16_t count = 0;
    (void)audioGetCatalogEntries(&count);
    for (uint16_t i = 0; i < count; ++i) {
        uint16_t liveCount = 0;
        const AudioCatalogEntry* entries = audioGetCatalogEntries(&liveCount);
        if (entries == nullptr || i >= liveCount) {
            break;  // refreshed out from under us; the listing ends where it is
        }
        if (sink->onRecordItem) {
            char itemBuf[96];
            // fillCatalogResponse()'s own per-entry keys, colon-separated per
            // field rather than "=" - the same convention dome.api.list-sequences
            // uses, so an item value can never be read as a second key=value pair
            // on the wire.
            snprintf(itemBuf, sizeof(itemBuf), "bank:%u page:%c index:%u name:%s",
                     (unsigned)entries[i].bank, entries[i].page, (unsigned)entries[i].index,
                     entries[i].name);
            sink->onRecordItem(requestId, itemBuf);
        }
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// system.api.get-identity (#221): the two ConfigSnapshot fields GET
// /api/identity answers with, under formatIdentityJson()'s own JSON keys
// (src/web/api_identity_serializers.cpp). The manifest that route also emits
// (`board_capabilities`/`build_flags`, and `board`) is deliberately not
// reproduced - see this row's registry comment for both reasons.
static void consoleExecuteSystemApiGetIdentity(uint32_t requestId, const ConsoleRecordSink* sink) {
    ConfigSnapshot snap = {};
    configCacheRead(&snap);

    if (sink->onRecordField) {
        sink->onRecordField(requestId, "droidName", snap.system.droid_name);
        sink->onRecordField(requestId, "mdnsUseName",
                            snap.system.mdns_use_name ? "true" : "false");
    }
    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// system.api.get-validation (#221): captureValidationSnapshot() - the same
// Zone Snapshot handleValidationGet() takes (src/web/api_validation.cpp) -
// rendered as populateValidationJson()'s five real top-level keys. `updatedMs`
// is the one scalar; `drive`, `domeLink`, `audio` and `rc` are nested objects
// collapsed to one whitespace-free summary token each, the shape
// consoleFormatRcSourceSummary() above already sets for exactly this problem.
// Each token carries the sub-keys that decide whether a validation run passed,
// under those sub-keys' own JSON names.
static void consoleExecuteSystemApiGetValidation(uint32_t requestId, const ConsoleRecordSink* sink) {
    ValidationSnapshot snap = {};
    captureValidationSnapshot(&snap);

    char tempBuf[160] = {};
    snprintf(tempBuf, sizeof(tempBuf), "%lu", (unsigned long)snap.updatedMs);
    if (sink->onRecordField) sink->onRecordField(requestId, "updatedMs", tempBuf);

    snprintf(tempBuf, sizeof(tempBuf),
             "estop:%s,webDriveExpired:%s,sbusSignalLost:%s,sbusHwFailsafe:%s,failsafeCount:%lu,"
             "triggerToZeroMs:%lu,watchdogMs:%lu",
             snap.drive.estop ? "true" : "false", snap.drive.webDriveExpired ? "true" : "false",
             snap.drive.sbusSignalLost ? "true" : "false",
             snap.drive.sbusHwFailsafe ? "true" : "false", (unsigned long)snap.drive.failsafeCount,
             (unsigned long)snap.drive.triggerToZeroMs, (unsigned long)snap.drive.watchdogMs);
    if (sink->onRecordField) sink->onRecordField(requestId, "drive", tempBuf);

    snprintf(tempBuf, sizeof(tempBuf), "state:%s,hbTx:%lu,hbRx:%lu,lastRxMs:%ld",
             snap.domeLink.state != nullptr ? snap.domeLink.state : "",
             (unsigned long)snap.domeLink.hbTx, (unsigned long)snap.domeLink.hbRx,
             (long)snap.domeLink.lastRxMs);
    if (sink->onRecordField) sink->onRecordField(requestId, "domeLink", tempBuf);

    snprintf(tempBuf, sizeof(tempBuf), "enabled:%s,active:%s,activeMood:%u,randomMin:%u,randomMax:%u",
             snap.audio.enabled ? "true" : "false", snap.audio.active ? "true" : "false",
             (unsigned)snap.audio.activeMood, (unsigned)snap.audio.randomMin,
             (unsigned)snap.audio.randomMax);
    if (sink->onRecordField) sink->onRecordField(requestId, "audio", tempBuf);

    // sources[] is collapsed to its count rather than expanded: rc.status.snapshot
    // is the Console row that carries per-source RC detail, and reproducing it
    // here would be a second answer to one question.
    snprintf(tempBuf, sizeof(tempBuf), "mode:%s,timeoutMs:%lu,sources:%u",
             snap.rc.mode != nullptr ? snap.rc.mode : "", (unsigned long)snap.rc.timeoutMs,
             (unsigned)snap.rc.sourceCount);
    if (sink->onRecordField) sink->onRecordField(requestId, "rc", tempBuf);

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// rc.api.get-bindable-actions (#221): item-indexed over ACTION_REGISTRY[]
// (src/web/action_registry.cpp) - the same table GET /api/actions serializes,
// read element by element the way dome.api.list-sequences reads
// seqStoreIndexAt(), not through that route's chunked JSON writer (which is
// file-static in src/web/api_actions_json.cpp anyway). Each item mirrors the
// REST row's own key names for the fields an operator binding an RC channel
// needs: the token POST /api/rc/map accepts, whether the action is testable,
// and whether it is a one-shot button. The prose fields (display_name,
// description) stay REST-only - `help <op>` is the Console's own answer for
// those, and repeating them here would put the same 9 KB of text on the wire
// twice.
static void consoleExecuteRcApiGetBindableActions(uint32_t requestId,
                                                  const ConsoleRecordSink* sink) {
    for (size_t i = 0; i < ACTION_REGISTRY_SIZE; ++i) {
        if (sink->onRecordItem) {
            char itemBuf[128];
            snprintf(itemBuf, sizeof(itemBuf),
                     "%s token:%s domain:%s safetyCritical:%s testable:%s oneShot:%s",
                     ACTION_REGISTRY[i].name, robotActionIdToString(ACTION_REGISTRY[i].id),
                     ACTION_REGISTRY[i].domain,
                     ACTION_REGISTRY[i].safety_critical ? "true" : "false",
                     robotActionIsWebTestable(ACTION_REGISTRY[i].id) ? "true" : "false",
                     robotActionIsOneShotButton(ACTION_REGISTRY[i].id) ? "true" : "false");
            sink->onRecordItem(requestId, itemBuf);
        }
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                         CONSOLE_REASON_NONE);
    }
}

// system.api.get-components (#340): item-indexed over COMPONENT_CATEGORIES[]
// and COMPONENT_PARTS[] (src/component_registry.cpp), the same two tables
// GET /api/identity/components serializes, read element by element the way
// rc.api.get-bindable-actions reads ACTION_REGISTRY[] rather than through that
// route's chunked JSON writer (which is file-static in
// src/web/api_identity_serializers.cpp anyway).
//
// Categories come first because they carry the answer an operator at a serial
// console is usually after -- which sound module this controller is actually
// running -- and the parts that follow are the lineup it was chosen from. Each
// item names its own kind, so "sound" the category and a part in it can never
// be read as the same row. `-` is the absent value throughout: no member
// setting, no active member, no Board Capability Gate.
//
// Each family with a member setting is named explicitly rather than keyed off
// memberKey, because each brings its own accessor: Sound's and the body servo
// controller's are boot-latched, the Radio Controller's is the saved choice (nothing on the controller runs
// on the radio), resolved the way GET /api/identity/components resolves it.
// The Foot Drive's is the backend DriveTask was bound to at boot, reported only
// on an image where the family has a member setting (componentCategoryMemberKey()).
// Reusing one family's accessor for another would report its member under the
// wrong family's name.
//
// One buffer for both loops: this runs on the Console task, whose worst-case
// static chain is a measured constant ADR 0040's checker re-derives from the
// linked image, so two buffers in two scopes is a frame this row does not need
// to cost. 256 B against a longest row of 215 today (`hoverboard`, the one part
// carrying a Board Capability Gate name; 216 on an image that leaves it out);
// snprintf truncates in silence, so the margin is the guard, and
// test_console_module asserts every part item still ends in its last field.
static void consoleExecuteSystemApiGetComponents(uint32_t requestId,
                                                 const ConsoleRecordSink* sink) {
    if (sink->onRecordItem) {
        char itemBuf[256];

        for (size_t i = 0; i < COMPONENT_CATEGORY_TABLE_SIZE; ++i) {
            const ComponentCategoryEntry& cat = COMPONENT_CATEGORIES[i];
            const ComponentPartEntry* active = nullptr;
            if (cat.id == COMPONENT_CATEGORY_SOUND) {
                active = componentPartByValue(configCacheReadActiveSoundMember());
            } else if (cat.id == COMPONENT_CATEGORY_BODY_SERVO_CONTROLLER) {
                active = componentPartByValue(configCacheReadActiveBodyServoMember());
            } else if (cat.id == COMPONENT_CATEGORY_RADIO_CONTROLLER) {
                active = componentResolveRadio(configCacheReadRcMember());
            } else if (cat.id == COMPONENT_CATEGORY_FOOT_DRIVE &&
                       componentCategoryMemberKey(cat) != nullptr) {
                active = driveActiveFootDriveMember().part;
            }
            const char* memberKey = componentCategoryMemberKey(cat);
            snprintf(itemBuf, sizeof(itemBuf),
                     "category:%s name:%s selectable:%u memberKey:%s activeMember:%s", cat.token,
                     cat.name, (unsigned)componentCategorySelectableCount(cat.id),
                     memberKey != nullptr ? memberKey : "-",
                     active != nullptr ? active->id : "-");
            sink->onRecordItem(requestId, itemBuf);
        }

        for (size_t i = 0; i < COMPONENT_PART_COUNT; ++i) {
            const ComponentPartEntry& part = COMPONENT_PARTS[i];
            snprintf(itemBuf, sizeof(itemBuf),
                     "part:%s name:%s category:%s protocol:%s status:%s confirmedOnDroid:%s "
                     "capabilities:%u included:%s boardCapability:%s",
                     part.id, part.name, componentCategory(part.category)->token, part.protocol,
                     part.status == COMPONENT_STATUS_SUPPORTED ? "supported" : "roadmap",
                     part.confirmedOnDroid ? "true" : "false", (unsigned)part.capabilities,
                     part.included ? "true" : "false", part.gate != nullptr ? part.gate : "-");
            sink->onRecordItem(requestId, itemBuf);
        }
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                          CONSOLE_REASON_NONE);
    }
}

// servo.api.get-outputs (#362): the rows GET /api/servo/outputs answers, one
// item per live Servo Output - what it drives, the band its widths are clamped
// into, and where it has been told to be. This is the bench side's read: on a
// FireBeetle 2 whose WiFi is not up the Console is the only route to the rows,
// and before it existed a builder there could not see their wiring at all.
//
// Read through the two functions the REST handler reads through -
// configCacheReadServoOutput() for the row, captureServoOutputCommanded() for
// the position - so the adapters cannot disagree about an Output (ADR 0036).
// The keys are the REST answer's JSON names, and `-` is the absent value, as in
// system.api.get-components: no name, no Part, no pulse, and no reason to be
// limp while there is a pulse. `limp` is the REST answer's token, read through
// the same servoLimpReasonToString(), so a bench sheet reads a timed Output
// Release (`release`, #443) exactly as a page does. Both widths are commanded;
// nothing on the droid reads a servo back.
//
// A row (72 B) and one line on the Console task's measured chain. The longest
// line is 165 B - an expander's address, four Parts at the longest id, the two
// four-digit band widths, no pulse, a three-digit nudge count and
// `limp:unreachable`; a pulsing line carries two more widths and `limp:-`,
// 161 B - against 192, and snprintf truncates in silence, so the margin is the
// guard.
//
// With a PCA9685 the chosen body servo controller, one item more after the
// rows: the expander's address, the span it owns and whether it is answering,
// the facts GET /api/servo/outputs reports as `expander` (#444).
static void consoleExecuteServoApiGetOutputs(uint32_t requestId, const ConsoleRecordSink* sink) {
    if (sink->onRecordItem) {
        char itemBuf[192];
        const uint8_t count = configCacheServoOutputCount();
        for (uint8_t i = 0; i < count; ++i) {
            ServoOutputRow row = {};
            if (!configCacheReadServoOutput(i, &row)) {
                break;
            }

            char address[SERVO_OUTPUT_ADDRESS_STR_MAX + 1] = {};
            servoOutputFormatAddress(address, sizeof(address), row.driver, row.channel);
            const char* name = servoOutputAddressName(row.driver, row.channel);

            // Every Part the Output drives, not the first: a ganged wire names
            // all of them (ADR 0050).
            char parts[SERVO_OUTPUT_PART_SLOTS * (SERVO_OUTPUT_PART_ID_MAX + 1) + 1] = {};
            size_t used = 0;
            const uint8_t partCount = servoOutputPartCount(row);
            for (uint8_t slot = 0; slot < partCount; ++slot) {
                const int wrote = snprintf(parts + used, sizeof(parts) - used, "%s%s",
                                           slot == 0 ? "" : ",", servoOutputPartAt(row, slot));
                if (wrote < 0 || (size_t)wrote >= sizeof(parts) - used) {
                    break;
                }
                used += (size_t)wrote;
            }

            const ServoPulseBand band = servoComponentBand(row.component);
            ServoOutputCommandedSnapshot commanded = {};
            captureServoOutputCommanded(row.driver, row.channel, &commanded);

            // The name is what the board prints, and a FireBeetle 2 prints a
            // space in it (GPIO 49): quoted, so the item stays one token per
            // value on the wire, the way a record's human text is.
            char nameQuoted[24];  // the longest label, "GPIO 51", quoted, with room
            const int head = snprintf(itemBuf, sizeof(itemBuf),
                                      "address:%s name:%s parts:%s bandLoUs:%u bandHiUs:%u ",
                                      address,
                                      name[0] != '\0'
                                          ? consoleQuoteValue(name, nameQuoted, sizeof(nameQuoted))
                                          : "-",
                                      used > 0 ? parts : "-", (unsigned)band.lo,
                                      (unsigned)band.hi);
            if (head > 0 && (size_t)head < sizeof(itemBuf)) {
                if (commanded.pulsing) {
                    snprintf(itemBuf + head, sizeof(itemBuf) - (size_t)head,
                             "commandedUs:%u targetUs:%u nudgesDone:%u limp:-",
                             (unsigned)commanded.nowUs, (unsigned)commanded.targetUs,
                             (unsigned)commanded.nudgesDone);
                } else {
                    snprintf(itemBuf + head, sizeof(itemBuf) - (size_t)head,
                             "commandedUs:- targetUs:- nudgesDone:%u limp:%s",
                             (unsigned)commanded.nudgesDone,
                             servoLimpReasonToString(commanded.limp));
                }
            }
            sink->onRecordItem(requestId, itemBuf);
        }

        const ServoExpanderFacts expander = servoTaskExpanderFacts();
        if (expander.chosen) {
            snprintf(itemBuf, sizeof(itemBuf), "expander:pca9685 address:0x%02X outputs:%s answering:%s",
                     (unsigned)expander.address, PCA9685_OUTPUT_SPAN,
                     expander.answering ? "true" : "false");
            sink->onRecordItem(requestId, itemBuf);
        }
    }

    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                          CONSOLE_REASON_NONE);
    }
}

// =============================================================================
// Status executor dispatch table (#223)
//
// One dispatch point that resolves a catalog entry to an executor - not a
// chain of strcmp prefixes bolted beside the meta-command checks. This is the
// seam #220/#224/#225/#226 (actions, profiling, survival, config) extend:
// adding an executor is adding a row here, not editing consoleExecuteCommand's
// control flow.
// =============================================================================

typedef void (*ConsoleStatusExecutorFn)(uint32_t requestId, const ConsoleRecordSink* sink);

struct ConsoleStatusExecutorEntry {
    const char* operationName;
    ConsoleStatusExecutorFn executor;
};

static const ConsoleStatusExecutorEntry g_statusExecutors[] = {
    {"system.status.health", consoleExecuteSystemStatusHealth},
    {"system.status.wifi", consoleExecuteSystemStatusWifi},
#if PA_CAP_HOSTED_WIFI
    {"system.status.hosted-link", consoleExecuteSystemStatusHostedLink},
#endif
    {"dome.status.current", consoleExecuteDomeStatusCurrent},
    {"sound.status.current", consoleExecuteSoundStatusCurrent},
    {"dome.status.serial-link", consoleExecuteDomeStatusSerialLink},
    {"rc.status.snapshot", consoleExecuteRcStatusSnapshot},
    {"system.status.logs", consoleExecuteSystemStatusLogs},
    {"dome.api.get-sequence-last-run", consoleExecuteDomeApiGetSequenceLastRun},
    {"dome.api.list-sequences", consoleExecuteDomeApiListSequences},
    {"dome.api.list-builtin-sequences", consoleExecuteDomeApiListBuiltinSequences},
    {"sound.api.get-mood-map", consoleExecuteSoundApiGetMoodMap},
    {"sound.api.get-catalog", consoleExecuteSoundApiGetCatalog},
    {"system.api.get-identity", consoleExecuteSystemApiGetIdentity},
    {"system.api.get-components", consoleExecuteSystemApiGetComponents},
    {"system.api.get-validation", consoleExecuteSystemApiGetValidation},
    {"rc.api.get-bindable-actions", consoleExecuteRcApiGetBindableActions},
    {"servo.api.get-outputs", consoleExecuteServoApiGetOutputs},
#if PA_HEAP_PROFILE
    {"system.api.get-profiler", consoleExecuteSystemApiGetProfiler},
#endif
};
static const size_t kStatusExecutorCount =
    sizeof(g_statusExecutors) / sizeof(g_statusExecutors[0]);

static ConsoleStatusExecutorFn consoleFindStatusExecutor(const char* operationName) {
    if (operationName == nullptr) {
        return nullptr;
    }
    for (size_t i = 0; i < kStatusExecutorCount; ++i) {
        if (strcmp(g_statusExecutors[i].operationName, operationName) == 0) {
            return g_statusExecutors[i].executor;
        }
    }
    return nullptr;
}

// =============================================================================
// Private: non-motion action dispatch (#220/#221, ADR 0036)
//
// Every action entry that is RC-bindable (ACTION_REGISTRY[], canonical names
// verbatim - src/web/action_registry.cpp) and not analog runs from here
// through dispatchRcTriggerActionTest() (include/rc_input.h): the SAME
// dispatch core the REST /api/actions/test route and the live RC trigger
// path share. Motion (analog) actions stay CONSOLE_REASON_NOT_EXECUTABLE
// below, unchanged - #222 (drive safety) wires them through the
// drive/dome-speed backbone instead, never through this path. Of the
// payload-needing targets (robotActionNeedsPayload()), only
// DOME_ACTION_MARCDUINO_SEQ/CMD are validated and dispatched here (#221) -
// see consoleExecuteAction()'s own comment for why dome.action.dome-sequence
// stays CONSOLE_REASON_EXECUTOR_NOT_READY. There is exactly one guard core
// and one dispatch core; this section only maps their results onto Console
// Records.
// =============================================================================

// Multi-record "invalid" response naming the offending argument key - the
// "with the key named" half of docs/console-protocol.md s.1.2 / #221
// criterion 2 the single-record onRecordResult() sink call has no field
// for. Reused by schema failures (unknown/missing/out-of-range) and the
// Marcduino payload's own format check below.
//
// `accepts`, when the caller has one, is what the argument would have taken -
// an Apply Core's refusal carries it (consoleEmitApplyRefusal() below).
static void consoleEmitArgFailure(uint32_t requestId, const char* operationName,
                                  const char* badKey, ConsoleReason reason,
                                  const ConsoleRecordSink* sink, const char* accepts = nullptr) {
    if (sink->onRecordBegin) {
        sink->onRecordBegin(requestId, operationName);
    }
    if (sink->onRecordField) {
        sink->onRecordField(requestId, "argument", badKey != nullptr ? badKey : "");
    }
    // A word that names none of the running board's Outputs is refused with the
    // words that do (ADR 0033 Amendment 2026-09-19): `accepts=` is this board's
    // labels and the extras, so `target=aux1` on the Artoo answers
    // accepts=ARM1,ARM2,ARM3,ARM4,ARM5,both rather than leaving the builder to
    // guess what the board prints.
    const ConsoleCatalogEntry* entry = consoleCatalogFindByName(operationName);
    if (accepts != nullptr && accepts[0] != '\0') {
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "accepts", accepts);
        }
    } else if (reason == CONSOLE_REASON_OUT_OF_RANGE && badKey != nullptr && entry != nullptr &&
        entry->params != nullptr && sink->onRecordField) {
        for (const ConsoleParamDescriptor* p = entry->params; p->name != nullptr; ++p) {
            if (p->board_output && strcmp(p->name, badKey) == 0) {
                char joined[CONSOLE_OUTPUT_WORDS_MAX];
                char quoted[CONSOLE_OUTPUT_WORDS_MAX];
                sink->onRecordField(requestId, "accepts",
                                    consoleOutputWords(*p, joined, sizeof(joined), quoted,
                                                       sizeof(quoted)));
                break;
            }
        }
    }
    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_INVALID, reason);
    }
}

// An Apply Core refused the write: answer from its refusal data, never from
// its sentence (ADR 0011 amended 2026-09-25, #425) - the argument the builder
// typed, the core's reason as its Console token, and `accepts=` when the
// refusal says what would be taken. `argument` is the caller's: each adapter
// maps the core's field back to the Console argument that carried it.
static void consoleEmitApplyRefusal(uint32_t requestId, const char* operationName,
                                    const char* argument, const ApplyRefusal& refusal,
                                    const ConsoleRecordSink* sink) {
    consoleEmitArgFailure(requestId, operationName, argument,
                          consoleReasonFromApplyRefusal(refusal.reason), sink, refusal.accepts);
}

// The registry schema's answer for an op that writes a Setting. It rules on
// the op's arguments - one it does not take, one it needs and was not sent, a
// word outside a selector's enum (`key=` scoping which Settings a row writes) -
// but not on a Setting's VALUE: a number the schema's type cannot hold is left
// to the Setting's declaration (src/config_settings.cpp), which refuses it
// with what it takes, as HTTP does (ADR 0068, amended 2026-09-26). The
// registry carries no range for a Setting's param, so the type is the only
// value check the schema could make. True when it answered.
static bool consoleRefuseSettingArgKeys(uint32_t requestId, const char* operationName,
                                        const ConsoleParamDescriptor* params,
                                        ConsoleArgSchemaStatus status, const char* badKey,
                                        const ConsoleRecordSink* sink) {
    if (status == CONSOLE_ARG_SCHEMA_OK) {
        return false;
    }
    if (status == CONSOLE_ARG_SCHEMA_OUT_OF_RANGE && params != nullptr) {
        for (const ConsoleParamDescriptor* p = params; p->name != nullptr; ++p) {
            if (strcmp(p->name, badKey) == 0 && p->enum_values == nullptr && !p->board_output) {
                return false;  // a Setting's value: its declaration answers
            }
        }
    }
    const ConsoleReason reason = status == CONSOLE_ARG_SCHEMA_UNKNOWN_KEY
                                     ? CONSOLE_REASON_UNKNOWN_ARGUMENT
                                 : status == CONSOLE_ARG_SCHEMA_MISSING_REQUIRED
                                     ? CONSOLE_REASON_MISSING_ARGUMENT
                                     : CONSOLE_REASON_OUT_OF_RANGE;
    consoleEmitArgFailure(requestId, operationName, badKey, reason, sink);
    return true;
}

// A value checked by its Setting's declaration, the check HTTP makes: false,
// with the refusal answered on `argument` with the Setting's reason and accepts.
// noinline, deliberately: the refusal is live only here, so it never joins the
// frame of an executor on the Console chain's deepest route (the volume write,
// tools/task_stack_recipes.json). No sentence is formatted - the Console answers
// from the refusal's data.
static bool __attribute__((noinline)) consoleCheckSettingArg(
    uint32_t requestId, const char* operationName, const char* argument,
    const ConfigSetting& setting, const char* raw, int32_t* value, const ConsoleRecordSink* sink) {
    ApplyRefusal refusal;
    if (configSettingCheck(setting, raw, setting.form, value, &refusal, nullptr, 0)) {
        return true;
    }
    consoleEmitApplyRefusal(requestId, operationName, argument, refusal, sink);
    return false;
}

// Argument-parse failures (malformed quoting/escaping/UTF-8, or too many
// key=value pairs) have no single offending key - consoleParseArgs() never
// got far enough to resolve one - so this answers without a field record,
// matching every other guard path's single-result shape (docs/console-
// protocol.md s.3.1).
static void consoleEmitArgParseError(uint32_t requestId, ConsoleArgParseStatus status,
                                     const ConsoleRecordSink* sink) {
    ConsoleReason reason = (status == CONSOLE_ARGS_PARSE_TOO_MANY) ? CONSOLE_REASON_LINE_TOO_LONG
                                                                    : CONSOLE_REASON_MALFORMED_ARGUMENT;
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_INVALID, reason);
    }
}

// Resolve a catalog operation name to the RobotActionId it dispatches as,
// reusing ACTION_REGISTRY[] (the same canonical-name<->RobotActionId table
// GET /api/actions and the RC mapping UI already use) rather than a second
// name<->id table. Returns false when this operation has no RC-bindable
// target at all (drive/dome-speed motion aside, that covers every config
// and status entry, and every action #221-#227 still own).
static bool consoleFindRobotActionId(const char* canonicalName, RobotActionId* out) {
    for (size_t i = 0; i < ACTION_REGISTRY_SIZE; ++i) {
        if (strcmp(ACTION_REGISTRY[i].name, canonicalName) == 0) {
            *out = ACTION_REGISTRY[i].id;
            return true;
        }
    }
    return false;
}

// Maps the dispatch core's adapter-agnostic outcome onto a Console outcome +
// reason. Every outcome rcDispatchSingleAction()/dispatchRcTriggerActionTest()
// can produce is handled; there is no default case so a future
// RcDispatchOutcome addition fails this switch at compile time instead of
// silently falling through to a wrong reason. The last three are a
// dome.action.marcduino-command line the body owns and did not run (#449); an
// undriven Output answers what the servo.action.* rows answer for it.
static ConsoleOutcome consoleMapDispatchOutcome(RcDispatchOutcome outcome, ConsoleReason* outReason) {
    switch (outcome) {
        case RcDispatchOutcome::kQueued:
            *outReason = CONSOLE_REASON_NONE;
            return CONSOLE_OUTCOME_QUEUED;
        case RcDispatchOutcome::kQueueFull:
            *outReason = CONSOLE_REASON_QUEUE_FULL;
            return CONSOLE_OUTCOME_QUEUE_FULL;
        case RcDispatchOutcome::kBlockedByState:
            *outReason = CONSOLE_REASON_TEMPORARILY_UNAVAILABLE;
            return CONSOLE_OUTCOME_UNAVAILABLE;
        case RcDispatchOutcome::kBlockedByEstop:
            *outReason = CONSOLE_REASON_BLOCKED_BY_STATE;
            return CONSOLE_OUTCOME_BLOCKED;
        case RcDispatchOutcome::kOutputUndriven:
            *outReason = CONSOLE_REASON_COMPONENT_DISABLED;
            return CONSOLE_OUTCOME_UNAVAILABLE;
        case RcDispatchOutcome::kNotExecutable:
            *outReason = CONSOLE_REASON_NOT_EXECUTABLE;
            return CONSOLE_OUTCOME_UNAVAILABLE;
    }
    *outReason = CONSOLE_REASON_NONE;
    return CONSOLE_OUTCOME_INTERNAL_ERROR;
}

// RcTriggerBinding::marcduinoPayload[16] (include/rc_action_types.h) is the
// live RC mapping page's own payload field size - the "existing handler"
// contract a Console-typed value is held to (no widening): a real RC
// binding can never carry more than 15 characters + NUL, so neither can a
// Console argument that reaches the same dispatch core.
static const size_t kMarcduinoPayloadMax = 16;

// Maps evaluateActionTestGuard()'s result onto a Console outcome/reason and
// answers a single result record - the shape every guard-refused action
// answers with, shared by consoleExecuteAction() below (the ACTION_REGISTRY[]
// canonical-name path) and consoleExecuteDirectTestBindable() (the by-token
// path, #221 remainder) so the two mappings cannot drift apart. Only called
// once `guard != ACTION_TEST_ALLOWED` is already known.
static void consoleAnswerActionGuardResult(uint32_t requestId, ActionTestGuardResult guard,
                                           RobotActionId target, const ConsoleRecordSink* sink) {
    ConsoleOutcome outcome = CONSOLE_OUTCOME_BLOCKED;
    ConsoleReason reason = CONSOLE_REASON_BLOCKED_BY_STATE;
    if (guard == ACTION_TEST_ACTION_NOT_TESTABLE) {
        // This guard result conflates two different reasons nothing runs
        // (matching the REST route's coarser HTTP shape); the Console can be
        // more precise since #220 already has robotActionIsAnalog() in
        // scope. Motion/analog targets are permanently outside this
        // single-shot mechanism (#222 wires them through the drive/
        // dome-speed backbone instead, never through
        // dispatchRcTriggerActionTest()).
        outcome = CONSOLE_OUTCOME_UNAVAILABLE;
        reason = robotActionIsAnalog(target) ? CONSOLE_REASON_NOT_EXECUTABLE
                                             : CONSOLE_REASON_EXECUTOR_NOT_READY;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, outcome, reason);
    }
}

// Executes one resolved RC-bindable action through the existing guard core
// (evaluateActionTestGuard(), include/api_actions.h - reused verbatim, not
// duplicated) and the existing dispatch core, then answers with a single
// type=result record (guard paths never begin/end a multi-record response,
// matching every other guard path in this module) - except the two
// Marcduino targets' own argument failures, which name the key (see
// consoleEmitArgFailure() above).
static void consoleExecuteAction(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                 RobotActionId target, ConsoleCommandSource source,
                                 const ConsoleArgs& args, const ConsoleRecordSink* sink) {
    bool webControlEnabled = false;
    taskENTER_CRITICAL(&robotStateMux);
    webControlEnabled = robotState.webControlEnabled;
    taskEXIT_CRITICAL(&robotStateMux);

    ActionTestGuardResult guard = evaluateActionTestGuard(target, webControlEnabled);

    // evaluateActionTestGuard() blocks every payload-needing target
    // unconditionally - correct for its only other caller (REST
    // /api/actions/test), which can never supply one. The Console now can,
    // for the two Marcduino targets whose payload is validated below (#221)
    // - every OTHER payload-needing target (dome.action.dome-sequence) is
    // unchanged and still refused here: DM:<NAME> forwarding has no
    // existing pure validator to reuse (its acceptance is decided deep in
    // sequenceStart()/the dome link, not a function this module can call),
    // and "no widening" means not inventing one - that stays
    // CONSOLE_REASON_EXECUTOR_NOT_READY until a future ticket closes it.
    bool isValidatedMarcduinoTarget =
        (target == DOME_ACTION_MARCDUINO_SEQ || target == DOME_ACTION_MARCDUINO_CMD);

    if (guard != ACTION_TEST_ALLOWED &&
        !(guard == ACTION_TEST_ACTION_NOT_TESTABLE && isValidatedMarcduinoTarget)) {
        consoleAnswerActionGuardResult(requestId, guard, target, sink);
        return;
    }

    // Argument validation happens HERE, after the guard has passed (or been
    // bypassed for the two Marcduino targets) - not earlier in
    // consoleExecuteCommand(), because a target the guard refuses outright
    // (an analog motion target, say) must answer NOT_EXECUTABLE regardless
    // of whether its registry schema has a required argument the operator
    // did not supply; validating first would wrongly preempt that answer
    // with MISSING_ARGUMENT for a target this mechanism was never going to
    // run anyway.
    char payload[kMarcduinoPayloadMax] = {};
    if (isValidatedMarcduinoTarget) {
        // No registry params: schema for these two targets - a raw
        // Marcduino string does not fit a type/range/enum shape, and adding
        // one would touch data/console_help.txt's generated offsets
        // (fenced on this ticket). The key name ("value") and the format
        // rule are hardcoded here instead, reusing the SAME validators the
        // live RC trigger path already calls (include/rc_action_types.h) -
        // "accept exactly what the existing handlers accept ... no
        // widening" (#221 acceptance criterion).
        const char* value = consoleArgsFind(args, "value");
        if (value == nullptr) {
            consoleEmitArgFailure(requestId, entry->name, "value", CONSOLE_REASON_MISSING_ARGUMENT,
                                  sink);
            return;
        }
        if (strlen(value) >= kMarcduinoPayloadMax) {
            consoleEmitArgFailure(requestId, entry->name, "value", CONSOLE_REASON_OUT_OF_RANGE, sink);
            return;
        }
        bool valid = (target == DOME_ACTION_MARCDUINO_SEQ) ? rcPayloadValidForBodySequence(value)
                                                            : rcPayloadValidForMarcduinoCommand(value);
        if (!valid) {
            consoleEmitArgFailure(requestId, entry->name, "value", CONSOLE_REASON_OUT_OF_RANGE, sink);
            return;
        }
        snprintf(payload, sizeof(payload), "%s", value);
    } else {
        // Every other action this mechanism dispatches (guard-allowed,
        // non-analog, non-Marcduino): validate the full argument set
        // against the catalog's schema (criterion 2, #221) - unknown key,
        // missing required key, or type/range/enum failure on a present
        // key, in that order. An empty schema (entry->params == NULL) means
        // zero valid keys, so any supplied argument is unknown - this is
        // the fact-2 fix: a wired action with no declared arguments no
        // longer silently accepts (or, on the pre-#221 serial path,
        // silently ignores) one it was given.
        char badKey[40] = {};
        ConsoleArgSchemaStatus schemaStatus =
            consoleValidateArgsAgainstSchema(entry->params, args, badKey, sizeof(badKey));
        if (schemaStatus != CONSOLE_ARG_SCHEMA_OK) {
            ConsoleReason reason = (schemaStatus == CONSOLE_ARG_SCHEMA_UNKNOWN_KEY)
                                       ? CONSOLE_REASON_UNKNOWN_ARGUMENT
                                   : (schemaStatus == CONSOLE_ARG_SCHEMA_MISSING_REQUIRED)
                                       ? CONSOLE_REASON_MISSING_ARGUMENT
                                       : CONSOLE_REASON_OUT_OF_RANGE;
            consoleEmitArgFailure(requestId, entry->name, badKey, reason, sink);
            return;
        }
    }

    CommandSource src = (source == CONSOLE_SOURCE_SERIAL) ? SRC_SERIAL_CONSOLE : SRC_WEB_CONSOLE;
    RcDispatchOutcome dispatchOutcome = dispatchRcTriggerActionTest(target, payload, true, src);

    ConsoleReason reason = CONSOLE_REASON_NONE;
    ConsoleOutcome outcome = consoleMapDispatchOutcome(dispatchOutcome, &reason);
    ConsoleStatus status = (outcome == CONSOLE_OUTCOME_QUEUED) ? CONSOLE_STATUS_OK : CONSOLE_STATUS_ERR;
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, status, outcome, reason);
    }
}

// =============================================================================
// Private: config operation dispatch - Component Toggles (#226, ADR 0027/0033)
//
// No registry-driven schema here, unlike the status/action executors above:
// docs/action-registry.yaml's `params:` key (and any `executor:` fix) would
// change tools/generate_console_catalog.py's output, which also regenerates
// data/console_help.txt - unconditionally fenced on this ticket. So this
// dispatch validates against a hand-written table instead of
// consoleValidateArgsAgainstSchema()'s registry-sourced ConsoleParamDescriptor
// array, the same "hardcode the one schema this operation needs" precedent
// consoleExecuteAction() already set for the two Marcduino targets above -
// not a second tokenizer (criterion 2 is still satisfied: consoleParseArgs()/
// ConsoleArgs are reused verbatim, only the schema check is local).
// =============================================================================

// ConfigApplyResult is 2,628 B on artoo-esp32 (include/api_config_apply.h) -
// more than a stack local should cost the Console task, whose stack is sized
// against a measured chain (CONSOLE_TASK_STACK_BYTES, include/config.h), and
// the web server task the header's own warning was written for (pin fact 3).
// The web handler (api_config.cpp) keeps its instance in the web request
// scratch (include/web_request_scratch.h) rather than a stack local, and that
// scratch refuses any task but the web server's; sharing ONE instance across
// the web server task and this module's two adapter tasks would recreate
// exactly the shared-single-caller-buffer hazard #239 rejected for the log
// ring. Unlike #239's case,
// there is no "read the underlying source directly" alternative here:
// configApply()'s only contract is to fill a ConfigApplyResult out-parameter,
// so a second static instance - scoped to this module, never shared with
// api_config.cpp's - is the justified choice (pin fact 4).
//
// That still leaves TWO concurrent writers of this ONE instance: the serial
// Console task (src/tasks/console_task.cpp, "Console", priority 2, pinned to
// core 0 - src/main.cpp) and the browser Console's psychic server task
// (src/web/api_console.cpp), which is explicitly pinned to core 0 too
// (s_server.config.core_id = 0, src/web/web_request_psychic.cpp). A
// preemption between the write (configApply()) and either read (the error
// check, or configCommitApplied()'s replay of result.applied/result.actions)
// lets one adapter's write corrupt the other's in-flight read - #206's own
// binding text is explicit that this must not happen ("Serialized at the
// module seam - browser and serial cannot race configuration persistence or
// shared result state").
//
// The config Write Window (configWriteWindow(), include/api_config.h) covers
// that window and more: it holds the config write lock from the
// configCacheRead() of the working snapshot through configCommitApplied()'s
// NVS write, for this module and the REST route alike. This module used to
// hold a mutex of its own there, which serialized its two adapters against
// each other but not against a dashboard form POST - a lock held in one
// adapter is the copy of correctness ADR 0011's 2026-08-27 amendment forbids,
// and the write path is the seam's, not an adapter's (#269; the lock left the
// adapters altogether in #418). Because that one lock spans this instance's
// entire in-flight window, it protects this static too and no second mutex
// is needed here. It is released before this module's answer is emitted.
static ConfigApplyResult s_consoleConfigApplyResult;

// Bridges a Console write onto the Setting's form name, which is what
// configApply() reads it under (include/config_settings.h). The wire grammar allows
// both the generic `value=` shorthand (docs/console-protocol.md s.1: "system.
// config.log-level value=debug") and the underlying named key (criterion 3:
// "value= (or the named keys)"), so this ctx answers a lookup for `fieldKey`
// with whichever the operator supplied, `value=` taking precedence when both
// are present (arbitrary but documented here: the two are never both
// meaningful at once for a single-field toggle).
struct ScalarConfigArg {
    const ConsoleArgs* args;
    const char* fieldKey;
};

static const char* consoleScalarConfigParamGet(void* ctx, const char* name) {
    const ScalarConfigArg* adapter = static_cast<const ScalarConfigArg*>(ctx);
    if (strcmp(name, adapter->fieldKey) == 0) {
        const char* viaValue = consoleArgsFind(*adapter->args, "value");
        if (viaValue != nullptr) {
            return viaValue;
        }
        return consoleArgsFind(*adapter->args, adapter->fieldKey);
    }
    return consoleArgsFind(*adapter->args, name);
}

// A single-field config write accepts exactly two argument keys - "value"
// and the field's own named key - so this is a hand-written check rather
// than consoleValidateArgsAgainstSchema() (whose ConsoleParamDescriptor
// source is registry-driven and unreachable here, see the section header
// comment above). Any other supplied key is unknown, matching criterion 2's
// "unknown key -> invalid with the key named" for every other operation
// type in this module.
//
// A renamed Setting's old form name (include/config_settings.h, "Renamed
// Settings") is its own named key too, until the next release; configApply()
// reads it under that name when the new one is absent, and the commit logs it.
static bool consoleScalarConfigArgsValid(const ConsoleArgs& args, const char* fieldKey,
                                         const char** badKeyOut) {
    const RenamedSetting* renamed = renamedSettingByForm(fieldKey);
    for (size_t i = 0; i < args.count; ++i) {
        if (strcmp(args.items[i].key, "value") != 0 &&
            strcmp(args.items[i].key, fieldKey) != 0 &&
            (renamed == nullptr || strcmp(args.items[i].key, renamed->oldForm) != 0)) {
            *badKeyOut = args.items[i].key;
            return false;
        }
    }
    return true;
}

// One Setting of one Output, written on the form as the row door's one row
// (ADR 0068): `outputRow` names the Output Address and the Setting rides beside
// it under its row key, so the Console reaches the row door's own check without
// building a body.
struct OutputRowField {
    const char* address;
    const char* key;
    const char* value;
};

static const char* consoleOutputRowParamGet(void* ctx, const char* name) {
    const OutputRowField* row = static_cast<const OutputRowField*>(ctx);
    if (strcmp(name, "outputRow") == 0) {
        return row->address;
    }
    return strcmp(name, row->key) == 0 ? row->value : nullptr;
}

// The config write every Console config op shares: the config Write Window,
// shared with the REST route - it reads the cache, runs configApply() and
// commits under the one config write lock, and releases it before anything
// below emits the answer. `refusalField` is the core's name for the field this
// write carries, and `argument` the Console argument a refusal about it is
// pinned on: the builder typed `value=` or the field's own key, never the
// core's name. `renamedTo`, when not nullptr, is the name a renamed Setting
// has now, which the builder typed under its old one (include/config_settings.h,
// "Renamed Settings"): a write that lands says it, as a `renamed` field.
static void consoleWriteConfig(uint32_t requestId, const char* operationName,
                               const ConfigParamSource& params, const char* refusalField,
                               const char* argument, ConsoleCommandSource source,
                               ConsoleOutcome successOutcome, const ConsoleRecordSink* sink,
                               const char* renamedTo = nullptr) {
    ConfigSnapshot working = {};

    CommandSource src = (source == CONSOLE_SOURCE_SERIAL) ? SRC_SERIAL_CONSOLE : SRC_WEB_CONSOLE;
    // The verdict comes back from inside the window: s_consoleConfigApplyResult
    // is shared with this module's other adapter, which may overwrite it as
    // soon as the lock is released, so nothing below reads it.
    ConfigCommitOutcome commit = {};
    ApplyRefusal refused;
    const ConfigWriteWindowAnswer answer =
        configWriteWindow(params, &working, &s_consoleConfigApplyResult, src, &commit, &refused);
    if (answer == ConfigWriteWindowAnswer::Busy) {
        // Another writer is mid-write - report busy rather than
        // proceeding unserialized into the shared config path.
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_UNAVAILABLE,
                                CONSOLE_REASON_TEMPORARILY_UNAVAILABLE);
        }
        return;
    }

    if (answer == ConfigWriteWindowAnswer::Refused) {
        // A refusal about some other field - none today, since each write
        // carries exactly one - is named as the core gave it rather than
        // pinned on an argument that was not at fault.
        const char* named = strcmp(refused.field, refusalField) == 0 ? argument : refused.field;
        consoleEmitApplyRefusal(requestId, operationName, named, refused, sink);
        return;
    }

    if (!commit.persisted) {
        // "a failed NVS write is an explicit error" (criterion 3) - status=err
        // with the module's existing catch-all outcome; no dedicated
        // persistence-failure reason exists in the hand-maintained
        // ConsoleReason set (include/console_module.h), and none is added
        // here for these call sites alone.
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_INTERNAL_ERROR,
                                CONSOLE_REASON_NONE);
        }
        return;
    }

    if (renamedTo != nullptr) {
        // A field needs a begin and an end around it (docs/console-protocol.md
        // section 3.3), so the answer is the multi-record shape a refusal has.
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, operationName);
        }
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "renamed", renamedTo);
        }
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, successOutcome, CONSOLE_REASON_NONE);
        }
        return;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, successOutcome, CONSOLE_REASON_NONE);
    }
}

// Shared write path for a single-field scalar config write through
// configApply() + configCommitApplied() - the tokenize/validate/apply/
// commit sequence every scalar config write shares regardless of which
// outcome a clean write reports (Component Toggles below always answer
// staged-until-reboot per ADR 0027; the non-toggle scalar fields this module
// also wires - drive.config.speed-limit, rc.config.mode and the log level -
// answer applied, matching how their owning task already reads config_cache
// live, the same as every other non-toggle configApply field REST already
// exposes).
static void consoleWriteScalarConfigField(uint32_t requestId, const char* operationName,
                                          const char* fieldKey, char* rawArgs,
                                          ConsoleCommandSource source, ConsoleOutcome successOutcome,
                                          const ConsoleRecordSink* sink) {
    ConsoleArgs parsedArgs = {};
    ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, &parsedArgs);
    if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
        consoleEmitArgParseError(requestId, parseStatus, sink);
        return;
    }
    if (parsedArgs.count == 0) {
        // rawArgs was non-empty whitespace with no key=value pairs at all -
        // malformed, not a silent read (the caller only reaches here once
        // rawArgs held a non-whitespace byte).
        consoleEmitArgParseError(requestId, CONSOLE_ARGS_PARSE_MALFORMED, sink);
        return;
    }

    const char* badKey = nullptr;
    if (!consoleScalarConfigArgsValid(parsedArgs, fieldKey, &badKey)) {
        consoleEmitArgFailure(requestId, operationName, badKey, CONSOLE_REASON_UNKNOWN_ARGUMENT, sink);
        return;
    }

    ScalarConfigArg adapter{&parsedArgs, fieldKey};
    ConfigParamSource params;
    params.ctx = &adapter;
    params.get = consoleScalarConfigParamGet;

    // The refusal names the core's field (the POST field, `speedLimitMax`),
    // which no Console builder types: they typed `value=` or the field's own
    // key, and that is the argument named back.
    const RenamedSetting* renamed = renamedSettingByForm(fieldKey);
    const char* argument = consoleArgsFind(parsedArgs, "value") != nullptr ? "value" : fieldKey;
    if (argument == fieldKey && consoleArgsFind(parsedArgs, fieldKey) == nullptr &&
        renamed != nullptr) {
        argument = renamed->oldForm;  // the only other key the check above lets through
    }
    // Typed under its old name: the answer says the name it has now.
    const char* renamedTo = renamed != nullptr && argument == renamed->oldForm ? fieldKey : nullptr;
    consoleWriteConfig(requestId, operationName, params, fieldKey, argument, source, successOutcome,
                       sink, renamedTo);
}

// system.config.enable_* (Component Toggles, ADR 0027/0033): a read with no
// arguments renders "saved" (the config cache - what the next boot applies)
// and "active" (what actually booted, include/config_cache.h's Active
// Component Toggle snapshot) side by side, criterion 4's "read shows saved
// vs active." A write always answers staged-until-reboot on success -
// ADR 0027: "toggle changes are staged at reboot", unconditionally, not
// contingent on whether the new value happens to differ from the currently
// active one (that comparison is exactly what the read side already
// answers). `entry` and `field` are both non-null on every call (the caller
// resolves `field` before dispatching here).
static void consoleExecuteComponentToggle(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                          const ComponentToggleField* field,
                                          ConsoleCommandSource source, char* rawArgs,
                                          const ConsoleRecordSink* sink) {
    const bool isWrite = (rawArgs != nullptr && rawArgs[0] != '\0');

    if (!isWrite) {
        ConfigSnapshot snap = {};
        configCacheRead(&snap);
        const ConfigSetting* setting = configSettingByForm(field->paramKey);
        const bool saved = setting != nullptr && configSettingNumber(*setting, snap) != 0;
        const size_t bitIndex = (size_t)(field - kComponentToggleFields);
        const bool active = configCacheReadActiveComponentToggle(bitIndex);

        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, entry->name);
        }
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "saved", saved ? "true" : "false");
            sink->onRecordField(requestId, "active", active ? "true" : "false");
        }
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                             CONSOLE_REASON_NONE);
        }
        return;
    }

    // Every Component Toggle write that clears validation always answers
    // staged-until-reboot (ADR 0027) - never contingent on whether the new
    // value differs from the currently active one, which is exactly what
    // the read side above already answers.
    consoleWriteScalarConfigField(requestId, entry->name, field->paramKey, rawArgs, source,
                                  CONSOLE_OUTCOME_STAGED_UNTIL_REBOOT, sink);
}

// =============================================================================
// Private: the single-field Setting ops. Each writes one droid Setting live
// (not staged - unlike the Component Toggles above, these fields are read from
// config_cache every control-loop iteration by their owning task, the same
// "applied" semantics REST already gives them), checked by that Setting's
// declaration (src/config_settings.cpp) through configApply(). The audio
// Settings' ops are below, through the audio write paths.
// =============================================================================

// A single-field op onto one droid Setting, named by its form name: the read
// renders the Setting as its declaration writes it (include/config_settings.h),
// the write goes through configApply(), which checks it by the same
// declaration - its range, and its words where it takes words, so
// `system.config.log-level value=debug` and `logLevel=debug` over HTTP are one
// check (ADR 0068, amended 2026-09-26).
struct ConsoleSettingOp {
    const char* operationName;
    const char* form;
};

static const ConsoleSettingOp g_settingOps[] = {
    {"dome.config.stand-down", "standDownSequence"},
    {"drive.config.speed-limit", "speedLimitMax"},
    {"drive.config.time-to-speed", "timeToSpeedMs"},
    {"drive.config.time-to-stop", "timeToStopMs"},
    {"drive.config.time-to-full-turn", "timeToFullTurnMs"},
    {"drive.config.steering-limit", "steeringLimitPct"},
    {"drive.config.response-curve", "responseCurvePct"},
    // Declared only where a Flipsky Mini V6 MK5 is built. Elsewhere its row is
    // off-board in the catalog, answered before this table is read, and
    // configSettingByForm() would find no Setting by this name anyway.
    {"drive.config.maximum-duty", "footDriveMaxDutyPct"},
    {"rc.config.mode", "rcInputMode"},
    {"servo.config.cadence-floor", "cadenceFloorMs"},
    {"system.config.log-level", "logLevel"},
};

static const ConfigSetting* consoleFindSettingOp(const char* canonicalName) {
    for (const ConsoleSettingOp& op : g_settingOps) {
        if (strcmp(op.operationName, canonicalName) == 0) {
            return configSettingByForm(op.form);
        }
    }
    return nullptr;
}

// noinline, deliberately, as consoleExecuteAuxLedCount() below: each is called
// from one site in consoleExecuteCommand(), and inlined there its locals would
// join the frame every Console op carries, not only its own (the Console chain,
// tools/task_stack_recipes.json).
static void __attribute__((noinline)) consoleExecuteSettingOp(
    uint32_t requestId, const ConsoleCatalogEntry* entry, const ConfigSetting& setting,
    char* rawArgs, ConsoleCommandSource source, const ConsoleRecordSink* sink) {
    const bool isWrite = (rawArgs != nullptr && rawArgs[0] != '\0');
    if (!isWrite) {
        ConfigSnapshot snap = {};
        configCacheRead(&snap);
        char buf[24] = {};
        configSettingFormat(setting, snap, buf, sizeof(buf));
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, entry->name);
        }
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "value", buf);
        }
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                             CONSOLE_REASON_NONE);
        }
        return;
    }
    consoleWriteScalarConfigField(requestId, entry->name, setting.form, rawArgs, source,
                                  CONSOLE_OUTCOME_APPLIED, sink);
}

// aux.config.led-count: target=<board output> [value=<1..255>].
//
// A light's settings are one per Output since #413 (ADR 0067), so this op names
// the Output first and the number second. With no value it reads that Output's
// count; with one it writes it through the row door the pages save through: a
// one-row JSON body naming the Output by its address (ADR 0068), checked by the
// same row check in configApply().
//
// aux.config.led-pin went with the single stored pin. Which Output carries a
// light is that Output's own stored type now, and a droid may have several.
static void __attribute__((noinline)) consoleExecuteAuxLedCount(
    uint32_t requestId, const ConsoleCatalogEntry* entry, char* rawArgs, ConsoleCommandSource source,
    const ConsoleRecordSink* sink) {
    ConsoleArgs parsedArgs = {};
    ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, &parsedArgs);
    if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
        consoleEmitArgParseError(requestId, parseStatus, sink);
        return;
    }

    const char* badKey = nullptr;
    for (size_t i = 0; i < parsedArgs.count; ++i) {
        if (strcmp(parsedArgs.items[i].key, "target") != 0 &&
            strcmp(parsedArgs.items[i].key, "value") != 0) {
            badKey = parsedArgs.items[i].key;
            break;
        }
    }
    if (badKey != nullptr) {
        consoleEmitArgFailure(requestId, entry->name, badKey, CONSOLE_REASON_UNKNOWN_ARGUMENT, sink);
        return;
    }

    const char* target = consoleArgsFind(parsedArgs, "target");
    if (target == nullptr || target[0] == '\0') {
        consoleEmitArgFailure(requestId, entry->name, "target", CONSOLE_REASON_MISSING_ARGUMENT,
                              sink);
        return;
    }

    const BoardOutput* output = boardOutputForWord(target);
    if (output == nullptr || !output->lightCapable) {
        // Either this board has no such Output, or it has one that cannot carry
        // a light. Both are "that is not an answer here", which is what
        // OUT_OF_RANGE says for a named value.
        consoleEmitArgFailure(requestId, entry->name, "target", CONSOLE_REASON_OUT_OF_RANGE, sink);
        return;
    }

    const char* value = consoleArgsFind(parsedArgs, "value");
    if (value == nullptr || value[0] == '\0') {
        char buf[8] = {};
        snprintf(buf, sizeof(buf), "%u",
                 (unsigned)configCacheReadServoOutputLedCount(SERVO_DRIVER_LEDC, output->channel));
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, entry->name);
        }
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "value", buf);
        }
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                             CONSOLE_REASON_NONE);
        }
        return;
    }

    // The row: its address, and the count as the text it was typed, so the
    // row check refuses anything but a number in range - the same answer a
    // page's save gets.
    char address[SERVO_OUTPUT_ADDRESS_STR_MAX + 1] = {};
    servoOutputFormatAddress(address, sizeof(address), SERVO_DRIVER_LEDC, output->channel);
    OutputRowField row{address, "ledCount", value};
    ConfigParamSource params;
    params.ctx = &row;
    params.get = consoleOutputRowParamGet;
    char refusalField[APPLY_REFUSAL_FIELD_MAX] = {};
    snprintf(refusalField, sizeof(refusalField), "%s.ledCount", address);
    consoleWriteConfig(requestId, entry->name, params, refusalField, "value", source,
                       CONSOLE_OUTCOME_APPLIED, sink);
}

typedef void (*ConsoleConfigExecutorFn)(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                              char* rawArgs, ConsoleCommandSource source,
                                              const ConsoleRecordSink* sink);

struct ConsoleConfigExecutorEntry {
    const char* operationName;
    ConsoleConfigExecutorFn executor;
};

// system.config.mood (#226): the config-typed view of the same active-mood
// mechanism system.action.set-mood exposes as an action - both are backed by
// applyMood()/commandedSetActiveMood() (src/tasks/mood.cpp), one of the five
// Commanded Modes criterion 4 names. Read renders the live robotState value
// with no arguments; write takes value=<10|11|13|14>, the same enum
// system.action.set-mood already validates, and applies immediately -
// active mood is not staged (ADR 0027 only covers the 15 Component
// Toggles above; this is a live, non-hardware runtime flag).
static bool consoleMoodIdValid(uint8_t moodId) {
    return moodId == 10 || moodId == 11 || moodId == 13 || moodId == 14;
}

// The provenance every shared setter and Commit Step this module calls wants
// (include/robot_state.h's CommandSource). Defined here, above its first
// caller, rather than beside the direct-action executors it was written for:
// the sound.config.* rows below reach audioSetVolumeCommitApplied() with the
// same provenance sound.action.set-volume does, so both need it.
static CommandSource consoleCommandSourceFor(ConsoleCommandSource source) {
    return (source == CONSOLE_SOURCE_SERIAL) ? SRC_SERIAL_CONSOLE : SRC_WEB_CONSOLE;
}

static void consoleExecuteMoodConfig(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                     char* rawArgs, const ConsoleRecordSink* sink) {
    const bool isWrite = (rawArgs != nullptr && rawArgs[0] != '\0');

    if (!isWrite) {
        uint8_t moodId = 0;
        taskENTER_CRITICAL(&robotStateMux);
        moodId = robotState.activeMood;
        taskEXIT_CRITICAL(&robotStateMux);

        char buf[8] = {};
        snprintf(buf, sizeof(buf), "%u", (unsigned)moodId);
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, entry->name);
        }
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "value", buf);
        }
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                             CONSOLE_REASON_NONE);
        }
        return;
    }

    ConsoleArgs parsedArgs = {};
    ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, &parsedArgs);
    if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
        consoleEmitArgParseError(requestId, parseStatus, sink);
        return;
    }
    for (size_t i = 0; i < parsedArgs.count; ++i) {
        if (strcmp(parsedArgs.items[i].key, "value") != 0) {
            consoleEmitArgFailure(requestId, entry->name, parsedArgs.items[i].key,
                                  CONSOLE_REASON_UNKNOWN_ARGUMENT, sink);
            return;
        }
    }
    const char* raw = consoleArgsFind(parsedArgs, "value");
    if (raw == nullptr) {
        consoleEmitArgParseError(requestId, CONSOLE_ARGS_PARSE_MALFORMED, sink);
        return;
    }

    char* end = nullptr;
    long parsed = strtol(raw, &end, 10);
    if (end == raw || *end != '\0' || parsed < 0 || parsed > 255 ||
        !consoleMoodIdValid((uint8_t)parsed)) {
        consoleEmitArgFailure(requestId, entry->name, "value", CONSOLE_REASON_OUT_OF_RANGE, sink);
        return;
    }

    applyMood((uint8_t)parsed);

    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_APPLIED,
                            CONSOLE_REASON_NONE);
    }
}

// =============================================================================
// Private: wifi.config.settings - the Console's one GROUPED config write
// (#227). Unlike every scalar row above, this operation's fields are only
// meaningful as a set: a client posture needs a station SSID, an AP posture
// needs an AP SSID, and "half applied" is not a state Device WiFi Settings
// has. So it cannot go through consoleWriteScalarConfigField(); it validates
// the whole set in one call to the POST /api/wifi Apply Core (wifiApply(),
// ADR 0011) and then persists and stages through that core's Commit Step
// (wifiCommitApplied(), ADR 0036, extracted ahead of this path by #227's
// first phase). Neither the WiFi rules nor the post-apply side effects are
// re-implemented here - this section only translates Console arguments into
// the core's ConfigParamSource and the core's verdict into a Console Record.
// =============================================================================

// The two vocabularies this operation has to reconcile, and no third one.
// LEFT is the Console argument key: kebab-case, like every token the protocol
// defines (ADR 0036), and exactly what docs/action-registry.yaml declares as
// this row's params: - the spelling docs/console-protocol.md s.1 already
// shows (`wifi.config.settings mode=client sta-ssid="Workshop WiFi"`). RIGHT
// is the parameter name src/web/api_wifi_apply.cpp's own configParamGet()
// lookups use, copied verbatim: those are POST /api/wifi's body keys and are
// deliberately NOT renamed, because HTTP depends on them.
//
// The password fields are absent on purpose. They are real parameters of the
// Apply Core and real rows in the registry (marked write_excluded there), but
// they have no Console key at all: consoleWifiSettingsParamGet() below
// answers NULL for them unconditionally, and wifiApply() reads NULL as "not
// supplied - keep the stored value" (include/api_wifi_apply.h), so this
// adapter cannot set a password even if one somehow reached it.
struct WifiSettingsField {
    const char* consoleKey;
    const char* applyKey;
};
static const WifiSettingsField kWifiSettingsFields[] = {
    {"mode", "wifiMode"},
    {"sta-ssid", "staSsid"},
    {"ap-ssid", "apSsid"},
};
static const size_t kWifiSettingsFieldCount =
    sizeof(kWifiSettingsFields) / sizeof(kWifiSettingsFields[0]);

// The two human-text fields. Separated from the table above because they are
// the only values that carry operator prose (an SSID), which is what makes
// them the only ones needing the UTF-8 and quoting handling below.
static const char* const kWifiSsidConsoleKeys[] = {"sta-ssid", "ap-ssid"};
static const size_t kWifiSsidConsoleKeyCount =
    sizeof(kWifiSsidConsoleKeys) / sizeof(kWifiSsidConsoleKeys[0]);

struct WifiSettingsArgs {
    const ConsoleArgs* args;
};

static const char* consoleWifiSettingsParamGet(void* ctx, const char* name) {
    const WifiSettingsArgs* adapter = static_cast<const WifiSettingsArgs*>(ctx);
    for (size_t i = 0; i < kWifiSettingsFieldCount; ++i) {
        if (strcmp(kWifiSettingsFields[i].applyKey, name) == 0) {
            return consoleArgsFind(*adapter->args, kWifiSettingsFields[i].consoleKey);
        }
    }
    // Anything else the Apply Core asks for is a password field. NULL here is
    // not "the operator happened not to supply it" - it is the write
    // exclusion itself, expressed in the core's own omission-preserving
    // contract rather than as a special case inside the core.
    return nullptr;
}

// Case-insensitive "does `s` start with `lowerWord`". Written out rather than
// calling strncasecmp(), which is POSIX <strings.h> and not part of the
// freestanding C++ surface this module otherwise sticks to.
static bool consoleStartsWithIgnoringCase(const char* s, const char* lowerWord) {
    for (size_t i = 0; lowerWord[i] != '\0'; ++i) {
        if (s[i] == '\0') return false;
        if (tolower((unsigned char)s[i]) != lowerWord[i]) return false;
    }
    return true;
}

// Whether an argument key names a secret. Matched as a case-insensitive
// substring rather than against a fixed list of the four spellings the two
// vocabularies above can produce (sta-password, ap-password, staPassword,
// apPassword), because the rule has to hold for "any other secret-valued key"
// (#227) and not just today's four: a substring test can only ever refuse
// MORE keys than the list would, never fewer, and no settable field is ever
// going to be named something-password.
static bool consoleArgKeyNamesASecret(const char* key) {
    if (key == nullptr) return false;
    for (const char* p = key; *p != '\0'; ++p) {
        if (consoleStartsWithIgnoringCase(p, "password")) {
            return true;
        }
    }
    return false;
}

// The mode tokens POST /api/wifi's response body has always used, which are
// also the two `values:` docs/action-registry.yaml declares for this row's
// `mode` param - so a mode this read prints is a mode the write side accepts
// straight back (pinned by a round-trip native test, not by this comment).
// Not shared with src/web/api_config.cpp's wifiModeToString(): that one sits
// in an anonymous namespace, has internal linkage, and its file is fenced on
// this ticket, so there is nothing to call.
static const char* consoleWifiModeToken(WifiMode mode) {
    return (mode == WifiMode::STANDALONE_AP) ? "standalone_ap" : "client";
}

// The Console key for a field wifiApply() refused, through the SAME table this
// adapter feeds the core with - the refusal names the core's field (`staSsid`),
// and the builder typed `sta-ssid`. A field the table does not carry is named
// as the core gave it.
static const char* consoleWifiConsoleKeyFor(const char* applyKey) {
    for (size_t i = 0; i < kWifiSettingsFieldCount; ++i) {
        if (strcmp(kWifiSettingsFields[i].applyKey, applyKey) == 0) {
            return kWifiSettingsFields[i].consoleKey;
        }
    }
    return applyKey;
}

// The read side. Field names are POST /api/wifi's own JSON keys verbatim
// (docs/console-protocol.md s.3.5), and the values come from WifiConfigView -
// the password-safe projection that carries "is a password set" flags instead
// of the passwords themselves (include/config_store.h) - so this read cannot
// echo a secret even by accident.
static void consoleEmitWifiSettings(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                    const ConsoleRecordSink* sink) {
    WifiConfig saved = {};
    configCacheReadWifi(&saved);
    WifiConfig active = {};
    configCacheReadActiveWifi(&active);
    WifiConfigView view = wifiConfigToView(saved);

    if (sink->onRecordBegin) {
        sink->onRecordBegin(requestId, entry->name);
    }
    if (sink->onRecordField) {
        // An SSID is the first field value in this module that can legally
        // contain a space, an '=' or a quote, and docs/console-protocol.md
        // s.3.5 asks for exactly those to come back double-quoted with the
        // input escaping - which is what makes a read pasteable straight back
        // into a write. Neither adapter's record emitter quotes anything
        // today (a pre-existing gap noted at consoleEmitHelpForOperation()
        // above, and both adapters are fenced on this ticket), so the quoting
        // happens here, at the one site that knows the value is human text,
        // using the module's existing consoleQuoteValue(). Buffer: 32 SSID
        // bytes worst-case doubled by escaping, plus both quotes and a NUL.
        char ssidQuoteBuf[WIFI_SSID_MAX_LEN * 2 + 3] = {};

        sink->onRecordField(requestId, "provisioned", view.provisioned ? "true" : "false");
        sink->onRecordField(requestId, "mode", consoleWifiModeToken(view.mode));
        sink->onRecordField(requestId, "staSsid",
                            consoleQuoteValue(view.sta_ssid, ssidQuoteBuf, sizeof(ssidQuoteBuf)));
        sink->onRecordField(requestId, "staPasswordSet",
                            view.sta_password_set ? "true" : "false");
        sink->onRecordField(requestId, "apSsid",
                            consoleQuoteValue(view.ap_ssid, ssidQuoteBuf, sizeof(ssidQuoteBuf)));
        sink->onRecordField(requestId, "apPasswordSet", view.ap_password_set ? "true" : "false");
        // Staged Network Switch (ADR 0015): "saved" is what the next boot
        // will use, "active" is what this boot actually came up on, and the
        // difference is the restart the operator still owes - the same
        // comparison POST /api/wifi's own response reports.
        sink->onRecordField(requestId, "pendingApply",
                            wifiConfigsDiffer(saved, active) ? "true" : "false");
        sink->onRecordField(requestId, "networkRecovery",
                            configCacheReadActiveWifiRecovery() ? "true" : "false");
    }
    if (sink->onRecordEnd) {
        sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                          CONSOLE_REASON_NONE);
    }
}

static void consoleExecuteWifiSettings(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                       char* rawArgs, const ConsoleRecordSink* sink) {
    const bool isWrite = (rawArgs != nullptr && rawArgs[0] != '\0');
    if (!isWrite) {
        consoleEmitWifiSettings(requestId, entry, sink);
        return;
    }

    ConsoleArgs parsedArgs = {};
    ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, &parsedArgs);
    if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
        consoleEmitArgParseError(requestId, parseStatus, sink);
        return;
    }
    if (parsedArgs.count == 0) {
        // rawArgs held non-whitespace but tokenized to nothing - malformed,
        // not a silent read (same rule as consoleWriteScalarConfigField()).
        consoleEmitArgParseError(requestId, CONSOLE_ARGS_PARSE_MALFORMED, sink);
        return;
    }

    // Secrets are refused FIRST - before the schema check, before the UTF-8
    // check, and before wifiApply() is called at all. The ordering is the
    // point: a password argument must never reach the Apply Core, and it must
    // never be the thing some later check quotes back in an error. Only the
    // KEY is named in the answer; the value is never read, copied or emitted
    // by any path from here.
    for (size_t i = 0; i < parsedArgs.count; ++i) {
        if (consoleArgKeyNamesASecret(parsedArgs.items[i].key)) {
            consoleEmitArgFailure(requestId, entry->name, parsedArgs.items[i].key,
                                  CONSOLE_REASON_SECRET_NOT_SETTABLE, sink);
            return;
        }
    }

    // Unknown keys and the mode enum come from the registry's own params:
    // table via the shared schema validator (include/console_args.h) - the
    // same one every registry action is checked against, not a hand-written
    // per-field check like the single-field scalar path needs.
    char badKey[40] = {};
    ConsoleArgSchemaStatus schema =
        consoleValidateArgsAgainstSchema(entry->params, parsedArgs, badKey, sizeof(badKey));
    if (schema != CONSOLE_ARG_SCHEMA_OK) {
        ConsoleReason reason = CONSOLE_REASON_OUT_OF_RANGE;
        if (schema == CONSOLE_ARG_SCHEMA_UNKNOWN_KEY) {
            reason = CONSOLE_REASON_UNKNOWN_ARGUMENT;
        } else if (schema == CONSOLE_ARG_SCHEMA_MISSING_REQUIRED) {
            reason = CONSOLE_REASON_MISSING_ARGUMENT;
        }
        consoleEmitArgFailure(requestId, entry->name, badKey, reason, sink);
        return;
    }

    // UTF-8 validity is a Console-protocol rule with no Apply Core
    // counterpart (POST /api/wifi carries bytes the browser already settled),
    // so it belongs here. consoleParseArgs() already validates a QUOTED
    // value's byte structure, but an SSID typed without quotes never passes
    // through that check at all, and docs/console-protocol.md s.1.3 wants the
    // rejection explicit either way. consoleUtf8Valid() is the same validator
    // the quoted path uses - reused, not rewritten.
    for (size_t i = 0; i < kWifiSsidConsoleKeyCount; ++i) {
        const char* value = consoleArgsFind(parsedArgs, kWifiSsidConsoleKeys[i]);
        if (value != nullptr && !consoleUtf8Valid(value)) {
            consoleEmitArgFailure(requestId, entry->name, kWifiSsidConsoleKeys[i],
                                  CONSOLE_REASON_MALFORMED_ARGUMENT, sink);
            return;
        }
    }

    WifiSettingsArgs adapter{&parsedArgs};
    ConfigParamSource params;
    params.ctx = &adapter;
    params.get = consoleWifiSettingsParamGet;

    WifiConfig working = {};
    WifiApplyResult applyResult;
    WifiCommitOutcome commit = {};
    // The WiFi Write Window handleWifiPost calls too (api_wifi_apply.h).
    if (!wifiWriteWindow(params, &working, &applyResult, &commit)) {
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_UNAVAILABLE,
                                 CONSOLE_REASON_TEMPORARILY_UNAVAILABLE);
        }
        return;
    }

    if (!applyResult.ok) {
        // The core's reason is the answer: it is the core that knows `mode=client`
        // with no SSID anywhere is a missing sta-ssid, while an over-long or empty
        // SSID the builder actually supplied is out of range on the same field.
        consoleEmitApplyRefusal(requestId, entry->name,
                                consoleWifiConsoleKeyFor(applyResult.refusal.field),
                                applyResult.refusal, sink);
        return;
    }

    if (!commit.persisted) {
        // A failed NVS write is an explicit error, the same shape the scalar
        // config writes above use: no dedicated persistence-failure token
        // exists in the hand-maintained ConsoleReason set
        // (include/console_module.h) and none is added for this one site.
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_INTERNAL_ERROR,
                                 CONSOLE_REASON_NONE);
        }
        return;
    }

    // ADR 0015: settings are saved, never hot-applied, so the honest answer
    // is whichever of the module's two existing write outcomes matches what
    // the Commit Step just computed - staged-until-reboot while the saved
    // settings differ from the posture actually in force, applied once they
    // agree and there is no restart left to owe. No third outcome is invented
    // for this operation.
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK,
                             commit.pendingApply ? CONSOLE_OUTCOME_STAGED_UNTIL_REBOOT
                                                 : CONSOLE_OUTCOME_APPLIED,
                             CONSOLE_REASON_NONE);
    }
}

// =============================================================================
// Private: sound.config.* - the rows whose write path is an audio Apply Core
// (#226).
//
// Nine config rows reaching the three ADR 0011 audio Apply Cores and their
// ADR 0036 Commit Steps (include/api_audio.h) exactly as POST /api/audio/
// tracks, /api/audio/category-range and /api/audio/mood-map reach them.
// Nothing new is built here: both halves already existed - api_audio.h's own
// Commit Step comment called them ready "for whichever ticket wires them" -
// and what was missing was a Console dispatch pointing at them, which the
// config cascade's fall-through comment below used to say in as many words.
//
// These follow the wifi.config.settings GROUPED-WRITE shape above, not the
// single-field consoleWriteScalarConfigField() one: each row hands its whole
// argument set to its core in one call and renders the core's verdict, so
// range, key-pair and enum rules stay the core's and this module adds no
// validation of its own.
//
// Argument keys are the CORE's own parameter names verbatim - key/track,
// lo_key/hi_key/lo/hi, quiet/mid/full/awakeplus - so consoleArgsAsParamSource()
// (include/console_args.h) bridges straight through with no translation table
// at all. wifi.config.settings needs one only because POST /api/wifi's body
// keys are camelCase where the protocol's tokens are kebab-case; these cores'
// parameter names are already legal Console keys, and renaming them would be
// the third vocabulary that section's own comment warns against. This is the
// same reuse sound.action.set-mood-map and sound.action.set-category-range
// already make (include/console_direct_action_sound.h).
//
// Ranges are deliberately NOT declared in these rows' registry schemas, so
// consoleValidateArgsAgainstSchema() checks shape and leaves every bound to
// the core - the precedent sound.action.set-category-range states for the
// identical parameters ("the apply core's own validation is the real gate
// here, not the schema"). A value the core refuses is answered from the
// core's refusal (consoleEmitApplyRefusal()): the argument it names, which is
// the core's own parameter name and so this row's argument key, and its
// reason - a grouped rule such as lo above hi reads as `conflict`.
//
// bank/page/clear_binding - REST's optional CHIRP-binding extension to two of
// these routes - are absent from every one of these schemas, so they are
// refused as unknown arguments before a core sees them: the Console exposes a
// subset of what REST accepts, never a superset ("no widening").
//
// Read field names are GET /api/audio/tracks' and GET /api/audio/mood-map's
// JSON keys verbatim (docs/console-protocol.md s.3.5), which is also the name
// each audio Setting is declared under (src/config_settings.cpp) - so a value a
// read prints is addressable by a write under the same spelling, and the two
// halves cannot drift into separate name sets.
//
// Response size, measured against the OTHER adapter rather than assumed
// (#239's lesson): the widest read here is sound.config.category-ranges at 24
// fields plus begin+end = 26 records, inside the browser adapter's
// CONSOLE_RESPONSE_RECORDS_MAX of 32 (src/web/api_console.cpp), with 1-5
// digit decimal values nowhere near its 2048-byte value arena.
// =============================================================================

// GET /api/audio/tracks' field order for the 21 named tracks, the 7 system
// tracks and the 12 category lo/hi pairs (src/web/api_audio.cpp's
// fillTracksResponse()), split into the three sets the registry splits these
// rows into. Spellings are that response's keys, which are also the audio
// Settings' names - note snd_cat_snrk_* , whose wire name is the short form
// even though the config member is snd_cat_snarky_* .
static const char* const kSoundNamedTrackKeys[] = {
    "scream",  "faint",  "leia",    "cantina_s", "sw_theme", "imp_march", "cantina_l",
    "startup", "happy",  "doodoo",  "failure",   "disco",    "mahna",     "inlove",
    "macho",   "gangnam", "uptown", "celebr",    "stayin",   "harlem",    "pbjtime",
};
static const size_t kSoundNamedTrackKeyCount =
    sizeof(kSoundNamedTrackKeys) / sizeof(kSoundNamedTrackKeys[0]);

static const char* const kSoundSystemTrackKeys[] = {
    "sys_boot", "sys_mode_n", "sys_mode_s", "sys_mode_t", "sys_drv_on", "sys_dome_on",
    "sys_net_down",
};
static const size_t kSoundSystemTrackKeyCount =
    sizeof(kSoundSystemTrackKeys) / sizeof(kSoundSystemTrackKeys[0]);

static const char* const kSoundCategoryRangeKeys[] = {
    "snd_cat_gen_lo",  "snd_cat_gen_hi",  "snd_cat_chat_lo", "snd_cat_chat_hi",
    "snd_cat_hap_lo",  "snd_cat_hap_hi",  "snd_cat_proc_lo", "snd_cat_proc_hi",
    "snd_cat_sad_lo",  "snd_cat_sad_hi",  "snd_cat_sent_lo", "snd_cat_sent_hi",
    "snd_cat_hum_lo",  "snd_cat_hum_hi",  "snd_cat_scrm_lo", "snd_cat_scrm_hi",
    "snd_cat_ooh_lo",  "snd_cat_ooh_hi",  "snd_cat_alrm_lo", "snd_cat_alrm_hi",
    "snd_cat_snrk_lo", "snd_cat_snrk_hi", "snd_cat_whis_lo", "snd_cat_whis_hi",
};
static const size_t kSoundCategoryRangeKeyCount =
    sizeof(kSoundCategoryRangeKeys) / sizeof(kSoundCategoryRangeKeys[0]);

// Emit one audio configuration value as a Console field, named by the same
// key the write side addresses it with.
static void consoleEmitAudioTrackField(uint32_t requestId, const AudioConfig& audio,
                                       const char* key, const ConsoleRecordSink* sink) {
    uint16_t value = 0;
    if (!configAudioGetTrackByKey(audio, key, &value)) {
        // Unreachable while the tables above hold only keys the audio Setting
        // declarations name, which a native test pins. Logged rather than dropped: a
        // key that stopped resolving would otherwise leave a hole in a read
        // that still reported ok.
        PA_LOG_ERROR(TAG, "[CONSOLE] audio key %s is not a declared audio Setting", key);
        return;
    }
    char buf[8] = {};
    snprintf(buf, sizeof(buf), "%u", (unsigned)value);
    if (sink->onRecordField) {
        sink->onRecordField(requestId, key, buf);
    }
}

// Emit every key in one of the three sets above as its own field.
static void consoleEmitAudioTrackFieldSet(uint32_t requestId, const char* const* keys, size_t count,
                                          const ConsoleRecordSink* sink) {
    ConfigSnapshot snap = {};
    configCacheRead(&snap);
    for (size_t i = 0; i < count; ++i) {
        consoleEmitAudioTrackField(requestId, snap.audio, keys[i], sink);
    }
}

// Tokenize and schema-check a write for one of these rows. Returns false once
// it has already answered the request. Identical sequence to
// consoleExecuteWifiSettings()'s own opening, factored out because four
// executors below repeat it verbatim; the secret refusal that section also
// runs has no counterpart here (no audio parameter is a secret, and none is
// registry write_excluded).
static bool consoleParseAudioConfigWrite(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                         char* rawArgs, ConsoleArgs* outArgs,
                                         const ConsoleRecordSink* sink) {
    ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, outArgs);
    if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
        consoleEmitArgParseError(requestId, parseStatus, sink);
        return false;
    }
    if (outArgs->count == 0) {
        // rawArgs held non-whitespace but tokenized to nothing - malformed,
        // not a silent read (the same rule consoleWriteScalarConfigField()
        // and consoleExecuteWifiSettings() apply).
        consoleEmitArgParseError(requestId, CONSOLE_ARGS_PARSE_MALFORMED, sink);
        return false;
    }

    // Every audio config row writes an audio Setting, whose own check rules on
    // the value (the apply core, or consoleCheckSettingArg() for the volume).
    char badKey[40] = {};
    const ConsoleArgSchemaStatus schema =
        consoleValidateArgsAgainstSchema(entry->params, *outArgs, badKey, sizeof(badKey));
    return !consoleRefuseSettingArgKeys(requestId, entry->name, entry->params, schema, badKey, sink);
}

// Answer a Commit Step that could not reach NVS. "A failed NVS write is an
// explicit error" (#226), the same shape every other config write in this
// module uses: no dedicated persistence-failure token exists in the
// hand-maintained ConsoleReason set (include/console_module.h) and none is
// added for these call sites.
static void consoleAnswerAudioCommitFailure(uint32_t requestId, const ConsoleRecordSink* sink) {
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_INTERNAL_ERROR,
                             CONSOLE_REASON_NONE);
    }
}

// Answer a write that arrived while another config writer held the window.
static void consoleAnswerConfigWriteBusy(uint32_t requestId, const ConsoleRecordSink* sink) {
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_UNAVAILABLE,
                             CONSOLE_REASON_TEMPORARILY_UNAVAILABLE);
    }
}

// Bridges a Console write onto audioTracksApply()'s two parameter names.
// `fixedKey` is set for the five rows whose operation name IS the key it
// writes (sound.config.random-min and friends), so those rows take only
// `track=` and cannot address any other field; it is NULL for the two
// aggregate rows, where the operator supplies `key=` from the enum their
// registry schema declares and the row's identity is that key set.
struct AudioTracksArg {
    const ConsoleArgs* args;
    const char* fixedKey;
};

static const char* consoleAudioTracksParamGet(void* ctx, const char* name) {
    const AudioTracksArg* adapter = static_cast<const AudioTracksArg*>(ctx);
    if (adapter->fixedKey != nullptr && strcmp(name, "key") == 0) {
        return adapter->fixedKey;
    }
    return consoleArgsFind(*adapter->args, name);
}

// The shared write half of every audioTracksApply row. It runs through the
// tracks Write Window, which holds the config write lock across the snapshot
// read, the core and the Commit Step for the reason
// s_consoleConfigApplyResult's declaration gives above: audioTracksCommitApplied()
// read-modify-writes the shared config cache and then writes NVS, so an
// interleaved config write on any adapter would lose one of the two updates.
static void consoleWriteAudioTracksField(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                         const char* fixedKey, const ConsoleArgs& args,
                                         const ConsoleRecordSink* sink) {
    AudioTracksArg adapter{&args, fixedKey};
    ConfigParamSource params;
    params.ctx = &adapter;
    params.get = consoleAudioTracksParamGet;

    // ~270 B, unlike ConfigApplyResult's 2,628 B - small enough to be an
    // ordinary local on the Console task's stack, so it needs neither a
    // module static nor the sharing hazard one would bring (pin fact 4).
    AudioTracksApplyResult result;
    AudioTracksCommitOutcome commit;
    ConfigSnapshot working = {};
    // The Write Window POST /api/audio/tracks calls (include/api_audio.h).
    if (!audioTracksWriteWindow(params, consoleAudioCatalogSupported(), &working, &result, &commit)) {
        consoleAnswerConfigWriteBusy(requestId, sink);
        return;
    }
    const bool applyHadError = result.error.hasError;

    if (applyHadError) {
        // The core names the field it refused by its own parameter names, which
        // are these rows' argument keys - except a refused value, which it names
        // by the audio Setting it was for (the key, include/config_settings.h).
        // The builder typed that value as `track=`, so that is what is named.
        const char* key = consoleAudioTracksParamGet(&adapter, "key");
        const char* named = (key != nullptr && strcmp(result.error.refusal.field, key) == 0)
                                ? "track"
                                : result.error.refusal.field;
        consoleEmitApplyRefusal(requestId, entry->name, named, result.error.refusal, sink);
        return;
    }
    if (!commit.ok) {
        consoleAnswerAudioCommitFailure(requestId, sink);
        return;
    }
    if (sink->onRecordResult) {
        // A track assignment takes effect for the next play, with no reboot
        // owed and nothing staged - `applied`, the same outcome every other
        // live, persisted config value in this module reports.
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_APPLIED,
                             CONSOLE_REASON_NONE);
    }
}

// One config row that reads and writes a single audio field addressed by a
// key the operation name fixes.
struct ConsoleAudioTrackKeyRow {
    const char* operationName;
    const char* audioKey;
};

static const ConsoleAudioTrackKeyRow g_audioTrackKeyConfigRows[] = {
    {"sound.config.random-min", "rand_min"},
    {"sound.config.random-max", "rand_max"},
    {"sound.config.startup-track", "startup"},
    {"sound.config.boot-complete-track", "sys_boot"},
    {"sound.config.network-down-track", "sys_net_down"},
    // The four mood intervals. They READ here like every row above; a write
    // never reaches this table at all, because the registry marks them
    // read_only and the cascade refuses one before dispatch (see the
    // CONSOLE_OP_CONFIG case below). They are rows here rather than a
    // separate read-only table precisely so that flag is the only thing
    // deciding it: clear it in docs/action-registry.yaml and the row writes,
    // with no code change.
    {"sound.config.mood-interval-quiet", "snd_int_quiet"},
    {"sound.config.mood-interval-mid", "snd_int_mid"},
    {"sound.config.mood-interval-full", "snd_int_full"},
    {"sound.config.mood-interval-awake-plus", "snd_int_awake"},
};
static const size_t kAudioTrackKeyConfigRowCount =
    sizeof(g_audioTrackKeyConfigRows) / sizeof(g_audioTrackKeyConfigRows[0]);

static const ConsoleAudioTrackKeyRow* consoleFindAudioTrackKeyRow(const char* canonicalName) {
    for (size_t i = 0; i < kAudioTrackKeyConfigRowCount; ++i) {
        if (strcmp(g_audioTrackKeyConfigRows[i].operationName, canonicalName) == 0) {
            return &g_audioTrackKeyConfigRows[i];
        }
    }
    return nullptr;
}

static void consoleExecuteAudioTrackKeyConfig(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                              const char* audioKey, char* rawArgs,
                                              const ConsoleRecordSink* sink) {
    const bool isWrite = (rawArgs != nullptr && rawArgs[0] != '\0');
    if (!isWrite) {
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, entry->name);
        }
        consoleEmitAudioTrackFieldSet(requestId, &audioKey, 1, sink);
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                              CONSOLE_REASON_NONE);
        }
        return;
    }

    ConsoleArgs parsedArgs = {};
    if (!consoleParseAudioConfigWrite(requestId, entry, rawArgs, &parsedArgs, sink)) {
        return;
    }
    consoleWriteAudioTracksField(requestId, entry, audioKey, parsedArgs, sink);
}

// sound.config.track-assignments / sound.config.system-track-assignments: the
// two aggregate rows. Read lists that row's whole key set; write sets one of
// them, which is POST /api/audio/tracks' own one-key-per-request contract -
// not an adapter-side batch, and not a widening of it. A bulk write could not
// be offered here even if it were wanted: CONSOLE_ARGS_MAX is 8 key=value
// pairs (include/console_args.h) against these rows' 20 and 7 fields.
static void consoleExecuteAudioTrackSetConfig(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                              const char* const* keys, size_t keyCount,
                                              char* rawArgs, const ConsoleRecordSink* sink) {
    const bool isWrite = (rawArgs != nullptr && rawArgs[0] != '\0');
    if (!isWrite) {
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, entry->name);
        }
        consoleEmitAudioTrackFieldSet(requestId, keys, keyCount, sink);
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                              CONSOLE_REASON_NONE);
        }
        return;
    }

    ConsoleArgs parsedArgs = {};
    if (!consoleParseAudioConfigWrite(requestId, entry, rawArgs, &parsedArgs, sink)) {
        return;
    }
    consoleWriteAudioTracksField(requestId, entry, nullptr, parsedArgs, sink);
}

static void consoleExecuteSoundTrackAssignments(uint32_t requestId,
                                                const ConsoleCatalogEntry* entry, char* rawArgs,
                                                ConsoleCommandSource source,
                                                const ConsoleRecordSink* sink) {
    (void)source;  // audioTracksCommitApplied() takes no CommandSource - the REST handler
                   // it mirrors does not attribute this NVS write to a source either.
    consoleExecuteAudioTrackSetConfig(requestId, entry, kSoundNamedTrackKeys,
                                      kSoundNamedTrackKeyCount, rawArgs, sink);
}

static void consoleExecuteSoundSystemTrackAssignments(uint32_t requestId,
                                                      const ConsoleCatalogEntry* entry,
                                                      char* rawArgs, ConsoleCommandSource source,
                                                      const ConsoleRecordSink* sink) {
    (void)source;  // as above
    consoleExecuteAudioTrackSetConfig(requestId, entry, kSoundSystemTrackKeys,
                                      kSoundSystemTrackKeyCount, rawArgs, sink);
}

// The argument a category-range refusal is pinned on. The core names a refused
// bound by its audio Setting - the key it was for (include/config_settings.h) -
// and the builder typed that bound as `lo=` or `hi=`; every other refusal is
// already in the core's own parameter names, which are the argument keys.
static const char* consoleAudioBoundArgument(const char* field, const ConsoleArgs& args) {
    const char* loKey = consoleArgsFind(args, "lo_key");
    const char* hiKey = consoleArgsFind(args, "hi_key");
    if (loKey != nullptr && strcmp(field, loKey) == 0) {
        return "lo";
    }
    if (hiKey != nullptr && strcmp(field, hiKey) == 0) {
        return "hi";
    }
    return field;
}

// sound.config.category-ranges: lo_key=/hi_key=/lo=/hi= through
// audioCategoryRangeApply() and audioCategoryRangeCommitApplied() - the same
// pair handleAudioCategoryRangePost() runs, and the same pair
// sound.action.set-category-range already reaches from the Console
// (include/console_direct_action_sound.h). This row is that action's
// config-typed view: identical parameters, plus the read the action row has
// no way to offer.
static void consoleExecuteSoundCategoryRanges(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                              char* rawArgs, ConsoleCommandSource source,
                                              const ConsoleRecordSink* sink) {
    (void)source;  // audioCategoryRangeCommitApplied() takes no CommandSource either.
    const bool isWrite = (rawArgs != nullptr && rawArgs[0] != '\0');
    if (!isWrite) {
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, entry->name);
        }
        consoleEmitAudioTrackFieldSet(requestId, kSoundCategoryRangeKeys,
                                      kSoundCategoryRangeKeyCount, sink);
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                              CONSOLE_REASON_NONE);
        }
        return;
    }

    ConsoleArgs parsedArgs = {};
    if (!consoleParseAudioConfigWrite(requestId, entry, rawArgs, &parsedArgs, sink)) {
        return;
    }

    AudioCategoryRangeApplyResult result;
    AudioCategoryRangeCommitOutcome commit;
    ConfigSnapshot working = {};
    // The Write Window POST /api/audio/category-range calls (include/api_audio.h).
    if (!audioCategoryRangeWriteWindow(consoleArgsAsParamSource(parsedArgs),
                                       consoleAudioCatalogSupported(), &working, &result, &commit)) {
        consoleAnswerConfigWriteBusy(requestId, sink);
        return;
    }
    const bool applyHadError = result.error.hasError;

    if (applyHadError) {
        // An unusable key pair, a bound out of range, or a pair that clashes
        // (lo above hi): the core says which and why. A bound is named by its
        // audio Setting (the key it was for); the builder typed it as `lo=` or
        // `hi=`, so that is the argument named.
        consoleEmitApplyRefusal(requestId, entry->name,
                                consoleAudioBoundArgument(result.error.refusal.field, parsedArgs),
                                result.error.refusal, sink);
        return;
    }
    if (!commit.ok) {
        consoleAnswerAudioCommitFailure(requestId, sink);
        return;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_APPLIED,
                             CONSOLE_REASON_NONE);
    }
}

// sound.config.mood-category-map: quiet=/mid=/full=/awakeplus= through
// audioMoodMapApply() and audioMoodMapCommitApplied(). Same relationship to
// sound.action.set-mood-map as the row above has to
// sound.action.set-category-range, and the same registry schema, which names
// the four masks and carries no range for them: each mask is checked by its
// Setting's declaration inside the core (src/config_settings.cpp), so a mask it
// does not take comes back with its range, as over HTTP.
//
// This core touches neither the config cache nor a ConfigSnapshot: its Commit
// Step calls configUpdateAudioMoodMasks(), which bundles validate+apply+persist
// for one atomic write (include/api_audio_mood_map_apply.h). The write lock is
// still taken - the NVS namespace and the mood masks inside it are the same
// shared store every other config writer here serializes on.
static void consoleExecuteSoundMoodCategoryMap(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                               char* rawArgs, ConsoleCommandSource source,
                                               const ConsoleRecordSink* sink) {
    (void)source;  // audioMoodMapCommitApplied() takes no CommandSource either.
    const bool isWrite = (rawArgs != nullptr && rawArgs[0] != '\0');
    if (!isWrite) {
        // One emitter for both typed views of these four masks - this row and
        // sound.api.get-mood-map (#221). It masks them exactly as
        // handleAudioMoodMapGet() does and names them with GET
        // /api/audio/mood-map's own JSON keys, which are also this row's
        // registry param names: one vocabulary across the read, the write and
        // REST.
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, entry->name);
        }
        consoleEmitMoodCategoryMasks(requestId, sink);
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                              CONSOLE_REASON_NONE);
        }
        return;
    }

    ConsoleArgs parsedArgs = {};
    if (!consoleParseAudioConfigWrite(requestId, entry, rawArgs, &parsedArgs, sink)) {
        return;
    }

    AudioMoodMapApplyResult result;
    audioMoodMapApply(consoleArgsAsParamSource(parsedArgs), &result);

    if (result.error.hasError) {
        // All four fields are required with range 0-4095 in the registry
        // schema, so the schema check above already refused everything this
        // core can refuse - handled explicitly rather than assumed away, the
        // same way consoleExecuteSoundSetMoodMap() handles its own, and named
        // by the core's refusal like every other Apply Core answer here.
        consoleEmitApplyRefusal(requestId, entry->name, result.error.refusal.field,
                                result.error.refusal, sink);
        return;
    }
    // The Write Window POST /api/audio/mood-map calls (include/api_audio.h).
    // The Apply Core above reads no config, so it runs before the window, as
    // the REST route runs it.
    AudioMoodMapCommitOutcome commit;
    if (!audioMoodMapWriteWindow(result, &commit)) {
        consoleAnswerConfigWriteBusy(requestId, sink);
        return;
    }
    if (!commit.ok) {
        consoleAnswerAudioCommitFailure(requestId, sink);
        return;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_APPLIED,
                             CONSOLE_REASON_NONE);
    }
}

// sound.config.volume: the config-typed VIEW of the value
// sound.action.set-volume exposes as an action - the same
// system.config.mood / system.action.set-mood pattern already in the cascade,
// where one mechanism is reachable both ways and the config row is the half
// that can also be read. Both halves call the one ADR 0036 Commit Step,
// audioSetVolumeCommitApplied() (include/api_audio.h), which is also what
// handleAudioPost()'s action=volume branch calls: apply through the audio
// queue, then persist as the new default so it survives a reboot.
//
// The registry names this row's executor audioSetVolumeCommitApplied, not
// configApply. configApply() has no volume parameter at all
// (src/web/api_config_apply.cpp), so the registry's previous claim described
// a path that does not exist; the module comment that called this value "set
// inline in the handler" predated the Commit Step's extraction and is gone
// with it.
//
// The level is checked by the volume Setting's declaration
// (consoleCheckSettingArg(), src/config_settings.cpp), the check POST /api/audio
// makes, and refused with its range; the registry names the param and carries
// no range of its own. `volume` is also POST /api/audio's own parameter spelling for this
// value and GET /api/audio/tracks' JSON key for it, so the read field name
// is that key verbatim (docs/console-protocol.md s.3.5) and a read is
// pasteable straight back into a write.
//
// Not staged: a volume change takes effect immediately and is persisted in
// the same step, so the honest outcome is `applied` (ADR 0027's staging
// covers the 15 Component Toggles, not this).
static void consoleExecuteSoundVolumeConfig(uint32_t requestId, const ConsoleCatalogEntry* entry,
                                            char* rawArgs, ConsoleCommandSource source,
                                            const ConsoleRecordSink* sink) {
    const bool isWrite = (rawArgs != nullptr && rawArgs[0] != '\0');
    if (!isWrite) {
        ConfigSnapshot snap = {};
        configCacheRead(&snap);
        char buf[8] = {};
        snprintf(buf, sizeof(buf), "%u", (unsigned)snap.audio.audioVolume);
        if (sink->onRecordBegin) {
            sink->onRecordBegin(requestId, entry->name);
        }
        if (sink->onRecordField) {
            sink->onRecordField(requestId, "volume", buf);
        }
        if (sink->onRecordEnd) {
            sink->onRecordEnd(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                              CONSOLE_REASON_NONE);
        }
        return;
    }

    ConsoleArgs parsedArgs = {};
    if (!consoleParseAudioConfigWrite(requestId, entry, rawArgs, &parsedArgs, sink)) {
        return;
    }

    // Checked by the volume Setting's declaration, the check POST /api/audio
    // makes, and refused with its range (src/config_settings.cpp).
    const ConfigSetting* volume = audioSettingByName("volume", SettingDoor::AudioVolume);
    int32_t level = 0;
    if (volume == nullptr ||
        !consoleCheckSettingArg(requestId, entry->name, "volume", *volume,
                                consoleArgsFind(parsedArgs, "volume"), &level, sink)) {
        return;
    }

    // The Write Window POST /api/audio's volume branch calls (include/api_audio.h).
    AudioSetVolumeCommitOutcome commit;
    if (!audioSetVolumeWriteWindow((uint8_t)level, consoleCommandSourceFor(source), &commit)) {
        consoleAnswerConfigWriteBusy(requestId, sink);
        return;
    }

    if (!commit.queued) {
        // The live apply never reached AudioTask, so nothing was persisted
        // either - the same answer sound.action.set-volume gives for the same
        // refusal (include/console_direct_action_sound.h).
        if (sink->onRecordResult) {
            sink->onRecordResult(requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_QUEUE_FULL,
                                 CONSOLE_REASON_QUEUE_FULL);
        }
        return;
    }
    if (!commit.saved) {
        consoleAnswerAudioCommitFailure(requestId, sink);
        return;
    }
    if (sink->onRecordResult) {
        sink->onRecordResult(requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_APPLIED,
                             CONSOLE_REASON_NONE);
    }
}

// The rows above that carry their own argument set, rather than having their
// key fixed by the operation name (g_audioTrackKeyConfigRows[] holds those).
// A table because these are grouped writes through an audio core, each
// reached through the executor pointer found here.
static const ConsoleConfigExecutorEntry g_audioConfigExecutors[] = {
    {"sound.config.track-assignments", consoleExecuteSoundTrackAssignments},
    {"sound.config.system-track-assignments", consoleExecuteSoundSystemTrackAssignments},
    {"sound.config.category-ranges", consoleExecuteSoundCategoryRanges},
    {"sound.config.mood-category-map", consoleExecuteSoundMoodCategoryMap},
    {"sound.config.volume", consoleExecuteSoundVolumeConfig},
};
static const size_t kAudioConfigExecutorCount =
    sizeof(g_audioConfigExecutors) / sizeof(g_audioConfigExecutors[0]);

static ConsoleConfigExecutorFn consoleFindAudioConfigExecutor(const char* canonicalName) {
    for (size_t i = 0; i < kAudioConfigExecutorCount; ++i) {
        if (strcmp(g_audioConfigExecutors[i].operationName, canonicalName) == 0) {
            return g_audioConfigExecutors[i].executor;
        }
    }
    return nullptr;
}

// =============================================================================
// Private: direct action executors - Commanded Modes (#226 criterion 4) and
// drive motion (#222). One dispatch mechanism, many callers: a plain
// synchronous C function taking validated Console arguments, checked before
// ACTION_REGISTRY[]/RobotActionId resolution in the CONSOLE_OP_ACTION case
// below - never the queued RC dispatch core the OTHER action executors use.
//
// #226's originating set: "Commanded Modes ... go only through
// commanded_modes setters" (criterion 4) - stationary (system.action.set-
// mode), sleep/wake, non-RC control (enable/disable-web-control) and
// rc-debug all call their commanded_modes.h setter directly, reproducing
// exactly the side-effect sequence their REST handler already runs
// (src/web/api_drive.cpp, src/web/api_system.cpp, src/web/api_rc.cpp) rather
// than a second implementation of it - those three files are outside #226's
// edit list, so this reads their logic and calls the same shared functions,
// it does not import a Commit Step from them.
//
// #222 extends the SAME mechanism (not a second pattern - the pinned
// coordinator comment names this reuse explicitly) with drive.action.move
// and the three drive.action.speed-preset-* entries: driveArbiterSubmit()
// and applySpeedPresetPersisted() are the "shared setter" equivalent for
// motion, reproducing src/web/api_drive.cpp's handleDrivePost() /
// handleSpeedPresetPost() consent and clamp logic verbatim, the same
// "read their logic, call their shared functions" rule #226 already
// established for this section.
//
// An operation resolved here is never also looked up in ACTION_REGISTRY[]
// even when it carries a cpp_enum/rc_token for RC-binding purposes
// (system.action.set-mode does, for a momentary RC switch; so does
// drive.action.speed-preset-cycle, whose separate RC-trigger path through
// dispatchRcTriggerActionTest() is unrelated to and unmodified by this
// section) - that binding is unrelated to what the Console runs for the
// same canonical name.
//
// #257: the table these rows lived in (g_directActionExecutors[]) and every
// row's executor body used to live here, in one file five subsequent action-
// wiring tickets (#221 remainder, the sound/dome/servo/drive/system/aux-rc
// sweeps) would all have had to extend in series. Split into one header per
// domain instead - include/console_direct_action_{system,drive,sound,
// aux_rc,servo}.h, each holding that domain's executor bodies and its own
// slice of the table - so those tickets can dispatch file-disjoint in
// parallel. Each header is HEADER-ONLY, #include'd from here and nowhere
// else, and explains why in its own top comment (native's build_src_filter
// is a fenced, explicit allowlist with no room for a new src/console/*.cpp).
// This file keeps the typedef/struct shape (include/
// console_direct_action_types.h), the small cross-cutting helpers every
// domain's bodies call (consoleEmitArgFailure(), consoleCommandSourceFor()
// below, consoleMapDispatchOutcome(), consoleAnswerActionGuardResult(),
// consoleMoodIdValid() - all still defined above, unmoved), and the
// resolution step below that a domain header's own table cannot provide on
// its own: consoleFindDirectActionExecutor() tries each domain's table in
// turn, so no row gains, loses or changes an executor, an outcome or a
// reason versus the single combined table this replaces.
// =============================================================================

#include "console_direct_action_types.h"


#include "console_direct_action_system.h"
#include "console_direct_action_drive.h"
#include "console_direct_action_sound.h"
#include "console_direct_action_aux_rc.h"
#include "console_direct_action_servo.h"
#include "console_direct_action_dome.h"

// Linear scan of one domain's table - the single scan implementation every
// domain lookup below shares, factored out rather than repeated five times.
static ConsoleDirectActionExecutorFn consoleFindInDirectActionTable(
    const ConsoleDirectActionExecutorEntry* table, size_t count, const char* canonicalName) {
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(table[i].operationName, canonicalName) == 0) {
            return table[i].executor;
        }
    }
    return nullptr;
}

static ConsoleDirectActionExecutorFn consoleFindDirectActionExecutor(const char* canonicalName) {
    ConsoleDirectActionExecutorFn found = consoleFindInDirectActionTable(
        g_systemDirectActionExecutors, kSystemDirectActionExecutorCount, canonicalName);
    if (found != nullptr) return found;
    found = consoleFindInDirectActionTable(g_driveDirectActionExecutors, kDriveDirectActionExecutorCount,
                                           canonicalName);
    if (found != nullptr) return found;
    found = consoleFindInDirectActionTable(g_soundDirectActionExecutors, kSoundDirectActionExecutorCount,
                                           canonicalName);
    if (found != nullptr) return found;
    found = consoleFindInDirectActionTable(g_auxRcDirectActionExecutors, kAuxRcDirectActionExecutorCount,
                                           canonicalName);
    if (found != nullptr) return found;
    found = consoleFindInDirectActionTable(g_servoDirectActionExecutors, kServoDirectActionExecutorCount,
                                           canonicalName);
    if (found != nullptr) return found;
    return consoleFindInDirectActionTable(g_domeDirectActionExecutors, kDomeDirectActionExecutorCount,
                                          canonicalName);
}

// =============================================================================
// Public API Implementation
// =============================================================================

void consoleModuleInit(void) {
    // Console module initialization (before LittleFS and web server).
    // The help reader will be set separately via consoleModuleSetHelpReader()
    // after LittleFS is ready (see ADR 0036).

    size_t catalogCount = consoleCatalogGetCount();
    PA_LOG_DEBUG(TAG, "console module initialized, %u operations in catalog", catalogCount);
}

uint32_t consoleGetNextRequestId(void) {
    uint32_t id;
    taskENTER_CRITICAL(&g_requestIdMux);
    id = g_nextRequestId;
    g_nextRequestId = g_nextRequestId + 1;
    taskEXIT_CRITICAL(&g_requestIdMux);
    return id;
}

void consoleExecuteCommand(const ConsoleRequest* request, const ConsoleRecordSink* sink) {
    if (request == nullptr || sink == nullptr) {
        return;
    }

    // The shared argument contract's first step (#221, criterion 1): split
    // the combined line both adapters hand over (ConsoleRequest::operationName
    // - a full "operation key=value ..." string, matching what the web
    // adapter has always sent and what the widened consoleBuildCommandLine()
    // now sends for serial too, include/console_cli_line.h) into a bare
    // operation name and a raw, still-untokenized argument remainder. Copied
    // into a local, mutable scratch buffer (sized to match the web adapter's
    // own command buffer, src/web/api_console.cpp) so consoleSplitCommandLine()
    // and consoleParseArgs() (include/console_args.h) can tokenize/unescape in
    // place without requiring either adapter to hand over mutable storage.
    // Local (stack), not static: consoleExecuteCommand() is called from both
    // the serial task and the web request handler, both on Core 0 - a shared
    // static buffer would let one adapter's in-flight command corrupt the
    // other's if they ever overlapped (#229 owns proving/hardening
    // cross-adapter concurrency; this function does not create a new
    // instance of that hazard while #229 is pending).
    char lineBuf[256];
    snprintf(lineBuf, sizeof(lineBuf), "%s", request->operationName != nullptr ? request->operationName : "");
    char* opName = nullptr;
    char* rawArgs = nullptr;
    consoleSplitCommandLine(lineBuf, &opName, &rawArgs);

    // Meta-command: help [operation]
    if (opName != nullptr && strcmp(opName, "help") == 0) {
        // help's argument is a bare operation name, not a key=value pair -
        // meta-commands have their own grammar, distinct from registry
        // operations (docs/console-protocol.md s.2) - so this reads rawArgs
        // directly rather than through consoleParseArgs().
        const char* targetOp = rawArgs;
        while (*targetOp == ' ') {
            ++targetOp;
        }
        if (*targetOp == '\0') {
            // "help" with no arguments - emit general help
            if (sink->onRecordBegin) {
                sink->onRecordBegin(request->requestId, "help");
            }
            // detach_key names how to leave the console (#219 D4). Serial only:
            // the field used to hand the browser adapter a value it must not
            // claim ("close browser tab (web)") - the criterion is explicit
            // that the web adapter has no detach convention of its own. Present
            // exactly when there is one, matching the reason= field's convention.
            if (request->source == CONSOLE_SOURCE_SERIAL && sink->onRecordField) {
                sink->onRecordField(request->requestId, "detach_key", CONSOLE_DETACH_KEY_SERIAL);
            }
            if (sink->onRecordField) {
                sink->onRecordField(request->requestId, "hint", "Type 'operations' to list all commands");
            }
            if (sink->onRecordEnd) {
                sink->onRecordEnd(request->requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                                 CONSOLE_REASON_NONE);
            }
            return;
        }
        consoleEmitHelpForOperation(request->requestId, targetOp, sink);
        return;
    }

    // Meta-command: operations [type=<type>]
    if (opName != nullptr && strcmp(opName, "operations") == 0) {
        ConsoleArgs parsedArgs = {};
        ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, &parsedArgs);
        if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
            consoleEmitArgParseError(request->requestId, parseStatus, sink);
            return;
        }

        const char* filterType = consoleArgsFind(parsedArgs, "type");

        // "type" is the only key "operations" recognizes; any other
        // supplied key is unknown rather than silently ignored (matching
        // criterion 2's "unknown key -> invalid with the key named" for
        // registry operations - applied here too so a typo like
        // "operations tyep=action" is reported, not answered as if it were
        // bare "operations").
        for (size_t i = 0; i < parsedArgs.count; ++i) {
            if (strcmp(parsedArgs.items[i].key, "type") != 0) {
                consoleEmitArgFailure(request->requestId, "operations", parsedArgs.items[i].key,
                                      CONSOLE_REASON_UNKNOWN_ARGUMENT, sink);
                return;
            }
        }

        // A type= filter must name one of the catalog's four types. Without this
        // check an unrecognized value (typo, or a value from a future registry
        // type) fell through to a filter that matches nothing and answered
        // status=ok outcome=completed with zero items - indistinguishable on the
        // wire from "no operations of this type exist", which hides the typo from
        // the operator instead of naming it (#219 D1).
        if (filterType != nullptr &&
            strcmp(filterType, CONSOLE_CATALOG_TYPE_ACTION) != 0 &&
            strcmp(filterType, CONSOLE_CATALOG_TYPE_STATUS) != 0 &&
            strcmp(filterType, CONSOLE_CATALOG_TYPE_CONFIG) != 0 &&
            strcmp(filterType, CONSOLE_CATALOG_TYPE_EVENT) != 0) {
            if (sink->onRecordResult) {
                sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                    CONSOLE_OUTCOME_INVALID, CONSOLE_REASON_OUT_OF_RANGE);
            }
            return;
        }

        size_t catalogCount = 0;
        const ConsoleCatalogEntry* entries = consoleCatalogGetEntries(&catalogCount);

        if (sink->onRecordBegin) {
            sink->onRecordBegin(request->requestId, "operations");
        }

        for (size_t i = 0; i < catalogCount; ++i) {
            const ConsoleCatalogEntry* entry = &entries[i];

            // Skip if type filter is specified and does not match
            if (filterType != nullptr && strcmp(entry->type, filterType) != 0) {
                continue;
            }

            // Emit each operation as an item record
            // Format: name (type, [reason if unavailable])
            //
            // The three annotations are the three availability facts knowable
            // without executing, in the order execution checks them: board,
            // build, then not-on-console (the registry's `console:`, ADR 0037
            // Amendment 2026-10-06). Discovery never annotates
            // executor-not-ready: that is an execution-time answer (ADR 0037),
            // and the branch that used to emit it here was unreachable for the
            // life of the catalog's readiness flag, which read `true` for every
            // entry.
            if (sink->onRecordItem) {
                char itemBuf[256];
                if (!entry->available_on_board) {
                    snprintf(itemBuf, sizeof(itemBuf), "%s (%s, not-on-this-board)",
                            entry->name, entry->type);
                } else if (!entry->available_in_build) {
                    snprintf(itemBuf, sizeof(itemBuf), "%s (%s, not-in-this-build)",
                            entry->name, entry->type);
                } else if (entry->console_excluded != CONSOLE_EXCLUSION_NONE) {
                    snprintf(itemBuf, sizeof(itemBuf), "%s (%s, not-on-console)",
                            entry->name, entry->type);
                } else {
                    snprintf(itemBuf, sizeof(itemBuf), "%s (%s)",
                            entry->name, entry->type);
                }
                sink->onRecordItem(request->requestId, itemBuf);
            }
        }

        if (sink->onRecordEnd) {
            sink->onRecordEnd(request->requestId, CONSOLE_STATUS_OK, CONSOLE_OUTCOME_COMPLETED,
                             CONSOLE_REASON_NONE);
        }
        return;
    }

    // Check if operation is known
    if (!consoleIsKnownOperation(opName)) {
        // Unknown operation: return single result record (guard path)
        if (sink->onRecordResult) {
            sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR, CONSOLE_OUTCOME_INVALID,
                                CONSOLE_REASON_UNKNOWN_OPERATION);
        }
        return;
    }

    // Check if operation is available on this board
    if (!consoleIsAvailableOnBoard(opName)) {
        // Unavailable operation: return single result record (guard path)
        if (sink->onRecordResult) {
            sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                CONSOLE_OUTCOME_UNAVAILABLE, CONSOLE_REASON_NOT_ON_THIS_BOARD);
        }
        return;
    }

    // Check if the operation was compiled into this image.
    //
    // Without this guard a build-gated operation fell past the board check -
    // the only availability check there was - and answered with whatever the
    // executor lookup below failed with: executor-not-ready, which means
    // "nobody has wired this yet" and
    // so implies it could start working once someone does. That is the wrong
    // answer twice over: the feature is absent by build configuration, and
    // the `operations` listing a line earlier already said `not-in-this-build`
    // for the same row. Two surfaces, two different answers to one question
    // (routed here from #219).
    //
    // Checked AFTER the board check and in the same order the listing above
    // renders its reason, so a row that is both off-board and out-of-build
    // gets one reason from discovery and execution alike.
    if (!consoleIsAvailableInBuild(opName)) {
        if (sink->onRecordResult) {
            sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                CONSOLE_OUTCOME_UNAVAILABLE, CONSOLE_REASON_NOT_IN_THIS_BUILD);
        }
        return;
    }

    // An operation the registry declares is never on the Console answers so
    // before any type's dispatch, and so before the ACTION_REGISTRY[] name
    // lookup an action would otherwise fall through to executor-not-ready.
    // Third, after board and build, in the order the `operations` listing
    // renders its annotation. `help <op>` names the page that does it instead.
    if (consoleIsNeverOnConsole(opName)) {
        if (sink->onRecordResult) {
            sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                CONSOLE_OUTCOME_UNAVAILABLE, CONSOLE_REASON_NOT_ON_CONSOLE);
        }
        return;
    }

    // Execute the operation based on its type
    ConsoleOperationType opType = consoleGetOperationType(opName);

    switch (opType) {
        case CONSOLE_OP_STATUS: {
            // Status queries take no arguments (docs/console-protocol.md
            // s.1.1) - any supplied key is unknown rather than silently
            // ignored, matching the same rule applied to `operations` above
            // and to registry actions below.
            if (rawArgs != nullptr && rawArgs[0] != '\0') {
                ConsoleArgs parsedArgs = {};
                ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, &parsedArgs);
                if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
                    consoleEmitArgParseError(request->requestId, parseStatus, sink);
                    break;
                }
                if (parsedArgs.count > 0) {
                    consoleEmitArgFailure(request->requestId, opName, parsedArgs.items[0].key,
                                          CONSOLE_REASON_UNKNOWN_ARGUMENT, sink);
                    break;
                }
            }

            ConsoleStatusExecutorFn executor = consoleFindStatusExecutor(opName);
            if (executor != nullptr) {
                // A real query: begin + fields (emitted by the executor) + end.
                if (sink->onRecordBegin) {
                    sink->onRecordBegin(request->requestId, opName);
                }
                executor(request->requestId, sink);  // executor emits fields + calls onRecordEnd
                break;
            }

            // No dispatch table row. The catalog's is_query flag (generated
            // from the registry's fields:/is_query: false, #212) distinguishes
            // two different reasons nothing runs, so the operator sees which
            // one applies instead of one generic answer for both:
            const ConsoleCatalogEntry* entry = consoleCatalogFindByName(opName);
            bool isQuery = (entry != nullptr) && entry->is_query;
            if (sink->onRecordResult) {
                if (isQuery) {
                    // fields: is present, so this should be queryable, but no
                    // dispatch table row exists yet - genuinely not wired.
                    sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                        CONSOLE_OUTCOME_UNAVAILABLE,
                                        CONSOLE_REASON_EXECUTOR_NOT_READY);
                } else {
                    // is_query: false (#212): this row only describes a field
                    // inside another query's response, never an independently
                    // executable command - not "not ready", never will be.
                    sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                        CONSOLE_OUTCOME_UNAVAILABLE, CONSOLE_REASON_NOT_EXECUTABLE);
                }
            }
            break;
        }

        case CONSOLE_OP_ACTION: {
            // Resolved once here (by canonical name or alias) and reused by
            // both the Commanded Mode direct-executor check and the
            // RobotActionId fallback below - consoleIsKnownOperation()
            // already guaranteed this resolves (checked earlier in this
            // function), so entry is never null past this point.
            const ConsoleCatalogEntry* entry = consoleFindByNameOrAlias(opName);

            // Commanded Modes first (#226 criterion 4): an operation resolved
            // by consoleFindDirectActionExecutor() (one of the per-domain
            // direct-action tables, #257) is dispatched through its
            // commanded_modes.h setter directly and never reaches
            // ACTION_REGISTRY[]/the queued RC dispatch below, even for
            // system.action.set-mode, which does carry a cpp_enum/rc_token
            // for an unrelated RC-binding purpose - looked up by canonical
            // name so an alias (e.g. its rc_token) resolves the same way.
            ConsoleDirectActionExecutorFn directExecutor =
                (entry != nullptr) ? consoleFindDirectActionExecutor(entry->name) : nullptr;
            if (directExecutor != nullptr) {
                ConsoleArgs parsedArgs = {};
                ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, &parsedArgs);
                if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
                    consoleEmitArgParseError(request->requestId, parseStatus, sink);
                    break;
                }
                directExecutor(request->requestId, entry->name, parsedArgs, request->source, sink);
                break;
            }

            // Named body/dome sequences (the dome.seq.* family), decided by
            // the CATALOG and nothing else - the same rule read_only follows
            // in the config case below. consoleCatalogSequenceFor()
            // (include/console_catalog.h) answers with the literal DM:<NAME>
            // the registry's own `marcduino_cmd:` records for that row, so
            // this dispatcher carries no list of sixteen operation names and
            // a seventeenth row added to docs/action-registry.yaml executes
            // with no edit here.
            //
            // Placed after the per-domain direct executors so an operation
            // that has one keeps it: dome.action.dome-sequence's
            // `marcduino_cmd:` is the placeholder 'DM:<NAME>', not a name -
            // the generator's filter already excludes it, and this order
            // means even a future placeholder that slipped through could not
            // displace a real executor.
            if (entry != nullptr && consoleCatalogSequenceFor(entry->name) != nullptr) {
                ConsoleArgs parsedArgs = {};
                ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, &parsedArgs);
                if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
                    consoleEmitArgParseError(request->requestId, parseStatus, sink);
                    break;
                }
                consoleExecuteDomeNamedSequence(request->requestId, entry->name, parsedArgs,
                                                request->source, sink);
                break;
            }

            // Resolve the (possibly aliased) operation name to its
            // RobotActionId via ACTION_REGISTRY[] (#220). Not found here
            // means this action has no RC-bindable target yet - a motion
            // target #222 owns, or one of the three rows below.
            //
            // EVERY action row that still answers EXECUTOR_NOT_READY lands
            // here on purpose, and each one has a recorded reason on its own
            // docs/action-registry.yaml entry (#221). They are three: a real
            // core the Console module cannot reach without editing a file
            // #221 fenced. Probed, not assumed - the compiler and linker
            // errors are quoted on each registry entry:
            //   system.api.get-coredump-status   esp_core_dump_image_get()
            //   system.action.erase-coredump     esp_core_dump_image_erase()
            //   system.api.get-admission-trace   webAdmissionTraceInstance()
            // test_the_executor_not_ready_set_is_exactly_the_unwired_rows
            // (test/test_native/test_console_module) names them and fails if a
            // fourth appears, so a new unwired row cannot join this set
            // silently.
            //
            // The operations that are never on the Console - file transfers,
            // editor steps, browser-only acts, the browser Console Adapter -
            // never reach here: the registry declares them with `console:` and
            // the not-on-console guard above answers them (ADR 0037 Amendment
            // 2026-10-06, #474).
            //
            // servo.api.get-outputs was once a group of its own - a read with
            // no Console record shape yet (#347) - until #362 gave it one: it
            // is a status row now, answered by consoleExecuteServoApiGetOutputs()
            // through g_statusExecutors[], because the bench side needs the
            // rows where there is no WiFi.
            RobotActionId target = ROBOT_ACTION_NONE;
            if (entry != nullptr && consoleFindRobotActionId(entry->name, &target)) {
                // Tokenize the argument remainder ONCE here (#221 criterion
                // 1: the one fixed-capacity representation every executor
                // reads from). Schema validation happens inside
                // consoleExecuteAction(), AFTER its guard check - not here -
                // so a target the guard refuses outright (an analog motion
                // target, say) still answers on the guard's own terms
                // rather than a schema failure for arguments a dispatch
                // that will never run does not need.
                ConsoleArgs parsedArgs = {};
                ConsoleArgParseStatus parseStatus = consoleParseArgs(rawArgs, &parsedArgs);
                if (parseStatus != CONSOLE_ARGS_PARSE_OK) {
                    consoleEmitArgParseError(request->requestId, parseStatus, sink);
                    break;
                }

                consoleExecuteAction(request->requestId, entry, target, request->source, parsedArgs,
                                     sink);
                break;
            }
            if (sink->onRecordResult) {
                sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                    CONSOLE_OUTCOME_UNAVAILABLE, CONSOLE_REASON_EXECUTOR_NOT_READY);
            }
            break;
        }

        case CONSOLE_OP_CONFIG: {
            // Resolve the (possibly aliased) operation name to a Component
            // Toggle field, mirroring how CONSOLE_OP_ACTION above resolves a
            // RobotActionId - one dispatch point, add a row rather than edit
            // this switch's control flow (#223's own rule, extended here to
            // config rows: see consoleExecuteComponentToggle()'s header
            // comment for why this row is hand-written rather than a
            // catalog-driven table like g_statusExecutors).
            const ConsoleCatalogEntry* entry = consoleFindByNameOrAlias(opName);

            // Read-only rows, decided by the CATALOG and nothing else. The
            // registry's `read_only: true` reaches this flag through the
            // generator (include/console_catalog.h), the same way a
            // parameter's write_excluded does for secrets - so a row marked
            // read-only tomorrow is refused here with no edit to this file,
            // and this dispatcher never carries a list of operation names.
            // A list would pass every test this ticket writes and be wrong
            // the moment a fifth such row appeared.
            //
            // Placed before every executor lookup below, including the
            // Component Toggle branch, because the rule belongs to the
            // operation rather than to whichever executor happens to serve
            // it. A bare read falls straight through: read_only refuses the
            // WRITE, it does not make the row unanswerable.
            const bool isConfigWrite = (rawArgs != nullptr && rawArgs[0] != '\0');
            if (entry != nullptr && entry->read_only && isConfigWrite) {
                if (sink->onRecordResult) {
                    sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                        CONSOLE_OUTCOME_INVALID, CONSOLE_REASON_READ_ONLY);
                }
                break;
            }

            const ComponentToggleField* toggleField =
                (entry != nullptr) ? consoleFindComponentToggleField(entry->name) : nullptr;
            if (toggleField != nullptr) {
                consoleExecuteComponentToggle(request->requestId, entry, toggleField,
                                              request->source, rawArgs, sink);
                break;
            }

            // system.config.mood: the config-typed view of active mood, one
            // of criterion 4's five Commanded Modes (real executor is
            // applyMood(), not the registry's stated configApply - see the
            // include comment at the top of this file).
            if (entry != nullptr && strcmp(entry->name, "system.config.mood") == 0) {
                consoleExecuteMoodConfig(request->requestId, entry, rawArgs, sink);
                break;
            }

            // wifi.config.settings: the one GROUPED config write (#227) -
            // several fields validated as one configuration through the POST
            // /api/wifi Apply Core, which is why it cannot be a row in the
            // single-field scalar table below.
            if (entry != nullptr && strcmp(entry->name, "wifi.config.settings") == 0) {
                consoleExecuteWifiSettings(request->requestId, entry, rawArgs, sink);
                break;
            }

            // sound.config.* - the nine rows whose write path is one of the
            // three audio Apply Cores (#226). Two tables, because the rows
            // split two ways: those whose operation name fixes the audio key
            // they address, and those that carry their own argument set.
            const ConsoleAudioTrackKeyRow* audioTrackKeyRow =
                (entry != nullptr) ? consoleFindAudioTrackKeyRow(entry->name) : nullptr;
            if (audioTrackKeyRow != nullptr) {
                consoleExecuteAudioTrackKeyConfig(request->requestId, entry,
                                                  audioTrackKeyRow->audioKey, rawArgs, sink);
                break;
            }

            ConsoleConfigExecutorFn audioExecutor =
                (entry != nullptr) ? consoleFindAudioConfigExecutor(entry->name) : nullptr;
            if (audioExecutor != nullptr) {
                audioExecutor(request->requestId, entry, rawArgs, request->source, sink);
                break;
            }

            const ConfigSetting* setting =
                (entry != nullptr) ? consoleFindSettingOp(entry->name) : nullptr;
            if (setting != nullptr) {
                consoleExecuteSettingOp(request->requestId, entry, *setting, rawArgs,
                                        request->source, sink);
                break;
            }

            // One Setting of one Output: named by its board Output rather than
            // by a form name, so it is not a row of g_settingOps.
            if (entry != nullptr && strcmp(entry->name, "aux.config.led-count") == 0) {
                consoleExecuteAuxLedCount(request->requestId, entry, rawArgs, request->source, sink);
                break;
            }

            // Every other type=config row not yet added as a row above is not
            // wired.
            if (sink->onRecordResult) {
                sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                    CONSOLE_OUTCOME_UNAVAILABLE, CONSOLE_REASON_EXECUTOR_NOT_READY);
            }
            break;
        }

        case CONSOLE_OP_EVENT:
            // Events are never executable - they are signals, not commands.
            // Return distinct reason so operator does not retry.
            if (sink->onRecordResult) {
                sink->onRecordResult(request->requestId, CONSOLE_STATUS_ERR,
                                    CONSOLE_OUTCOME_UNAVAILABLE, CONSOLE_REASON_NOT_EXECUTABLE);
            }
            break;
    }
}
