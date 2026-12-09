// =============================================================================
// include/console_module.h
//
// Controller Console module - transport-independent operation processor.
// ADR 0036: one operation core below HTTP handlers, structured key=value records.
//
// Public interface for both serial and web adapters to execute operations
// and receive Console Records.
// =============================================================================

#pragma once

#include <stddef.h>
#include <stdint.h>

// =============================================================================
// Command Sources (ADR 0036)
// =============================================================================
typedef enum {
    CONSOLE_SOURCE_SERIAL = 0,
    CONSOLE_SOURCE_WEB = 1,
} ConsoleCommandSource;

// The serial adapter's detach convention (Ctrl+C, docs/console-protocol.md
// section 8; `pio device monitor --exit-char` default 3, not overridden in
// platformio.ini). Named once so the ready banner (src/tasks/console_task.cpp)
// and the bare `help` meta-command's detach_key field (console_module.cpp)
// can't drift apart (#219 D4). The web adapter has no detach convention of its
// own and must not claim this one - it gets no detach_key field at all.
#define CONSOLE_DETACH_KEY_SERIAL "Ctrl-C"

// =============================================================================
// Operation Types (from registry)
// =============================================================================
typedef enum {
    CONSOLE_OP_ACTION = 0,
    CONSOLE_OP_STATUS = 1,
    CONSOLE_OP_CONFIG = 2,
    CONSOLE_OP_EVENT = 3,
} ConsoleOperationType;

// =============================================================================
// Stable Outcome and Reason Sets (ADR 0036)
// =============================================================================
typedef enum {
    CONSOLE_STATUS_OK = 0,
    CONSOLE_STATUS_ERR = 1,
} ConsoleStatus;

typedef enum {
    CONSOLE_OUTCOME_QUEUED = 0,
    CONSOLE_OUTCOME_APPLIED = 1,
    CONSOLE_OUTCOME_STAGED_UNTIL_REBOOT = 2,
    CONSOLE_OUTCOME_UNAVAILABLE = 3,
    CONSOLE_OUTCOME_BLOCKED = 4,
    CONSOLE_OUTCOME_QUEUE_FULL = 5,
    CONSOLE_OUTCOME_INVALID = 6,
    CONSOLE_OUTCOME_INTERNAL_ERROR = 7,
    // Answered in full before the end record was written: queries (help,
    // status) complete synchronously, so "queued" would describe work that
    // never entered a queue. Distinct from APPLIED, which means state changed.
    CONSOLE_OUTCOME_COMPLETED = 8,
} ConsoleOutcome;

// NONE is 0 so a zero-initialised record carries "no reason" rather than
// borrowing a real availability reason. A success path must pass NONE: the
// adapters decide whether to render the field by testing against it, so any
// real value passed as filler would be printed as though it applied.
typedef enum {
    CONSOLE_REASON_NONE = 0,
    CONSOLE_REASON_NOT_IN_THIS_BUILD = 1,
    CONSOLE_REASON_NOT_ON_THIS_BOARD = 2,
    CONSOLE_REASON_COMPONENT_DISABLED = 3,
    CONSOLE_REASON_BLOCKED_BY_STATE = 4,
    CONSOLE_REASON_TEMPORARILY_UNAVAILABLE = 5,
    CONSOLE_REASON_LINE_TOO_LONG = 6,
    CONSOLE_REASON_SECRET_NOT_SETTABLE = 7,
    CONSOLE_REASON_UNKNOWN_OPERATION = 8,
    CONSOLE_REASON_UNKNOWN_ARGUMENT = 9,
    CONSOLE_REASON_MISSING_ARGUMENT = 10,
    CONSOLE_REASON_OUT_OF_RANGE = 11,
    CONSOLE_REASON_NOT_EXECUTABLE = 12,
    CONSOLE_REASON_EXECUTOR_NOT_READY = 13,
    CONSOLE_REASON_QUEUE_FULL = 14,
    // A quoted value's escaping/quoting/UTF-8 byte structure did not parse,
    // or a command line carried a bare word where a key=value pair was
    // required (docs/console-protocol.md s.1.2/1.3, #221). Distinct from
    // UNKNOWN_ARGUMENT/MISSING_ARGUMENT/OUT_OF_RANGE, which all presume the
    // line parsed into key=value pairs in the first place - this reason
    // fires when it never did.
    CONSOLE_REASON_MALFORMED_ARGUMENT = 15,
    // The operation exists and reads, but nothing in the firmware writes the
    // value it names, so no argument can be accepted for it
    // (docs/console-protocol.md s.4.2). Distinct from EXECUTOR_NOT_READY,
    // which promises wiring that has not happened yet, and from
    // SECRET_NOT_SETTABLE, which is about a value deliberately withheld from
    // this transport rather than one with no write path at all. Carried by
    // the operation, from the registry's `read_only: true` through the
    // generated catalog - never from a list of names in the dispatcher.
    CONSOLE_REASON_READ_ONLY = 16,
    // A known Part that no Output on this droid claims, so nothing moves when
    // a step names it (#301). The sixth Availability Reason, and the only one
    // that is a fact about the builder's wiring rather than about the image,
    // the board or a toggle - which is why reporting an unwired Part as
    // COMPONENT_DISABLED would be wrong: that names a deliberate choice.
    //
    // Never cached from discovery. Authoring a step for an arm that is not
    // wired yet is legal, and the same saved step starts working the moment an
    // Output records the Part, with no re-authoring - so the question is asked
    // of the Servo Output table at execution, every time
    // (droidPartAvailabilityFromRow(), include/droid_part_availability.h).
    CONSOLE_REASON_PART_NOT_ASSIGNED = 17,
    // The value is fine on its own and clashes with another one, sent or
    // saved - speed presets that are not distinct, dome pulses out of order
    // (ADR 0011 amended 2026-09-25, #425). Distinct from OUT_OF_RANGE because
    // nothing is out of range, and no `accepts=` can say what would be taken.
    // Names the argument that was sent.
    CONSOLE_REASON_CONFLICT = 18,
    // The dome does not know where it points, so there is nothing to turn
    // from: an estop, Sleep Mode, a boot or (with a SyRen on the Sabertooth's
    // wire) lost radio contact forgot it, and only the builder's "front is
    // here" makes it believed again (ADR 0051, #445, #602). Go home and a
    // bearing step report it; neither moves the dome.
    CONSOLE_REASON_BEARING_UNKNOWN = 19,
    // The dome's full turn has not been timed, or which way positive turns it
    // has not been said, so no turn can be planned and no bearing believed
    // (#445). A fact about the builder's calibration, the way part-not-assigned
    // is one about their wiring.
    CONSOLE_REASON_DOME_NOT_CALIBRATED = 20,
    // The fitted sound module plays one sound at a time, so a Background Track
    // a Sequence starts does not play; the rest of the routine runs (ADR 0054).
    // A fact about the module the builder fitted, the way part-not-assigned is
    // one about their wiring, read from its registry row's AUDIO_CAP_MIXES.
    CONSOLE_REASON_MODULE_CANNOT_MIX = 21,
    // The operation is never on the Console - a file transfer, a step of the
    // Sequences editor, an act that only orders a browser page, the browser
    // Console Adapter itself - and the builder does it on a page instead
    // (ADR 0037 Amendment 2026-10-06, #474). Declared on the registry row and
    // carried by the catalog (console_excluded/console_page), so unlike
    // EXECUTOR_NOT_READY it is known at discovery and never becomes work.
    // Distinct from NOT_EXECUTABLE, which is a row that only describes a field
    // of another query: these operations exist on the droid.
    CONSOLE_REASON_NOT_ON_CONSOLE = 22,
} ConsoleReason;

