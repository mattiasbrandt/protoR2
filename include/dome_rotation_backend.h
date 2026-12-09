// =============================================================================
// include/dome_rotation_backend.h
//
// The Dome Rotation backend seam (#504), shaped like the Foot Drive's
// (include/drive_backend.h, #339).
//
// WHERE THE LINE IS. Everything a Dome Rotation command passes through before
// it gets here is generic, and no backend can reach it:
//
//   - the 0.5 s silence stop, and a stop that never floats
//   - a stop on the latching estop, in a radio hold with the SyRen bound
//     (domeHeldByKillLine(), #602) and in Sleep Mode, and the queue they
//     discard while they hold
//   - the 30 s cap on a timed turn from a sender
//   - the speed limit, random moves, and the queue and its senders
//   - the Dome Bearing and its turn plan (include/dome_bearing.h)
//
// All of those live in the Dome Rotation task (src/tasks/dome_rotation_task.cpp). A
// backend gets a signed speed and the speed limit, and puts them on its wire;
// what it declares about itself is data, in its profile row below.
//
// WHAT COMES BACK. Every write reports what the backend put on the wire as a
// signed share of its FULL output (-1..1, after the speed limit), plus the
// pulse where it has one. The Dome Bearing integrates the share, never a
// pulse, so a backend that speaks packets instead of pulses can feed it.
//
// Below the line, per product: how a speed becomes a wire signal, the
// start-up rule, and what "stop" is on the wire.
//
// WHICH BACKEND RUNS is the bound row (include/dome_rotation_member.h, #579):
// the seam calls below dispatch on it (src/drivers/dome_rotation_backend.cpp),
// so a log that names the bound row's start-up rule and the wire that waits it
// out are always the same product's (#572).
// =============================================================================
#pragma once

#include <stdint.h>

#include "component_registry.h"  // componentPartExists(), componentPartProtocol()
#include "config.h"              // PA_CAP_DRIVE_BACKEND_SABERTOOTH
#include "config_store.h"        // DomeConfig - the settings a backend reads
#include "dome_math.h"           // DomeShareMapping - how a row computes its share
#include "drive_backend.h"       // DriveStarvation - the same words for the same fact

// What "stop" is on the wire.
enum class DomeRotationStop : uint8_t {
    // The neutral pulse, and the line is never released. A released RC line
    // carries no pulse at all, which an RC ESC reads as a lost receiver
    // rather than as a stop, so a Dome ESC's stop is a pulse like any other.
    NeutralPulseHeld = 0,
    // Power 0 in the dome packet, which DriveTask carries on every drive tick
    // (include/dome_packet_mailbox.h). A packet-serial driver holds its last
    // command for as long as it is starved, so a stop is a packet like any
    // other, never a silence.
    PowerZeroPacket = 1,
};

// One catalogue row per Dome Rotation backend, carrying its own rules.
// Adding a Dome Rotation product is adding a row: the start-up rule and what a
// stop is live here, never in the Dome Rotation task.
struct DomeRotationBackendProfile {
    const char* id;             // Component Member identifier
    const char* protocol;       // Component Protocol spoken on the wire
    uint16_t startupNeutralMs;  // stop held this long at start-up, before the first turn
    DomeRotationStop stop;      // what a stop puts on the wire
    bool reportsPulse;          // false -> DomeRotationOutput::pulseUs is always 0
    // How a speed and the speed limit become the share the wire carries
    // (include/dome_math.h, #600). The Dome Bearing plans its turns and judges
    // its calibration by the bound row's, so it never times a SyRen's turn on
    // a Dome ESC's pulse Settings.
    DomeShareMapping shareMapping;
    // What the far end does once starved, in the Foot Drive's words
    // (include/drive_backend.h DriveStarvation). Neither Dome Rotation product
    // stops itself: the 0.5 s silence stop above the seam is the dome's.
    DriveStarvation starvation;
};

// The ISDT ESC70's Component Registry id, named once so the profile's id and
// the row its protocol is read from cannot be two different spellings.
inline constexpr char kIsdtEsc70RegistryId[] = "isdt_esc70";
static_assert(componentPartExists(kIsdtEsc70RegistryId),
              "the Dome Rotation backend cites a product id no Component Registry row declares");

