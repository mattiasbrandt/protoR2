// =============================================================================
// include/drive_arbiter.h
//
// Drive Output Arbiter  --  centralizes drive command arbitration from multiple
// sources (RC / SBUS and Web API).
//
// Design:
//   - submit(): Called from RcInputTask (Core 1) and HTTP handlers (Core 0).
//     Thread-safe via spinlock. Records source, speed, steer, and timestamp.
//   - resolve(): Called only from DriveTask (Core 1), once per control loop.
//     Returns the final drive output: speed, steer, failsafe active, and active source.
//     Pure function of its inputs (no side effects beyond FailsafeGate query).
//
// Arbitration logic (#631; first match wins, docs/failsafe.md, Layer 3):
//   - A moved stick, or a radio commanded stop: the radio, whatever the web
//     sent and whichever is newer.
//   - With the sticks centred (RC speed and steer zero, not a stop), only a
//     web command sent after the last moved stick counts: a web commanded
//     stop resolves as stopNow, web control on or off; with web control on, a
//     fresh web command drives, and an expired one resolves as stopNow (the
//     dead-man stop), the radio still the active source and no failsafe layer
//     raised. A web command older than the last moved stick is ignored.
//   - Otherwise the most recent source (within timeout window) wins.
//   - Web source times out after cfg_webDriveTimeoutMs. The timeout holds the
//     output at zero only while the web command is also the most recent one;
//     any newer command, an RC one included, ends the hold.
//   - Speed/steer are clamped to +/-speedLimitMax before output.
//   - If any failsafe layer or web timeout is active, output is zeroed.
//   - A commanded stop (driveArbiterSubmitStop()) and "no valid source" resolve
//     as stopNow; a centred stick or a released drive button is an ordinary
//     zero (#625).
// =============================================================================
#pragma once

#include <cstdint>

// Drive source enumeration (replaces CommandSource for drive-specific use)
enum class DriveSource : uint8_t {
    RC       = 0,  // RC radio via SBUS receiver
    WEB_API  = 1,  // Browser / REST API
};

// Final drive output for this tick
struct DriveOutput {
    int16_t speed;              // -speedLimitMax .. +speedLimitMax
    int16_t steer;              // -speedLimitMax .. +speedLimitMax
    bool failsafeActive;        // true if FailsafeGate or web timeout requires zero output
    bool webTimedOut;           // true when the web command is stale AND no newer RC command exists
    bool rcTimedOut;            // true when the latest RC command is stale (diagnostics)
    // True when the output must reach zero now rather than ease there (#625):
    // the winning source's command is a commanded stop, no source is valid
    // (boot, or every command stale), or the browser went quiet over centred
    // sticks with web control on (#631). False for an ordinary zero. It does not
    // repeat failsafeActive -- a web timeout hold can zero the output while an
    // ordinary RC zero wins -- so a stop that must not be eased is
    // `failsafeActive || stopNow`.
    bool stopNow;
    // True only for the browser's dead-man stop: web control on, the browser's
    // command expired over centred sticks (#631). A stopNow that is not a stop
    // anyone made, so Reactions do not read it as one (#630). stopNow alone
    // cannot say so: it is a commanded stop too. Raises no failsafe layer.
    bool deadManStop;
    DriveSource activeSource;   // which source provided the current output (RC or WEB_API)
    uint32_t activeTimestampMs; // submit timestamp of the winning source (for status mirrors)
};

// Arbiter configuration (read from robotState at each resolve() call)
struct DriveArbiterConfig {
    int16_t speedLimitMax;      // Clamp limit (typically SPEED_LIMIT_MAX)
    uint32_t webDriveTimeoutMs; // Web timeout threshold
    uint32_t rcDriveTimeoutMs;  // RC timeout threshold (from sbusTimeoutMs)
    // robotState.webControlEnabled. Last, so an initialiser that names only the
    // fields above leaves it false: web control off, newest command wins.
    bool webControlEnabled;
};

// Thread-safe initialization: must be called once from main.cpp before task creation.
// Passes the robotState mutex for spinlock-based critical sections.
void driveArbiterInit(void* mux_ptr);

// Submit intent from any source (RC or WEB_API).
// Called from RcInputTask (Core 1) and HTTP handler tasks (Core 0).
// Thread-safe: acquires the robotState spinlock internally.
void driveArbiterSubmit(DriveSource src,
                        int16_t speed,
                        int16_t steer,
                        uint32_t timestampMs);

// Submit a commanded stop from `src`: speed and steer zero, marked so that it
// resolves as stopNow while it is that source's latest command. Same threading
// and timestamp rules as driveArbiterSubmit(); the next command from `src`
// replaces it.
void driveArbiterSubmitStop(DriveSource src, uint32_t timestampMs);

// Resolve final output for this tick.
// Called only from DriveTask (Core 1), once per control loop.
// Pure read of arbiter state and FailsafeGate; no side effects.
DriveOutput driveArbiterResolve(const DriveArbiterConfig& cfg,
                                uint32_t nowMs);