// =============================================================================
// Request Structure
// =============================================================================
typedef struct {
    uint32_t requestId;
    ConsoleCommandSource source;
    // The full typed command line, e.g. "system.status.health" or
    // "dome.action.marcduino-command value=:OP1" - both adapters hand over
    // the combined "operation key=value ..." string (see
    // include/console_cli_line.h and src/web/api_console.cpp), never
    // pre-split. consoleExecuteCommand() splits it into a bare operation
    // name plus a raw argument remainder as its own first step
    // (consoleSplitCommandLine(), include/console_args.h), then tokenizes
    // the remainder into a ConsoleArgs table (consoleParseArgs(), same
    // header) exactly once - this is the one shared argument contract every
    // executor reads from, on both adapters (#221, ADR 0036, docs/console-
    // protocol.md s.1.2).
    const char* operationName;
} ConsoleRequest;

// =============================================================================
// Console Record Sink (adapter receives records from module)
// Called by the Console module to output records. Adapter implements this.
// =============================================================================
typedef struct {
    // Called at the start of a multi-record response (e.g., status query)
    void (*onRecordBegin)(uint32_t requestId, const char* operationType);

    // Called for each field in a status response
    // name and value are not NULL, but valid only during the callback's duration.
    // The module reuses a single buffer for successive field emissions, so adapters
    // that retain values must copy them into owned storage.
    void (*onRecordField)(uint32_t requestId, const char* name, const char* value);

    // Called for list items (T2+ scope)
    void (*onRecordItem)(uint32_t requestId, const char* value);

    // Called for a single-record response (error, action completion, config write).
    // Per docs/console-protocol.md, guard paths (unknown operation, unavailable,
    // non-status operation type) emit a single type=result record, not begin+end.
    void (*onRecordResult)(uint32_t requestId, ConsoleStatus status,
                          ConsoleOutcome outcome, ConsoleReason reason);

    // Called at the end of a multi-record response (after all fields/items)
    void (*onRecordEnd)(uint32_t requestId, ConsoleStatus status, ConsoleOutcome outcome,
                       ConsoleReason reason);
} ConsoleRecordSink;

// =============================================================================
// Help Text Reader (Dependency Injection)
// =============================================================================
// The Console module reads help text on demand from a reader that the caller
// provides. This allows LittleFS-backed reads on Arduino and memory-backed reads
// in native tests. A NULL reader means "help unavailable" (graceful degradation).
// =============================================================================

typedef struct {
    // Seek to offset in the help file. Returns true on success.
    // ctx is the pointer provided in the reader struct.
    bool (*seek)(void* ctx, uint32_t offset);

    // Read bytes from current position into out_buffer.
    // Returns the number of bytes read (0 on failure or EOF).
    // ctx is the pointer provided in the reader struct.
    size_t (*read)(void* ctx, char* out_buffer, size_t len);

    // Caller-owned context (e.g., a File handle on Arduino, a buffer pointer in tests)
    void* ctx;
} ConsoleHelpReader;

// Set the help reader for the Console module.
// Pass NULL to disable help text (graceful degradation if LittleFS is unavailable).
// Called from setup() after LittleFS is ready (see ADR 0036).
void consoleModuleSetHelpReader(const ConsoleHelpReader* reader);

// =============================================================================
// Public API
// =============================================================================

// Initialize the Console module (call once from setup() after config loads)
void consoleModuleInit(void);

// Execute a console command and emit records through the sink.
// The module calls sink callbacks for each record.
// Request ID must be assigned by the caller (one global counter across adapters).
void consoleExecuteCommand(const ConsoleRequest* request, const ConsoleRecordSink* sink);

// Get the next request ID (monotonic across both adapters)
uint32_t consoleGetNextRequestId(void);