// A Dome ESC: one standard RC pulse on PIN_DOME_ESC, through the LEDC channel
// the servo outputs share (src/drivers/dome_rotation_backend_rc_pwm.cpp). The
// ISDT ESC70 is the row; a SyRen 10 on the dome pin speaks the same signal and
// has a row of its own below, so it is named as itself (#607). The
// 2000 ms neutral hold is the ESC70's own start-up rule (ISDT FAQ: "After each
// startup, return throttle to center position and maintain for two seconds to
// clear the error"; docs/spec-sheets/isdt-esc70-dome-esc.md).
//
// Which row a boot runs is the stored Component Member, bound once in setup()
// (include/dome_rotation_member.h, #579); the Dome Rotation task reads the
// bound row, never this one by name. This row is the family's default.
//
// It has no command timeout and follows the last pulse (spec sheet section
// 12), and the LEDC channel repeats that pulse on its own, so a Dome Rotation
// task that stops writing leaves the dome turning: Drifts.
inline constexpr DomeRotationBackendProfile kDomeRotationBackend = {
    .id = kIsdtEsc70RegistryId,
    .protocol = componentPartProtocol(kIsdtEsc70RegistryId),
    .startupNeutralMs = 2000,
    .stop = DomeRotationStop::NeutralPulseHeld,
    .reportsPulse = true,
    .shareMapping = DomeShareMapping::EscPulse,
    .starvation = DriveStarvation::Drifts,
};

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// The SyRen 10's Component Registry id, named once for the same reason.
inline constexpr char kSyren10RegistryId[] = "syren10";
static_assert(componentPartExists(kSyren10RegistryId),
              "the Dome Rotation backend cites a product id no Component Registry row declares");

// The SyRen 10 on packet serial (#572), at address 129 on the Sabertooth's
// wire (src/drivers/dome_rotation_backend_syren.cpp). It never touches the
// wire: it leaves its power in the dome packet mailbox, and DriveTask, the one
// writer on that UART, carries it as a third packet on every drive tick
// (include/dome_packet_mailbox.h, #565, #577). So it links only where the
// Sabertooth does, behind the same Board Capability Gate its registry row
// names.
//
//   - Start-up rule: the one-shot wake request for the 0xAA autobaud byte,
//     which DriveTask sends once, no earlier than 2 s after boot (#562). The
//     backend holds nothing itself, so startupNeutralMs is 0: the 2 s is
//     DriveTask's, and only dome stops go before the byte (#598).
//   - Stop: power 0 in the dome packet.
//   - No pulse: the Dome Bearing is fed the signed share alone, and plans
//     with the packet mapping (domeSpeedToPacket()), never the pulse Settings.
//   - Starved, it holds its last command: its manuals document commands 0-3
//     only, so it gets no command 14: it documents no serial timeout (spec
//     sheet: UNKNOWN), and the droid arms none (#563).
//     The mailbox's 100 ms stale stop and the 0.5 s silence stop above the
//     seam are the dome's.
inline constexpr DomeRotationBackendProfile kSyren10DomeRotationBackend = {
    .id = kSyren10RegistryId,
    .protocol = componentPartProtocol(kSyren10RegistryId),
    .startupNeutralMs = 0,
    .stop = DomeRotationStop::PowerZeroPacket,
    .reportsPulse = false,
    .shareMapping = DomeShareMapping::PacketPower,
    .starvation = DriveStarvation::Drifts,
};

// The SyRen 10 on the dome pin (#607): DIP 1 down and 2 up, R/C mode, its own
// signal wire on PIN_DOME_ESC like any R/C speed controller, so it works with
// any Foot Drive. It runs the Dome ESC's backend
// (src/drivers/dome_rotation_backend_rc_pwm.cpp): the same pulse, the same
// pulse Settings and calibration (DomeShareMapping::EscPulse, #600), the
// neutral pulse held as its stop. Its own row only so the boot, the log and
// the API name the product the builder fitted. It is not
// kSyren10DomeRotationBackend, so domeRotationBoundIsSyren() is false for it:
// nothing of it is on the drive wire.
//
//   - Start-up: the Dome ESC backend holds the neutral pulse for the ESC70's
//     2000 ms (src/drivers/dome_rotation_backend_rc_pwm.cpp); the SyRen sheet
//     names no start-up rule for R/C mode, and 1500 us is its stop (sheet
//     5.1), so the hold costs it only the wait. Stated here as that backend's
//     figure, so the log says what the wire does.
//   - Starved, an R/C SyRen follows the last pulse the LEDC channel repeats,
//     as the ESC70 does: Drifts. The 0.5 s silence stop above the seam is the
//     dome's.
inline constexpr DomeRotationBackendProfile kSyren10DomePinBackend = {
    .id = kSyren10RegistryId,
    .protocol = kDomeRotationBackend.protocol,
    .startupNeutralMs = kDomeRotationBackend.startupNeutralMs,
    .stop = DomeRotationStop::NeutralPulseHeld,
    .reportsPulse = true,
    .shareMapping = DomeShareMapping::EscPulse,
    .starvation = DriveStarvation::Drifts,
};
#endif

// What a backend put on the wire.
struct DomeRotationOutput {
    float share;       // signed share of the backend's full output, -1..1; 0 is a stop
    uint16_t pulseUs;  // the RC pulse on the wire; 0 where the profile reports no pulse
};

#ifdef ARDUINO_ARCH_ESP32
// -----------------------------------------------------------------------------
// The seam: what the Dome Rotation task calls. Each one runs the bound row's
// backend (domeRotationActiveMember(), include/dome_rotation_member.h).
// -----------------------------------------------------------------------------

// domeRotationBackendStart()
// The start-up rule: what the backend's far end needs before its first turn.
// For a Dome ESC, the stop on the wire, held for the profile's
// startupNeutralMs, which blocks for that long (a SyRen 10 on the dome pin
// included). For a SyRen 10 sharing the Sabertooth's wire, the wake request,
// which does not block. Call once from setup(), before the Dome
// Rotation task's loop starts.
// thread-safe: no (setup() only, before the Dome Rotation task exists)
void domeRotationBackendStart(const DomeConfig& cfg);

// domeRotationBackendWrite()
// Put one signed speed (-1..1, clamped) on the wire, scaled by the speed limit
// (0..100 %), and say what went out. No wait, no heap; it logs only when the
// LEDC write fails. It runs on the Dome Rotation task's Core 1 loop. The output
// is reported as written even if that write fails, as the task always assumed.
// thread-safe: no (Dome Rotation task only)
DomeRotationOutput domeRotationBackendWrite(const DomeConfig& cfg, float speed,
                                            uint8_t speedLimitPct);

// domeRotationBackendStop()
// Put the profile's stop on the wire, and say what went out (share 0). The
// same contract as domeRotationBackendWrite(): no wait, no heap, a log only on
// a failed LEDC write, and the stop reported as written either way.
// thread-safe: no (Dome Rotation task only, or setup() before it starts)
DomeRotationOutput domeRotationBackendStop(const DomeConfig& cfg);

// domeRotationBackendHold()
// Keep what the last write or stop put out on the wire, once per Dome Rotation
// task tick. The task writes only when the output changes, and a held turn
// (a timed turn, Go home, a random move) is one write. A pulse holds on its
// own, so for a Dome ESC this does nothing; a dome packet older than 100 ms is
// dropped for a stop (include/dome_packet_mailbox.h), so a SyRen 10 sharing
// the Sabertooth's wire restates its last power with a fresh stamp. No wait, no heap.
// thread-safe: no (Dome Rotation task only)
void domeRotationBackendHold();

// -----------------------------------------------------------------------------
// The backends behind the seam, one set per protocol; rows that share a
// protocol share its set (#607). Only the seam's dispatch
// (src/drivers/dome_rotation_backend.cpp) calls these; everything else calls
// the seam above, so no caller can run a row the boot did not bind.
// -----------------------------------------------------------------------------

// The Dome ESC: the ISDT ESC70's row, and the SyRen 10's on the dome pin
// (src/drivers/dome_rotation_backend_rc_pwm.cpp).
void domeRcPwmStart(const DomeConfig& cfg);
DomeRotationOutput domeRcPwmWrite(const DomeConfig& cfg, float speed, uint8_t speedLimitPct);
DomeRotationOutput domeRcPwmStop(const DomeConfig& cfg);

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// The SyRen 10 on packet serial (src/drivers/dome_rotation_backend_syren.cpp).
void domeSyrenStart();
DomeRotationOutput domeSyrenWrite(float speed, uint8_t speedLimitPct);
DomeRotationOutput domeSyrenStop();
void domeSyrenHold();
#endif
#endif
